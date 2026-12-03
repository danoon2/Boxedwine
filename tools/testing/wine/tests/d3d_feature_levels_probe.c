#define COBJMACROS
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <stdio.h>

int main(void)
{
    ID3D10Device *device10 = NULL;
    ID3D11Device *device11 = NULL;
    D3D_FEATURE_LEVEL level = 0;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,
        D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_1
    };
    const D3D_FEATURE_LEVEL required = D3D_FEATURE_LEVEL_10_0;
    HRESULT hr;

    hr = D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0,
            D3D10_SDK_VERSION, &device10);
    printf("CAPS D3D10 hr=%08lx device=%u\n", (unsigned long)hr, device10 != NULL);
    fflush(stdout);
    if (device10) ID3D10Device_Release(device10);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &required, 1,
            D3D11_SDK_VERSION, &device11, &level, NULL);
    printf("CAPS REQUIRE_10_0 hr=%08lx level=%04x device=%u\n",
            (unsigned long)hr, (unsigned int)level, device11 != NULL);
    fflush(stdout);
    if (device11) ID3D11Device_Release(device11);

    device11 = NULL;
    level = 0;
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels,
            sizeof(levels) / sizeof(levels[0]), D3D11_SDK_VERSION, &device11, &level, NULL);
    printf("CAPS MAXIMUM hr=%08lx level=%04x device=%u\n",
            (unsigned long)hr, (unsigned int)level, device11 != NULL);
    if (device11) ID3D11Device_Release(device11);
    puts("CAPS COMPLETE");
    return 0;
}
