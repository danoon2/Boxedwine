/* Verify that device Reset releases active light slots as well as light objects.
 * Uses an invisible, non-activating window; no game files or timing overrides.
 * cl /O2 /MT d3d9_light_reset_probe.c d3d9.lib user32.lib
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { \
    printf("LIGHT_RESET API_FAIL line=%d hr=%08lx\n", __LINE__, (unsigned long)hr_); \
    return 2; } } while (0)

struct vertex { float x, y, z, nx, ny, nz; };
static unsigned checks, failures;

static int configure(IDirect3DDevice9 *device)
{
    D3DMATRIX identity = {0};
    D3DMATERIAL9 material = {0};
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    material.Diffuse.r = material.Diffuse.g = material.Diffuse.b = material.Diffuse.a = 1;
    CHECK(IDirect3DDevice9_SetTransform(device, D3DTS_WORLD, &identity));
    CHECK(IDirect3DDevice9_SetTransform(device, D3DTS_VIEW, &identity));
    CHECK(IDirect3DDevice9_SetTransform(device, D3DTS_PROJECTION, &identity));
    CHECK(IDirect3DDevice9_SetFVF(device, D3DFVF_XYZ | D3DFVF_NORMAL));
    CHECK(IDirect3DDevice9_SetMaterial(device, &material));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, TRUE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_COLORVERTEX, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_AMBIENT, 0));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_FOGENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetRenderState(device, D3DRS_SPECULARENABLE, FALSE));
    CHECK(IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    CHECK(IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    return 0;
}

static int render(IDirect3DDevice9 *device, unsigned cycle, const char *label,
        unsigned red, unsigned green, unsigned blue)
{
    struct vertex vertices[] = {
        {-1, -1, .5f, 0, 0, -1}, {-1, 1, .5f, 0, 0, -1},
        {1, -1, .5f, 0, 0, -1}, {1, 1, .5f, 0, 0, -1}
    };
    IDirect3DSurface9 *target = NULL, *copy = NULL;
    D3DLOCKED_RECT lock;
    DWORD color;
    int actual[3], expected[3] = {(int)red, (int)green, (int)blue};
    unsigned channel;
    int passed = 1;

    CHECK(IDirect3DDevice9_GetRenderTarget(device, 0, &target));
    CHECK(IDirect3DDevice9_CreateOffscreenPlainSurface(device, 64, 64,
            D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    CHECK(IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0));
    CHECK(IDirect3DDevice9_BeginScene(device));
    CHECK(IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(vertices[0])));
    CHECK(IDirect3DDevice9_EndScene(device));
    CHECK(IDirect3DDevice9_GetRenderTargetData(device, target, copy));
    CHECK(IDirect3DSurface9_LockRect(copy, &lock, NULL, D3DLOCK_READONLY));
    color = ((DWORD *)((char *)lock.pBits + 32 * lock.Pitch))[32];
    CHECK(IDirect3DSurface9_UnlockRect(copy));
    IDirect3DSurface9_Release(copy);
    IDirect3DSurface9_Release(target);
    actual[0] = (color >> 16) & 255; actual[1] = (color >> 8) & 255; actual[2] = color & 255;
    for (channel = 0; channel < 3; ++channel)
        if (abs(actual[channel] - expected[channel]) > 2) passed = 0;
    ++checks; failures += !passed;
    printf("LIGHT_RESET cycle=%u case=%s actual=%d,%d,%d expected=%u,%u,%u passed=%d\n",
            cycle, label, actual[0], actual[1], actual[2], red, green, blue, passed);
    return 0;
}

int main(void)
{
    WNDCLASSA cls = {0};
    HWND window;
    IDirect3D9 *d3d;
    IDirect3DDevice9 *device = NULL;
    D3DPRESENT_PARAMETERS present = {0};
    D3DCAPS9 caps;
    unsigned cycle, i, count;
    setvbuf(stdout, NULL, _IONBF, 0);
    cls.lpfnWndProc = DefWindowProcA; cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "BoxedwineLightResetProbe";
    if (!RegisterClassA(&cls)) return 2;
    window = CreateWindowExA(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, cls.lpszClassName,
            "Light reset probe", WS_POPUP, 0, 0, 64, 64, NULL, NULL, cls.hInstance, NULL);
    if (!window || !(d3d = Direct3DCreate9(D3D_SDK_VERSION))) return 2;
    present.Windowed = TRUE; present.hDeviceWindow = window;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.BackBufferWidth = present.BackBufferHeight = 64;
    present.BackBufferFormat = D3DFMT_X8R8G8B8;
    present.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    CHECK(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &present, &device));
    CHECK(IDirect3DDevice9_GetDeviceCaps(device, &caps));
    count = caps.MaxActiveLights < 8 ? caps.MaxActiveLights : 8;
    if (!count) return 2;
    printf("LIGHT_RESET active_light_slots=%u\n", count);
    for (cycle = 0; cycle < 5; ++cycle)
    {
        D3DLIGHT9 light = {0};
        if (configure(device)) return 2;
        light.Type = D3DLIGHT_DIRECTIONAL; light.Direction.z = 1;
        light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f / count;
        for (i = 0; i < count; ++i)
        {
            CHECK(IDirect3DDevice9_SetLight(device, i, &light));
            CHECK(IDirect3DDevice9_LightEnable(device, i, TRUE));
        }
        if (render(device, cycle, "before-reset", 255, 255, 255)) return 2;
        CHECK(IDirect3DDevice9_Reset(device, &present));
        if (configure(device)) return 2;
        if (render(device, cycle, "reset-no-lights", 0, 0, 0)) return 2;
        light.Diffuse.r = .25f; light.Diffuse.g = .5f; light.Diffuse.b = .75f;
        CHECK(IDirect3DDevice9_SetLight(device, 100, &light));
        CHECK(IDirect3DDevice9_LightEnable(device, 100, TRUE));
        if (render(device, cycle, "new-light", 64, 128, 191)) return 2;
        CHECK(IDirect3DDevice9_LightEnable(device, 100, FALSE));
        if (render(device, cycle, "disabled-light", 0, 0, 0)) return 2;
        CHECK(IDirect3DDevice9_LightEnable(device, 100, TRUE));
        if (render(device, cycle, "reenabled-light", 64, 128, 191)) return 2;
        CHECK(IDirect3DDevice9_LightEnable(device, 100, FALSE));
    }
    IDirect3DDevice9_Release(device); IDirect3D9_Release(d3d); DestroyWindow(window);
    printf("LIGHT_RESET RESULT checks=%u failures=%u\n", checks, failures);
    return failures ? 3 : 0;
}
