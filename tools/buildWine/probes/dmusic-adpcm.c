/* Check the track download result directly. Wine's segment Download()
 * returns S_OK even when the track failed to create a DirectSound buffer.
 * i686-w64-mingw32-gcc -O2 -Wall dmusic-adpcm.c -o dmusic-adpcm.exe -ldxguid -lole32 -luuid
 */
#define COBJMACROS
#include <windows.h>
#include <stddef.h>
#include <mmreg.h>
#include <dsound.h>
#include <dmusici.h>
#include <dmplugin.h>
#include <stdio.h>

/* One silent block, using the same 22.05 kHz formats as Rise of Nations. */
#pragma pack(push, 1)
struct wave_file
{
    char riff[4];
    DWORD size;
    char wave_fmt[8];
    DWORD format_size;
    WORD tag, channels;
    DWORD rate, bytes_per_sec;
    WORD block_align, bits, extra_size, samples_per_block, coefficients;
    short pairs[7][2];
    char fact[4];
    DWORD fact_size, samples;
    char data[4];
    DWORD data_size;
    BYTE block[1024];
};
#pragma pack(pop)

static HRESULT check_download(IDirectMusicLoader8 *loader, IDirectMusicPerformance8 *performance, WORD channels)
{
    struct wave_file wave = {
        "RIFF", 0, "WAVEfmt ", 50, WAVE_FORMAT_ADPCM, channels, 22050,
        22050 * 512 * channels / 1012, 512 * channels, 4, 32, 1012, 7,
        {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}},
        "fact", 4, 1012, "data", 512 * channels, {0}
    };
    DWORD size = offsetof(struct wave_file, block) + wave.data_size;
    IDirectMusicSegment8 *segment = NULL;
    IDirectMusicTrack *track = NULL;
    WCHAR temp[MAX_PATH], path[MAX_PATH];
    DWORD written;
    HRESULT hr = E_FAIL;
    HANDLE file;

    wave.size = size - 8;
    wave.block[channels] = 16; /* initial delta */
    if (channels == 2) wave.block[channels + 2] = 16;
    if (!GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"acm", 0, path)) return E_FAIL;
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    if (WriteFile(file, &wave, size, &written, NULL) && written == size) hr = S_OK;
    CloseHandle(file);
    if (FAILED(hr)) goto done;

    hr = IDirectMusicLoader8_LoadObjectFromFile(loader, &CLSID_DirectMusicSegment,
            &IID_IDirectMusicSegment8, path, (void **)&segment);
    if (FAILED(hr)) goto done;
    hr = IDirectMusicSegment8_GetTrack(segment, &GUID_NULL, -1, 0, &track);
    if (FAILED(hr)) goto done;
    hr = IDirectMusicTrack_SetParam(track, &GUID_DownloadToAudioPath, 0, performance);

done:
    if (track) IDirectMusicTrack_Release(track);
    if (segment) IDirectMusicSegment8_Release(segment);
    IDirectMusicLoader8_ClearCache(loader, &CLSID_DirectMusicSegment);
    DeleteFileW(path);
    return hr;
}

int main(void)
{
    IDirectMusicPerformance8 *performance = NULL;
    IDirectMusicLoader8 *loader = NULL;
    HRESULT hr;
    int i, failures = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (FAILED(CoInitialize(NULL))) return 2;
    hr = CoCreateInstance(&CLSID_DirectMusicLoader, NULL, CLSCTX_INPROC_SERVER,
            &IID_IDirectMusicLoader8, (void **)&loader);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(&CLSID_DirectMusicPerformance, NULL, CLSCTX_INPROC_SERVER,
            &IID_IDirectMusicPerformance8, (void **)&performance);
    if (SUCCEEDED(hr)) hr = IDirectMusicPerformance8_InitAudio(performance, NULL, NULL, NULL,
            DMUS_APATH_DYNAMIC_STEREO, 16, DMUS_AUDIOF_ALL, NULL);
    if (FAILED(hr))
    {
        printf("DirectMusic initialization failed: %#lx\n", hr);
        failures++;
    }
    else
    {
        for (i = 1; i <= 2; ++i)
        {
            hr = check_download(loader, performance, i);
            printf("ADPCM channels=%d result=%#lx\n", i, hr);
            if (hr != S_OK) failures++;
        }
        IDirectMusicPerformance8_CloseDown(performance);
    }
    if (performance) IDirectMusicPerformance8_Release(performance);
    if (loader) IDirectMusicLoader8_Release(loader);
    CoUninitialize();
    printf("DirectMusic ADPCM: %d failures\n", failures);
    return failures != 0;
}
