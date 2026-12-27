/* Exercise the Wine 11 host mixer with a short, deterministic PCM workload.
 * i686-w64-mingw32-gcc -O2 -Wall dsound-host.c -o dsound-host.exe -ldsound
 * Set BOXEDWINE_DSOUND=verify and BOXEDWINE_DSOUND_PROFILE=1 to check the
 * host against Wine and report the number of blocks actually compared.
 */
#define COBJMACROS
#include <windows.h>
#include <mmreg.h>
#include <dsound.h>
#include <stdio.h>

#define CHECK(call) do { HRESULT hr = (call); if (FAILED(hr)) { \
    printf("DirectSound failure line %d hr %#lx\n", __LINE__, hr); return 1; } } while (0)

int main(void)
{
    static const struct { DWORD rate; WORD channels, bits; } voices[] =
    {
        {22050, 2, 16}, {22050, 2, 16}, {11025, 1, 8}, {16000, 1, 16},
        {44100, 2, 16}, {48000, 2, 32}, {32000, 2, 8}, {8000, 1, 32}
    };
    IDirectSoundBuffer *buffers[ARRAYSIZE(voices)], *once;
    IDirectSound *sound;
    DWORD i, j, size, status, position, previous, seed = 123;
    LARGE_INTEGER freq;
    void *data;

    QueryPerformanceFrequency(&freq);
    printf("DirectSound clock %lu Hz\n", freq.LowPart);
    CHECK(DirectSoundCreate(NULL, &sound, NULL));
    CHECK(IDirectSound_SetCooperativeLevel(sound, GetDesktopWindow(), DSSCL_NORMAL));
    for (i = 0; i < ARRAYSIZE(voices); ++i)
    {
        WAVEFORMATEX fmt = {0};
        DSBUFFERDESC desc = {0};
        fmt.wFormatTag = voices[i].bits == 32 ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
        fmt.nChannels = voices[i].channels;
        fmt.nSamplesPerSec = voices[i].rate;
        fmt.wBitsPerSample = voices[i].bits;
        fmt.nBlockAlign = fmt.nChannels * fmt.wBitsPerSample / 8;
        fmt.nAvgBytesPerSec = fmt.nBlockAlign * fmt.nSamplesPerSec;
        desc.dwSize = sizeof(desc);
        desc.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY | DSBCAPS_GLOBALFOCUS;
        desc.dwBufferBytes = (fmt.nSamplesPerSec / 4 + 17) * fmt.nBlockAlign;
        desc.lpwfxFormat = &fmt;
        CHECK(IDirectSound_CreateSoundBuffer(sound, &desc, &buffers[i], NULL));
        CHECK(IDirectSoundBuffer_Lock(buffers[i], 0, desc.dwBufferBytes, &data, &size, NULL, NULL, 0));
        for (j = 0; j < size / (fmt.wBitsPerSample / 8); ++j)
        {
            seed = 1664525 * seed + 1013904223;
            if (fmt.wBitsPerSample == 8) ((BYTE *)data)[j] = seed >> 24;
            else if (fmt.wBitsPerSample == 16) ((SHORT *)data)[j] = seed >> 16;
            else ((float *)data)[j] = (LONG)seed / 2147483648.f;
        }
        CHECK(IDirectSoundBuffer_Unlock(buffers[i], data, size, NULL, 0));
        CHECK(IDirectSoundBuffer_SetVolume(buffers[i], -4800 - 37 * i));
        CHECK(IDirectSoundBuffer_SetPan(buffers[i], (int)i * 400 - 1400));
    }

    CHECK(IDirectSound_DuplicateSoundBuffer(sound, buffers[0], &once));
    CHECK(IDirectSoundBuffer_SetVolume(once, -6000));
    CHECK(IDirectSoundBuffer_Play(once, 0, 0, 0));
    for (i = 0; i < ARRAYSIZE(voices); ++i)
        CHECK(IDirectSoundBuffer_Play(buffers[i], 0, 0, DSBPLAY_LOOPING));
    Sleep(1200);
    CHECK(IDirectSoundBuffer_GetCurrentPosition(buffers[0], &previous, NULL));
    CHECK(IDirectSoundBuffer_SetVolume(buffers[0], -5500));
    CHECK(IDirectSoundBuffer_SetFrequency(buffers[1], 23999));
    Sleep(1750);
    CHECK(IDirectSoundBuffer_GetCurrentPosition(buffers[0], &position, NULL));
    CHECK(IDirectSoundBuffer_GetStatus(once, &status));
    if ((status & DSBSTATUS_PLAYING) || position == previous)
    {
        printf("DirectSound cursor or stop failure %lu %lu %lu\n", previous, position, status);
        return 1;
    }
    IDirectSoundBuffer_Release(once);
    for (i = 0; i < ARRAYSIZE(voices); ++i)
    {
        CHECK(IDirectSoundBuffer_Stop(buffers[i]));
        IDirectSoundBuffer_Release(buffers[i]);
    }
    IDirectSound_Release(sound);
    printf("DirectSound host probe passed\n");
    return 0;
}
