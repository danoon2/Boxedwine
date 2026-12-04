/* Exercise emissive material and specular power in the fixed-function pipeline.
 * i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror d3d9_material_probe.c \
 *     -o D3D9MaterialProbe.exe -ld3d9 -lm
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { \
    printf("MATERIAL FAIL line=%d hr=%08lx\n", __LINE__, (unsigned long)hr_); \
    return 2; } } while (0)

struct vertex { float x, y, z, nx, ny, nz; };

int main(void)
{
    WNDCLASSA cls = {0};
    HWND window;
    IDirect3D9 *d3d;
    IDirect3DDevice9 *device = NULL;
    IDirect3DSurface9 *target = NULL, *copy = NULL;
    D3DPRESENT_PARAMETERS present = {0};
    D3DMATRIX identity = {0};
    D3DLIGHT9 light = {0};
    const float powers[] = {0, 4, 16, 64};
    struct vertex vertices[] = {
        {-1, -1, .5f, 0, 0, -1}, {-1, 1, .5f, 0, 0, -1},
        {1, -1, .5f, 0, 0, -1}, {1, 1, .5f, 0, 0, -1}
    };
    unsigned test, channel, failures = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    cls.lpfnWndProc = DefWindowProcA;
    cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "BoxedwineD3D9MaterialProbe";
    if (!RegisterClassA(&cls)) return 2;
    window = CreateWindowA(cls.lpszClassName, "FFP material probe", WS_POPUP,
            0, 0, 320, 240, NULL, NULL, cls.hInstance, NULL);
    if (!window) return 2;
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 2;

    present.Windowed = TRUE;
    present.hDeviceWindow = window;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.BackBufferWidth = 320;
    present.BackBufferHeight = 240;
    present.BackBufferFormat = D3DFMT_X8R8G8B8;
    present.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    CHECK(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &present, &device));

    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    CHECK(IDirect3DDevice9_SetTransform(device, D3DTS_WORLD, &identity));
    CHECK(IDirect3DDevice9_SetTransform(device, D3DTS_VIEW, &identity));
    CHECK(IDirect3DDevice9_SetTransform(device, D3DTS_PROJECTION, &identity));
    CHECK(IDirect3DDevice9_SetFVF(device, D3DFVF_XYZ | D3DFVF_NORMAL));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, TRUE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_COLORVERTEX, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_LOCALVIEWER, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_NORMALIZENORMALS, TRUE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_AMBIENT, 0));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_FOGENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    CHECK(IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    CHECK(IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1));
    CHECK(IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE));

    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Direction.x = .8f;
    light.Direction.z = .6f;
    light.Specular.r = light.Specular.g = light.Specular.b = 1;
    CHECK(IDirect3DDevice9_SetLight(device, 0, &light));
    CHECK(IDirect3DDevice9_LightEnable(device, 0, TRUE));
    CHECK(IDirect3DDevice9_GetRenderTarget(device, 0, &target));
    CHECK(IDirect3DDevice9_CreateOffscreenPlainSurface(device, 320, 240,
            D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));

    for (test = 0; test < 4; ++test)
    {
        D3DMATERIAL9 material = {0};
        D3DLOCKED_RECT lock;
        DWORD color;
        int expected[3], actual[3], passed = 1;

        material.Diffuse.a = material.Ambient.a = material.Specular.a = material.Emissive.a = 1;
        if (!test)
        {
            material.Emissive.r = .125f;
            material.Emissive.g = .25f;
            material.Emissive.b = .5f;
            expected[0] = 32;
            expected[1] = 64;
            expected[2] = 128;
        }
        else
        {
            material.Specular.r = material.Specular.g = material.Specular.b = 1;
            material.Power = powers[test];
            /* With a constant viewer and normal (0,0,-1), the half-vector of
             * (-.8,0,-.6) and (0,0,-1) has N.H = sqrt(.8). The entire quad
             * has the same lighting, so interpolation cannot change it. */
            expected[0] = expected[1] = expected[2] =
                    (int)(255 * pow(sqrt(.8), powers[test]) + .5);
        }
        CHECK(IDirect3DDevice9_SetMaterial(device, &material));
        CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_SPECULARENABLE, test != 0));
        CHECK(IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0));
        CHECK(IDirect3DDevice9_BeginScene(device));
        CHECK(IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP,
                2, vertices, sizeof(vertices[0])));
        CHECK(IDirect3DDevice9_EndScene(device));
        CHECK(IDirect3DDevice9_GetRenderTargetData(device, target, copy));
        CHECK(IDirect3DSurface9_LockRect(copy, &lock, NULL, D3DLOCK_READONLY));
        color = ((DWORD *)((char *)lock.pBits + 120 * lock.Pitch))[160];
        CHECK(IDirect3DSurface9_UnlockRect(copy));
        actual[0] = (color >> 16) & 255;
        actual[1] = (color >> 8) & 255;
        actual[2] = color & 255;
        for (channel = 0; channel < 3; ++channel)
            if (abs(actual[channel] - expected[channel]) > 2) passed = 0;
        failures += !passed;
        printf("MATERIAL case=%u power=%.0f actual=%d,%d,%d expected=%d,%d,%d passed=%d\n",
                test, material.Power, actual[0], actual[1], actual[2],
                expected[0], expected[1], expected[2], passed);
    }

    IDirect3DSurface9_Release(copy);
    IDirect3DSurface9_Release(target);
    IDirect3DDevice9_Release(device);
    IDirect3D9_Release(d3d);
    DestroyWindow(window);
    printf("MATERIAL RESULT cases=4 failures=%u\n", failures);
    return failures ? 3 : 0;
}
