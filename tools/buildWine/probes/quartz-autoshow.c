/* Build for a 32-bit Wine guest:
 * i686-w64-mingw32-gcc quartz-autoshow.c -o quartz-autoshow.exe -lole32 -lstrmiids -luuid
 *
 * Query the HWND via IOverlay. IVideoWindow::get_Visible itself requires a
 * connected pin, so it cannot detect an empty window taking focus.
 */
#define COBJMACROS
#include <windows.h>
#include <dshow.h>
#include <stdio.h>

static int check_renderer(const char *name, const CLSID *clsid)
{
    IBaseFilter *renderer = NULL;
    IEnumPins *pins = NULL;
    IPin *pin = NULL;
    IOverlay *overlay = NULL;
    HWND window = NULL;
    HRESULT hr;
    int failures = 0;

#define REQUIRE(call) do { \
    hr = (call); \
    if (hr != S_OK) { printf("%s: %s returned %#lx\n", name, #call, hr); ++failures; goto done; } \
} while (0)

    REQUIRE(CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&renderer));
    REQUIRE(IBaseFilter_EnumPins(renderer, &pins));
    REQUIRE(IEnumPins_Next(pins, 1, &pin, NULL));
    REQUIRE(IPin_QueryInterface(pin, &IID_IOverlay, (void **)&overlay));
    REQUIRE(IOverlay_GetWindowHandle(overlay, &window));
    if (!IsWindow(window) || IsWindowVisible(window))
    {
        printf("%s: expected a hidden renderer window before Pause\n", name);
        ++failures;
        goto done;
    }
    REQUIRE(IBaseFilter_Pause(renderer));
    if (IsWindowVisible(window))
    {
        printf("%s: Pause showed an unconnected window\n", name);
        ++failures;
    }
    REQUIRE(IBaseFilter_Run(renderer, 0));
    if (IsWindowVisible(window))
    {
        printf("%s: unconnected window visible during Run\n", name);
        ++failures;
    }

done:
    if (renderer) IBaseFilter_Stop(renderer);
    if (overlay) IOverlay_Release(overlay);
    if (pin) IPin_Release(pin);
    if (pins) IEnumPins_Release(pins);
    if (renderer) IBaseFilter_Release(renderer);
    printf("%s: %d failures\n", name, failures);
    return failures;
#undef REQUIRE
}

int main(void)
{
    int failures;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (FAILED(CoInitialize(NULL))) return 2;
    failures = check_renderer("Video Renderer", &CLSID_VideoRenderer);
    failures += check_renderer("VMR7", &CLSID_VideoMixingRenderer);
    failures += check_renderer("VMR9", &CLSID_VideoMixingRenderer9);
    CoUninitialize();
    return failures != 0;
}
