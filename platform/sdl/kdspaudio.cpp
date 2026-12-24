/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "boxedwine.h"
#include "kdspaudio.h"
#include "kdspaudio_math.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include "../../source/kernel/devs/oss.h"
#include "../../source/server/localserver.h"
#ifdef BOXEDWINE_LOCAL_SERVER
#include "../../source/server/audiocapture.h"
#endif

#define DSP_BUFFER_SIZE (1024*32)

#ifdef __EMSCRIPTEN__
extern "C" {
    int bw_audio_available();
    int bw_audio_open(int channels, int rate, int targetFrames);
    int bw_audio_status(int id);
    int bw_audio_queue(int id, const void* pcm, int frames);
    void bw_audio_close(int id, int drain);
    void bw_audio_shutdown();
}
#endif

class KDspAudioSdl : public KDspAudio, public std::enable_shared_from_this<KDspAudioSdl> {
public:
	KDspAudioSdl() {
		this->want.format = SDL_AUDIO_U8;
		this->want.channels = 1;
		this->want.freq = 11025;
#ifdef __EMSCRIPTEN__
		this->preferWorklet = bw_audio_available() != 0;
		this->useWorkletBufferLayout = this->preferWorklet;
#endif
	}

	virtual ~KDspAudioSdl() {
		this->writeWatchActive = false;
		closeDevice();
	}

	void openAudio(U32 format, U32 freq, U32 channels) override;
#ifdef __EMSCRIPTEN__
	void configureAudio(U32 format, U32 freq, U32 channels) override {
		this->want.format = getSdlFormat(format);
		this->want.freq = freq;
		this->want.channels = channels;
	}
#endif
	void soundEnabled() override;
	bool isOpen() override { return this->open; }
	void closeAudio() override;
	U32 writeAudio(U8* data, U32 len) override;
	U32 getFragmentSize() override {
#ifdef __EMSCRIPTEN__
		if (this->useWorkletBufferLayout) {
			return KDspAudioMath::getWorkletBufferLayout(this->want.freq,
				bytesPerSampleWant() * this->want.channels).fragmentBytes;
		}
#endif
		return this->dspFragSize;
	}
	void setFragmentSize(U32 size) override;
	U32 getBufferSize() override {
#ifdef __EMSCRIPTEN__
		return this->getGuestQueuedAudioSizeWant();
#else
		return this->getQueuedAudioSizeWant();
#endif
	}
	U32 getBufferCapacity(U32 maxFragments = 0) override {
#ifdef __EMSCRIPTEN__
		if (this->useWorkletBufferLayout) {
			return getWriteCapacityWant();
		}
		return maxFragments ? std::min((U32)DSP_BUFFER_SIZE, getFragmentSize() * maxFragments) : DSP_BUFFER_SIZE;
#else
		return this->getWriteCapacityWant();
#endif
	}
	bool isWriteReady() override;
	void waitForEvents(BOXEDWINE_CONDITION& parentCondition, U32 events) override;

	U32 bytesPerSampleWant() {
		return SDL_AUDIO_BITSIZE(this->want.format) / 8;
	}


	U32 bytesPerSecondWant() {
		return this->want.freq * this->want.channels * bytesPerSampleWant();
	}


	U32 getWriteCapacityWant() {
#ifdef __EMSCRIPTEN__
		if (this->useWorkletBufferLayout) {
			return KDspAudioMath::getWorkletBufferLayout(this->want.freq,
				bytesPerSampleWant() * this->want.channels).capacityBytes;
		}
#endif
		return KDspAudioMath::getWriteCapacity(bytesPerSecondWant(), getFragmentSize(), DSP_BUFFER_SIZE);
	}

	U32 getQueuedAudioSizeWant() {
		if (!KSystem::soundEnabled) {
			this->drainNoSoundAudioBuffer();
			return (U32)this->audioBuffer.size();
		}
		// SDL3 counts unconverted input bytes, in the guest format.
		return getDeviceQueuedBytes();
	}

	void drainNoSoundAudioBuffer() {
		U32 now = KSystem::getMilliesSinceStart();
		if (!this->lastNoSoundDrainTime) {
			this->lastNoSoundDrainTime = now;
			return;
		}
		U32 elapsedTime = now - this->lastNoSoundDrainTime;
		this->lastNoSoundDrainTime = now;
		if (!elapsedTime || this->audioBuffer.empty()) {
			return;
		}
		U32 queued = (U32)this->audioBuffer.size();
		U32 remaining = KDspAudioMath::getQueuedAfterElapsed(queued, bytesPerSecondWant(), elapsedTime);
		if (remaining < queued) {
			this->audioBuffer.erase(this->audioBuffer.begin(), this->audioBuffer.begin() + (queued - remaining));
		}
	}

#ifdef __EMSCRIPTEN__
	U32 getGuestQueuedAudioSizeWant() {
		if (this->useWorkletBufferLayout && !KSystem::soundEnabled) {
			this->drainNoSoundAudioBuffer();
			return (U32)this->audioBuffer.size();
		}
		if (this->webDevice) {
			// The ring holds guest-rate float PCM. Its reader advances only as
			// the worklet resamples those frames into the hardware output clock.
			// One main-thread round trip returns queued frames or a failure.
			S32 queued = bw_audio_status(this->webDevice);
			this->webFailed = queued < 0;
			U32 frames = KDspAudioMath::getGuestVisibleQueuedFrames(queued < 0 ? 0 : (U32)queued, this->want.freq);
			return frames * this->want.channels * bytesPerSampleWant();
		}
		return this->getEstimatedRealQueuedWant();
	}
#endif

	U32 getDeviceQueuedBytes() {
		return stream ? std::max(0, SDL_GetAudioStreamQueued(stream)) : 0;
	}

	void closeDevice() {
#ifdef __EMSCRIPTEN__
		if (webDevice) {
			bw_audio_close(webDevice, 0);
			webDevice = 0;
		}
#endif
		// Destroying a device stream also closes its logical SDL device.
		if (stream) SDL_DestroyAudioStream(stream);
		stream = nullptr;
	}

#ifdef __EMSCRIPTEN__
	void drainStream() {
		int available = SDL_GetAudioStreamAvailable(this->stream);
		if (available <= 0) {
			if (available < 0) kwarn_fmt("SDL_GetAudioStreamAvailable failed: %s", SDL_GetError());
			return;
		}
		this->streamBuffer.resize(available);
		int bytes = SDL_GetAudioStreamData(this->stream, this->streamBuffer.data(), available);
		if (bytes <= 0) {
			if (bytes < 0) kwarn_fmt("SDL_GetAudioStreamData failed: %s", SDL_GetError());
			return;
		}
		int frames = bytes / ((int)sizeof(float) * want.channels);
		if (frames > 0 && bw_audio_queue(webDevice, streamBuffer.data(), frames) != frames) {
			kwarn("AudioWorklet PCM queue rejected a write");
		}
	}
#endif

	U32 captureFormat() const {
		if (openedFormat == AFMT_U16_LE || openedFormat == AFMT_U16_BE) return want.format & ~SDL_AUDIO_MASK_SIGNED;
		return want.format;
	}

	SDL_AudioFormat getSdlFormat(U32 format) {
		switch (format) {
		case AFMT_MU_LAW:
		case AFMT_A_LAW:
		case AFMT_IMA_ADPCM:
		case AFMT_U8:
			return SDL_AUDIO_U8;
		case AFMT_S16_LE:
			return SDL_AUDIO_S16LE;
		case AFMT_S16_BE:
			return SDL_AUDIO_S16BE;
		case AFMT_S8:
			return SDL_AUDIO_S8;
		case AFMT_U16_LE:
			return SDL_AUDIO_S16LE;
		case AFMT_U16_BE:
			return SDL_AUDIO_S16BE;
		case AFMT_MPEG:
			return SDL_AUDIO_U8;
        case AFMT_FLOAT:
                return SDL_AUDIO_F32LE;
		default:
			kpanic_fmt("KNativeAudioSdl Unknown audio format %d", format);
			return SDL_AUDIO_UNKNOWN;
		}
	}
	SDL_AudioSpec want = {};
	SDL_AudioStream* stream = nullptr;
	U32 openedFormat = 0;
	std::vector<U8> signedPcm;
#ifdef __EMSCRIPTEN__
	std::vector<U8> streamBuffer;
#endif
	U32 dspFragSize = 4096;
	bool open = false;
	std::deque<U8> audioBuffer; // only used when KSystem::soundEnabled is false
	U32 lastNoSoundDrainTime = 0;
	BOXEDWINE_CONDITION writeCond = std::make_shared<BoxedWineCondition>(B("KDspAudioSdl::writeCond"));
	bool writeWatchActive = false;
	bool writeWatchListed = false;
#ifdef __EMSCRIPTEN__
	bool preferWorklet = false;
	// Keep the negotiated OSS geometry even if output falls back to SDL.
	bool useWorkletBufferLayout = false;
	int webDevice = 0;
	bool webFailed = false;
	U32 realQueuedWant = 0;
	U32 lastRealQueuedTime = 0;
	std::vector<U8> silenceBuffer;

	U32 getEstimatedRealQueuedWant() {
		U32 now = KSystem::getMilliesSinceStart();
		if (!this->lastRealQueuedTime) {
			this->lastRealQueuedTime = now;
			return this->realQueuedWant;
		}
		U32 elapsed = now - this->lastRealQueuedTime;
		if (elapsed) {
			U32 consumed = (U32)(((U64)bytesPerSecondWant() * elapsed) / 1000);
			this->realQueuedWant = consumed >= this->realQueuedWant ? 0 : this->realQueuedWant - consumed;
			this->lastRealQueuedTime = now;
		}
		return this->realQueuedWant;
	}

	void addRealQueuedWant(U32 bytes) {
		U32 queued = getEstimatedRealQueuedWant();
		this->realQueuedWant = std::min((U32)DSP_BUFFER_SIZE, queued + bytes);
	}

	U32 topUpSilence() {
		if (!this->stream) {
			return 0;
		}
		U32 bytesPerSecond = bytesPerSecondWant();
		U32 frameSize = bytesPerSampleWant() * this->want.channels;
		if (!bytesPerSecond || !frameSize) {
			return 0;
		}
		U32 queued = getDeviceQueuedBytes();
		U32 target = KDspAudioMath::getAlignedDurationBytes(bytesPerSecond, 48, frameSize);
		if (queued >= target) {
			return 0;
		}
		U32 bytes = (target - queued) & ~(frameSize - 1);
		if (!bytes) {
			return 0;
		}
		if (this->silenceBuffer.size() < bytes) {
			this->silenceBuffer.resize(bytes);
		}
		SDL_memset(this->silenceBuffer.data(), SDL_GetSilenceValueForFormat(want.format), bytes);
		SDL_PutAudioStreamData(stream, silenceBuffer.data(), bytes);
		return bytes;
	}
#endif
};

// Voices whose closeAudio was called while audio was still queued to SDL.
// A timer polls these and finalizes the device close when the queue drains.
static std::list<std::shared_ptr<KDspAudioSdl>> pendingCloses;
static std::list<std::weak_ptr<KDspAudioSdl>> pendingWriteWatches;
static BOXEDWINE_MUTEX pendingClosesMutex;
static SDL_TimerID drainTimer = 0;

static Uint32 SDLCALL drainTimerCb(void*, SDL_TimerID, Uint32 interval) {
	std::vector<BOXEDWINE_CONDITION> readyConditions;

	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
		auto it = pendingCloses.begin();
		while (it != pendingCloses.end()) {
			std::shared_ptr<KDspAudioSdl> v = *it;
			if (v->getDeviceQueuedBytes() == 0) {
				v->closeDevice();
				it = pendingCloses.erase(it);
			} else {
				++it;
			}
		}

		auto watch = pendingWriteWatches.begin();
		while (watch != pendingWriteWatches.end()) {
			std::shared_ptr<KDspAudioSdl> v = watch->lock();
			if (!v || !v->writeWatchActive || !v->writeCond->parentsCount()) {
				if (v) {
					v->writeWatchActive = false;
					v->writeWatchListed = false;
				}
				watch = pendingWriteWatches.erase(watch);
			} else {
				if (v->isWriteReady()) {
					readyConditions.push_back(v->writeCond);
				}
				++watch;
			}
		}

		if (pendingCloses.empty() && pendingWriteWatches.empty() && drainTimer) {
			interval = 0; // stop the timer
			drainTimer = 0;
		}
	}

	for (auto& cond : readyConditions) {
		BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(cond);
		BOXEDWINE_CONDITION_SIGNAL_ALL(cond);
	}
	return interval;
}

static void ensureDrainTimer() {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
	if (!drainTimer) {
#ifdef __EMSCRIPTEN__
		// Wake a blocked Wine writer before the worklet queue runs dry.
		drainTimer = SDL_AddTimer(5, drainTimerCb, nullptr);
#else
		drainTimer = SDL_AddTimer(50, drainTimerCb, nullptr);
#endif
	}
}

bool KDspAudioSdl::isWriteReady() {
#ifdef __EMSCRIPTEN__
	return this->getGuestQueuedAudioSizeWant() + getFragmentSize() <= getBufferCapacity();
#else
	U32 capacity = getWriteCapacityWant();
	if (!capacity) {
		return false;
	}
	if (!KSystem::soundEnabled) {
		this->drainNoSoundAudioBuffer();
		return this->audioBuffer.size() < capacity;
	}
	if (!this->open || !this->stream) {
		return true;
	}
	return this->getQueuedAudioSizeWant() < capacity;
#endif
}

void KDspAudioSdl::waitForEvents(BOXEDWINE_CONDITION& parentCondition, U32 events) {
	if (events & K_POLLOUT) {
		BOXEDWINE_CONDITION_ADD_PARENT(this->writeCond, parentCondition);
		{
			BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
			this->writeWatchActive = true;
			if (!this->writeWatchListed) {
				this->writeWatchListed = true;
				pendingWriteWatches.push_back(shared_from_this());
			}
		}
		ensureDrainTimer();
	} else {
		BOXEDWINE_CONDITION_REMOVE_PARENT(this->writeCond, parentCondition);
		if (!this->writeCond->parentsCount()) {
			BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
			this->writeWatchActive = false;
		}
	}
}

void KDspAudioSdl::soundEnabled() {
	if (this->open) {
		openAudio(this->openedFormat, this->want.freq, this->want.channels);
	}
}

void KDspAudioSdl::openAudio(U32 format, U32 freq, U32 channels) {
	this->want.format = getSdlFormat(format);
	this->want.freq = freq;
	this->want.channels = channels;
	this->openedFormat = format;

	if (!KSystem::soundEnabled) {
		this->open = true;
		this->lastNoSoundDrainTime = KSystem::getMilliesSinceStart();
		return;
	}

	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
		// Drop any pending-close entry; we're reusing this voice.
		std::shared_ptr<KDspAudioSdl> self = shared_from_this();
		for (auto it = pendingCloses.begin(); it != pendingCloses.end();) {
			if (*it == self) {
				it = pendingCloses.erase(it);
			} else {
				++it;
			}
		}
		// Close any prior device on this voice (reopening drops any still-queued audio).
		this->closeDevice();
		this->open = false;
	}

#ifdef __EMSCRIPTEN__
	this->preferWorklet = this->preferWorklet && bw_audio_available();
	if (this->preferWorklet) {
		this->webFailed = false;
		this->webDevice = bw_audio_open(channels, freq,
			getWriteCapacityWant() / (bytesPerSampleWant() * channels));
		this->preferWorklet = this->webDevice != 0;
	}
	if (webDevice) {
		// AudioWorklet resamples. Convert only the sample representation here.
		SDL_AudioSpec output = want;
		output.format = SDL_AUDIO_F32;
		stream = SDL_CreateAudioStream(&want, &output);
		if (!stream) closeDevice();
	}
#endif
	if (!stream) {
		stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
		if (!stream || !SDL_ResumeAudioStreamDevice(stream)) {
			klog_fmt("Failed to open audio: %s", SDL_GetError());
			closeDevice();
			return;
		}
	}
	this->open = true;
	klog_fmt("openAudio: freq=%d format=%x channels=%d", want.freq, want.format, want.channels);
#ifdef __EMSCRIPTEN__
	if (this->webDevice) klog("Audio output: AudioWorklet (fixed 30 ms queue target)");
#endif
}

void KDspAudioSdl::closeAudio() {
#ifdef BOXEDWINE_LOCAL_SERVER
	AudioCapture::closeVoice(this->id);
#endif
	if (!KSystem::soundEnabled) {
		this->open = false;
		this->audioBuffer.clear();
		this->lastNoSoundDrainTime = 0;
		return;
	}
	if (!this->open) {
		return;
	}

	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
	this->open = false;
#ifdef __EMSCRIPTEN__
	if (this->webDevice) {
		if (this->stream) {
			SDL_FlushAudioStream(this->stream);
			drainStream();
		}
		// The JS sink owns its shared buffers until the final samples play.
		bw_audio_close(this->webDevice, 1);
		this->webDevice = 0;
		closeDevice();
		return;
	}
#endif
	if (!this->stream) {
		return;
	}
	SDL_FlushAudioStream(stream);
	if (getDeviceQueuedBytes() > 0) {
		// Leave the device open so the queue can drain; the poll timer will finalize.
		ensureDrainTimer();
		pendingCloses.push_back(shared_from_this());
	} else {
		closeDevice();
	}
}

void KDspAudioSdl::setFragmentSize(U32 size) {
#ifdef __EMSCRIPTEN__
	size = std::clamp(size, (U32)256, (U32)4096);
#else
	size = std::clamp(size, (U32)512, (U32)16384);
#endif
	U32 blockSize = bytesPerSampleWant() * want.channels;
	if (blockSize) {
		size &= ~(blockSize - 1);
	}
	this->dspFragSize = size ? size : blockSize;
}

U32 KDspAudioSdl::writeAudio(U8* data, U32 len) {	
	if (!KSystem::soundEnabled) {
		U32 capacity = getWriteCapacityWant();
		this->drainNoSoundAudioBuffer();

		if (this->audioBuffer.size() >= capacity) {
			return -K_EWOULDBLOCK;
		}
		U32 blockSize = bytesPerSampleWant() * want.channels;
		len = KDspAudioMath::getWritableBytes(len, capacity, (U32)this->audioBuffer.size(), blockSize);
		audioBuffer.insert(this->audioBuffer.end(), data, data + len);
#ifdef BOXEDWINE_LOCAL_SERVER
		AudioCapture::write(this->id, captureFormat(), this->want.freq, this->want.channels, data, len);
#endif
		return len;
	}

#ifdef __EMSCRIPTEN__
	U32 queued = this->getGuestQueuedAudioSizeWant();
	if (this->webDevice && this->webFailed) {
		// addModule/node initialization is asynchronous. Recover on the next
		// write if it failed after openAudio returned, rather than staying mute.
		this->preferWorklet = false;
		openAudio(this->openedFormat, this->want.freq, this->want.channels);
		queued = this->getGuestQueuedAudioSizeWant();
	}
#endif
	if (!this->open || !this->stream) {
		return 0;
	}

#ifdef __EMSCRIPTEN__
	U32 capacity = getBufferCapacity();
	if (queued >= capacity) {
		return -K_EWOULDBLOCK;
	}
	U32 blockSize = bytesPerSampleWant() * want.channels;
	len = KDspAudioMath::getWritableBytes(len, capacity, queued, blockSize);
	if (!len) {
		return -K_EWOULDBLOCK;
	}
#else
	U32 queued = this->getQueuedAudioSizeWant();
	U32 capacity = getWriteCapacityWant();
	if (queued >= capacity) {
		return -K_EWOULDBLOCK;
	}
	U32 blockSize = bytesPerSampleWant() * want.channels;
	len = KDspAudioMath::getWritableBytes(len, capacity, queued, blockSize);
	if (!len) {
		return -K_EWOULDBLOCK;
	}
#endif

#ifdef BOXEDWINE_LOCAL_SERVER
	AudioCapture::write(this->id, captureFormat(), this->want.freq, this->want.channels, data, len);
#endif
	// SDL3 has signed 16-bit PCM only. Flip the sign bit of the high byte
	// after capture, without modifying the guest's buffer.
	if (openedFormat == AFMT_U16_LE || openedFormat == AFMT_U16_BE) {
		signedPcm.assign(data, data + len);
		for (U32 i = openedFormat == AFMT_U16_LE ? 1 : 0; i < len; i += 2) signedPcm[i] ^= 0x80;
		data = signedPcm.data();
	}
	if (!SDL_PutAudioStreamData(stream, data, (int)len)) return 0;
#ifdef __EMSCRIPTEN__
	if (webDevice) {
		drainStream();
	} else {
		addRealQueuedWant(len);
		topUpSilence();
	}
#endif
	return len;
}

static U32 nextId = 0;
BOXEDWINE_MUTEX KDspAudio::mutex;
BHashTable<U32, KDspAudioWeakPtr> KDspAudio::openAudios;

KDspAudioPtr KDspAudio::createDspAudio() {
	KDspAudioPtr result = std::make_shared<KDspAudioSdl>();
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(mutex);
	result->id = nextId++;
	KDspAudioWeakPtr weak = result;
	openAudios.set(result->id, weak);
	return result;
}

KDspAudio::~KDspAudio() {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(mutex);
	openAudios.remove(this->id);
}

void KDspAudio::iterateOpenAudio(std::function<void(KDspAudioPtr&)> callback) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(mutex);
	for (auto& it : openAudios) {
		KDspAudioPtr audio = it.value.lock();
		if (audio) {
			callback(audio);
		}
	}
}

void KDspAudio::shutdown() {
#ifdef __EMSCRIPTEN__
	bw_audio_shutdown();
#endif
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pendingClosesMutex);
	if (drainTimer) {
		SDL_RemoveTimer(drainTimer);
		drainTimer = 0;
	}
	if (KSystem::soundEnabled) {
		for (auto& v : pendingCloses) {
			v->closeDevice();
		}
	}
	pendingCloses.clear();
	for (auto& weakAudio : pendingWriteWatches) {
		std::shared_ptr<KDspAudioSdl> audio = weakAudio.lock();
		if (audio) {
			audio->writeWatchActive = false;
			audio->writeWatchListed = false;
		}
	}
	pendingWriteWatches.clear();
}
