/* DirectMusic's automatically created sound object must support DirectSound8.
 * Run on Windows and Wine. No samples are played or volume settings changed.
 * i686-w64-mingw32-gcc -O2 -Wall dmusicInitAudioProbe.c -o dmusicInitAudioProbe.exe \
 *     -ldsound -ldxguid -lole32 -luuid
 * Optional argument: output file.
 */
#define COBJMACROS
#include <windows.h>
#include <dsound.h>
#include <dmusici.h>
#include <stdio.h>

static FILE *output;
static unsigned checks, failures;
#define CHECK(condition, ...) do { ++checks; if (!(condition)) { \
    ++failures; fprintf(output, "FAIL line %u: ", __LINE__); \
    fprintf(output, __VA_ARGS__); fputc('\n', output); } } while (0)

static void test_init(HWND window, DWORD path_type, BOOL supplied)
{
    IDirectMusicPerformance8 *performance = NULL;
    IDirectMusic *music = NULL;
    IDirectMusic8 *music8 = NULL;
    IDirectSound *sound = NULL;
    IDirectSound8 *sound8 = NULL, *provided = NULL;
    IUnknown *identity = NULL, *original_identity = NULL;
    DSCAPS caps = {0};
    HRESULT hr;

    fprintf(output, "CASE path=%lu supplied=%u\n", path_type, supplied);
    hr = CoCreateInstance(&CLSID_DirectMusicPerformance, NULL, CLSCTX_INPROC_SERVER,
            &IID_IDirectMusicPerformance8, (void **)&performance);
    CHECK(hr == S_OK && performance, "Create performance: %#lx", hr);
    if (!performance) goto done;
    if (supplied)
    {
        hr = DirectSoundCreate8(NULL, &provided, NULL);
        CHECK(hr == S_OK && provided, "DirectSoundCreate8: %#lx", hr);
        if (!provided) goto done;
        hr = IDirectSound8_SetCooperativeLevel(provided, window, DSSCL_PRIORITY);
        CHECK(hr == S_OK, "SetCooperativeLevel: %#lx", hr);
        sound = (IDirectSound *)provided;
    }
    hr = IDirectMusicPerformance8_InitAudio(performance, &music, &sound, window,
            path_type, 64, DMUS_AUDIOF_ALL, NULL);
    CHECK(hr == S_OK, "InitAudio: %#lx", hr);
    CHECK(music != NULL, "Missing DirectMusic output");
    CHECK(sound != NULL, "Missing DirectSound output");
    if (FAILED(hr)) goto done;
    if (music)
    {
        hr = IDirectMusic_QueryInterface(music, &IID_IDirectMusic8, (void **)&music8);
        CHECK(hr == S_OK && music8, "Query DirectMusic8: %#lx", hr);
    }
    if (sound)
    {
        hr = IDirectSound_QueryInterface(sound, &IID_IDirectSound8, (void **)&sound8);
        CHECK(hr == S_OK && sound8, "Query DirectSound8: %#lx", hr);
    }
    if (supplied && sound)
    {
        hr = IDirectSound_QueryInterface(sound, &IID_IUnknown, (void **)&identity);
        CHECK(hr == S_OK, "Output identity: %#lx", hr);
        hr = IDirectSound8_QueryInterface(provided, &IID_IUnknown, (void **)&original_identity);
        CHECK(hr == S_OK, "Supplied identity: %#lx", hr);
        CHECK(identity == original_identity, "Supplied sound object was replaced");
    }
    hr = IDirectMusicPerformance8_CloseDown(performance);
    CHECK(hr == S_OK, "CloseDown: %#lx", hr);
    if (sound8)
    {
        caps.dwSize = sizeof(caps);
        hr = IDirectSound8_GetCaps(sound8, &caps);
        CHECK(hr == S_OK, "Retained sound interface after CloseDown: %#lx", hr);
    }
done:
    if (identity) IUnknown_Release(identity);
    if (original_identity) IUnknown_Release(original_identity);
    if (music8) IDirectMusic8_Release(music8);
    if (music) IDirectMusic_Release(music);
    if (sound8) IDirectSound8_Release(sound8);
    if (sound) IDirectSound_Release(sound);
    if (performance) IDirectMusicPerformance8_Release(performance);
    fflush(output);
}

int main(int argc, char **argv)
{
    static const DWORD paths[] = {0, DMUS_APATH_SHARED_STEREOPLUSREVERB,
                                 DMUS_APATH_DYNAMIC_STEREO};
    HWND window;
    unsigned i;
    output = argc > 1 ? fopen(argv[1], "w") : stdout;
    if (!output) return 2;
    CoInitialize(NULL);
    window = CreateWindowA("STATIC", "DirectMusic init probe", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 200, NULL, NULL, NULL, NULL);
    CHECK(window != NULL, "CreateWindow: %lu", GetLastError());
    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
    {
        test_init(window, paths[i], FALSE);
        test_init(window, paths[i], TRUE);
    }
    DestroyWindow(window);
    CoUninitialize();
    fprintf(output, "RESULT checks=%u failures=%u\n", checks, failures);
    if (output != stdout) fclose(output);
    return failures ? 1 : 0;
}
