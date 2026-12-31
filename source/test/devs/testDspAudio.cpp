/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include "boxedwine.h"

#ifdef __TEST

#include "testDspAudio.h"
#include "kdspaudio_math.h"
#include "../cpu/testCPU.h"
#include "../../kernel/dsound_mixer.h"

namespace {
	constexpr U32 DSP_TEST_BUFFER_SIZE = 1024 * 32;

	void expectEqual(U32 actual, U32 expected, const char* label) {
		if (actual != expected) {
			testFail("%s expected %u, got %u", label, expected, actual);
		}
	}
}

void testDSoundMixer() {
    using namespace DSoundMixer;
    auto& context = testContext();
    KMemory* memory = context.memory;
    constexpr U32 base = 0x22400000;
    constexpr U32 length = 12 * K_PAGE_SIZE;
    if (memory->mmap(context.thread, base, length, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != base) {
        testFail("DSound test mapping failed");
        return;
    }

    Request r = {};
    r.operation = mix;
    r.frames = 4;
    r.channels = 1;
    r.sampleBytes = 1;
    r.source = base + 128;
    r.length = 3;
    r.offset = 2;
    r.looping = 1;
    r.committed = base + 192;
    r.committedFrames = 1;
    r.numerator = r.denominator = 44100;
    r.destination = base + K_PAGE_SIZE - 8;
    r.left = 0.5f;
    r.right = 0.25f;
    const U8 pcm[] = {0, 192, 128};
    memory->memcpy(r.source, pcm, sizeof(pcm));
    memory->writeb(r.committed, 160);
    auto run = [&]() {
        memory->memcpy(base, &r, sizeof(r));
        return context.thread->process->prctl(option, base);
    };
    auto check = [&](const float (&expected)[8]) {
        float samples[8];
        memory->memcpy(samples, r.destination, sizeof(samples));
        for (U32 i = 0; i < 8; ++i) {
            if (samples[i] != expected[i]) {
                testFail("DSound sample %u expected %g, got %g", i, expected[i], samples[i]);
            }
        }
    };
    const float initial[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    memory->memcpy(r.destination, initial, sizeof(initial));
    expectEqual(context.thread->process->prctl(option, 0), 0, "DSound probe");
    expectEqual(run(), 0, "DSound mixed committed prefix and wrapped mono voice");
    check({1.125f, 1.0625f, 0.5f, 0.75f, 1.25f, 1.125f, 1, 1});

    r.operation = convert;
    r.offset = 1;
    r.looping = r.committedFrames = 0;
    expectEqual(run(), 0, "DSound non-looping voice");
    check({0.5f, 0.5f, 0, 0, 0, 0, 0, 0});

    // An impulse in every phase makes the expected input positions exact.
    r.coefficients = base + 2 * K_PAGE_SIZE;
    std::vector<float> fir((phases + 1) * taps);
    for (U32 i = 0; i <= phases; ++i) {
        fir[i * taps] = 1;
    }
    memory->memcpy(r.coefficients, fir.data(), (U32)fir.size() * sizeof(float));
    r.numerator = 22050;
    r.offset = 0;
    expectEqual(run(), 0, "DSound 2x upsample");
    check({-1, -1, -1, -1, 0.5f, 0.5f, 0.5f, 0.5f});

    for (U32 i = 0; i <= phases; ++i) {
        fir[i * taps] = 0;
        fir[i * taps + taps - 1] = 1;
    }
    memory->memcpy(r.coefficients, fir.data(), (U32)fir.size() * sizeof(float));
    r.numerator = 88200;
    expectEqual(run(), 0, "DSound 2x downsample with zero-padded tail");
    check({-0.25f, -0.25f, 0, 0, 0, 0, 0, 0});

    // Reject an invalid call without partially accumulating into the device.
    r.coefficients = 0xfffffff0;
    expectEqual(run(), -K_EFAULT, "DSound coefficient address overflow");
    r.frames = maxFrames + 1;
    expectEqual(run(), -K_EINVAL, "DSound oversized request");
    r.frames = 4;
    r.numerator = r.denominator;
    r.source = 0xffffffff;
    expectEqual(run(), -K_EFAULT, "DSound source address overflow");
    check({-0.25f, -0.25f, 0, 0, 0, 0, 0, 0});
    memory->unmap(base, length);
}

void testDspAudioWriteMath() {
	// Wine OSS remembers the maximum free space, then subtracts GETOSPACE's
	// current free bytes to infer queued PCM. Live growth from 330 to 512
	// would misreport 220 queued bytes as only 38, consuming 182 too early.
	const auto initial = KDspAudioMath::getWorkletBufferLayout(11025, 1);
	const U32 wineCachedCapacity = initial.capacityBytes;
	const auto playing = KDspAudioMath::getWorkletBufferLayout(11025, 1);
	expectEqual(wineCachedCapacity, 330, "worklet mono U8 capacity is 30 ms");
	expectEqual(playing.capacityBytes, wineCachedCapacity, "playback keeps the negotiated capacity");
	U32 freeBytes = KDspAudioMath::getOutputSpaceAvailable(playing.capacityBytes, 220, true);
	expectEqual(freeBytes, 110, "GETOSPACE reports actual remaining space");
	expectEqual(wineCachedCapacity - freeBytes, 220, "Wine still observes all 220 unplayed bytes");
	freeBytes = KDspAudioMath::getOutputSpaceAvailable(playing.capacityBytes, 110, true);
	expectEqual(wineCachedCapacity - freeBytes, 110, "Wine advances only after real consumption");

	// GETOPTR subtracts block numbers computed on separate queries. Keeping
	// its divisor at 128 avoids the old 86 -> 43 transition and unsigned wrap.
	expectEqual(initial.fragmentBytes, 128, "worklet fragment size is fixed for the PCM format");
	U32 previousBlocks = 11025 / initial.fragmentBytes;
	U32 currentBlocks = 11135 / playing.fragmentBytes;
	expectEqual(currentBlocks - previousBlocks, 0, "GETOPTR does not underflow between queries");
	previousBlocks = currentBlocks;
	currentBlocks = 11136 / playing.fragmentBytes;
	expectEqual(currentBlocks - previousBlocks, 1, "GETOPTR counts the next fragment boundary once");

	for (U32 frameSize : {1u, 2u, 4u, 8u}) {
		for (U32 rate : {11025u, 22050u}) {
			const auto layout = KDspAudioMath::getWorkletBufferLayout(rate, frameSize);
			expectEqual(layout.capacityBytes, (rate * 30 / 1000) * frameSize,
				"worklet capacity uses complete guest PCM frames");
			expectEqual(layout.fragmentBytes, (rate == 11025 ? 128 : 256) * frameSize,
				"worklet fragments use guest PCM frame size");
		}
	}

	expectEqual(KDspAudioMath::getGuestVisibleQueuedFrames(500, 11025), 280,
		"the guest does not see 20 ms of queued worklet frames");
	expectEqual(KDspAudioMath::getGuestVisibleQueuedFrames(220, 11025), 0,
		"a queue within the reserve looks empty to the guest");
	expectEqual(KDspAudioMath::getGuestVisibleQueuedFrames(0, 22050), 0,
		"an empty queue stays empty");

	expectEqual(
		KDspAudioMath::getWriteCapacity(11025, 4096, DSP_TEST_BUFFER_SIZE),
		4096,
		"default 11025Hz mono U8 capacity uses at least one fragment");

	expectEqual(
		KDspAudioMath::getWriteCapacity(48000 * 2 * 2, 4096, DSP_TEST_BUFFER_SIZE),
		24000,
		"48KHz stereo 16-bit capacity uses 125ms of audio");

	expectEqual(
		KDspAudioMath::getWriteCapacity(192000 * 2 * 4, 4096, DSP_TEST_BUFFER_SIZE),
		DSP_TEST_BUFFER_SIZE,
		"high-rate capacity clamps to DSP buffer size");

	expectEqual(
		KDspAudioMath::getAlignedDurationBytes(48000 * 2 * 4, 96, 8),
		36864,
		"96ms stereo float silence target is frame aligned");

	expectEqual(
		KDspAudioMath::getAlignedDurationBytes(48000 * 2 * 4, 48, 8),
		18432,
		"48ms stereo float silence target halves the queue duration");

	expectEqual(
		KDspAudioMath::getOutputSpaceAvailable(DSP_TEST_BUFFER_SIZE, 8192, false),
		DSP_TEST_BUFFER_SIZE,
		"native GETOSPACE compatibility ignores partially queued audio");

	expectEqual(
		KDspAudioMath::getOutputSpaceAvailable(DSP_TEST_BUFFER_SIZE, DSP_TEST_BUFFER_SIZE, false),
		DSP_TEST_BUFFER_SIZE,
		"native GETOSPACE compatibility reports a full queue as available");

	expectEqual(
		KDspAudioMath::getOutputSpaceAvailable(DSP_TEST_BUFFER_SIZE, 8192, true),
		24576,
		"queue-aware GETOSPACE subtracts queued audio");

	expectEqual(
		KDspAudioMath::getOutputSpaceAvailable(DSP_TEST_BUFFER_SIZE, DSP_TEST_BUFFER_SIZE + 1, true),
		0,
		"queue-aware GETOSPACE saturates an overfull queue at zero");

	expectEqual(
		KDspAudioMath::getAvailableWriteBytes(4096, 1024),
		3072,
		"available bytes subtract queued bytes");

	expectEqual(
		KDspAudioMath::getAvailableWriteBytes(4096, 4096),
		0,
		"full queue has no available bytes");

	expectEqual(
		KDspAudioMath::getAvailableWriteBytes(4096, 5000),
		0,
		"overfull queue has no available bytes");

	expectEqual(
		KDspAudioMath::getWritableBytes(5000, 4096, 1025, 4),
		3068,
		"writable bytes are capped by available space and block aligned");

	expectEqual(
		KDspAudioMath::getWritableBytes(1024, 4096, 0, 4),
		1024,
		"writable bytes preserve smaller aligned requests");

	expectEqual(
		KDspAudioMath::getWritableBytes(3, 4096, 0, 4),
		0,
		"sub-block writes align down to zero");

	expectEqual(
		KDspAudioMath::getQueuedAfterElapsed(4096, 11025, 100),
		2994,
		"queued no-sound bytes drain as time passes");

	expectEqual(
		KDspAudioMath::getQueuedAfterElapsed(4096, 11025, 1000),
		0,
		"queued no-sound bytes clamp to zero after enough time passes");
}

#endif
