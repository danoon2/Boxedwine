/* Exercise actual user clipping in fixed-function and programmable vertex paths.
 * Build: i686-w64-mingw32-gcc -O2 -Wall -Wextra <file> -o <exe> -ld3d9
 * Use "absent" to require zero advertised planes when the extension is disabled.
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>

static unsigned int checks, failures, cases;
static const char *phase = "setup";

static int check(int success, unsigned int line, const char *label)
{
    ++checks;
    if (!success)
    {
        ++failures;
        printf("D3D9_CLIP FAIL line=%u phase=%s %s\n", line, phase, label);
    }
    return success;
}

#define CHECK(condition, message) check(!!(condition), __LINE__, message)
#define REQUIRE(condition, message) do { if (!CHECK(condition, message)) goto done; } while (0)
#define HR(operation) do { HRESULT hr = (operation); \
    if (!CHECK(SUCCEEDED(hr), #operation)) { \
        printf("D3D9_CLIP HRESULT=%08lx\n", (unsigned long)hr); goto done; } } while (0)

struct vertex { float x, y, z; DWORD color; };

static void run(IDirect3D9 *d3d, HWND window, DWORD behavior, int shader)
{
    IDirect3DDevice9 *device = NULL;
    IDirect3DSurface9 *target = NULL, *readback = NULL;
    IDirect3DVertexShader9 *vertex_shader = NULL;
    D3DPRESENT_PARAMETERS parameters = {0};
    D3DMATRIX identity = {0};
    D3DLOCKED_RECT locked;
    unsigned int i, mode, x, y;
    float plane[4], returned[4];
    const struct vertex vertices[] =
    {
        {-1, 1, 0.5f, 0xffff0000}, {1, 1, 0.5f, 0xffff0000},
        {-1, -1, 0.5f, 0xffff0000}, {1, -1, 0.5f, 0xffff0000},
    };
    /* vs_2_0: dcl_position v0; dcl_color v1; mov oPos,v0; mov oD0,v1. */
    const DWORD code[] =
    {
        0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000,
        0x0200001f, 0x8000000a, 0x900f0001,
        0x02000001, 0xc00f0000, 0x90e40000,
        0x02000001, 0xd00f0000, 0x90e40001, 0x0000ffff,
    };

    parameters.Windowed = TRUE;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = parameters.BackBufferHeight = 32;
    parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
    parameters.BackBufferCount = 1;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    phase = shader ? (behavior == D3DCREATE_SOFTWARE_VERTEXPROCESSING ? "SWVP vs2" : "HWVP vs2")
            : (behavior == D3DCREATE_SOFTWARE_VERTEXPROCESSING ? "SWVP FFP" : "HWVP FFP");
    printf("D3D9_CLIP CASE %s\n", phase);
    HR(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, behavior, &parameters, &device));
    HR(IDirect3DDevice9_GetRenderTarget(device, 0, &target));
    HR(IDirect3DDevice9_CreateOffscreenPlainSurface(device, 32, 32,
            D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &readback, NULL));
    for (i = 0; i < 4; ++i) identity.m[i][i] = 1;
    HR(IDirect3DDevice9_SetTransform(device, D3DTS_WORLD, &identity));
    HR(IDirect3DDevice9_SetTransform(device, D3DTS_VIEW, &identity));
    HR(IDirect3DDevice9_SetTransform(device, D3DTS_PROJECTION, &identity));
    HR(IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE));
    HR(IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE));
    HR(IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE));
    HR(IDirect3DDevice9_SetRenderState(device, D3DRS_CLIPPING, TRUE));
    HR(IDirect3DDevice9_SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE));
    if (shader)
    {
        HR(IDirect3DDevice9_CreateVertexShader(device, code, &vertex_shader));
        HR(IDirect3DDevice9_SetVertexShader(device, vertex_shader));
    }

    /* Enable, reverse, add a second plane, disable, then re-enable with a new
     * equation. Sample interior pixels away from rasterization boundaries. */
    for (mode = 0; mode < 6; ++mode)
    {
        plane[0] = mode == 2 ? -1 : 1;
        plane[1] = plane[2] = 0;
        plane[3] = mode == 5 ? -0.5f : 0;
        HR(IDirect3DDevice9_SetClipPlane(device, 0, plane));
        HR(IDirect3DDevice9_GetClipPlane(device, 0, returned));
        CHECK(!memcmp(plane, returned, sizeof(plane)), "plane coefficients round-trip");
        plane[0] = 0;
        plane[1] = 1;
        plane[2] = plane[3] = 0;
        HR(IDirect3DDevice9_SetClipPlane(device, 1, plane));
        HR(IDirect3DDevice9_SetRenderState(device, D3DRS_CLIPPLANEENABLE,
                mode == 0 || mode == 4 ? 0 : mode == 3 ? 3 : 1));
        HR(IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0));
        HR(IDirect3DDevice9_BeginScene(device));
        HR(IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(vertices[0])));
        HR(IDirect3DDevice9_EndScene(device));
        HR(IDirect3DDevice9_GetRenderTargetData(device, target, readback));
        HR(IDirect3DSurface9_LockRect(readback, &locked, NULL, D3DLOCK_READONLY));
        for (y = 4; y < 32; y += 8)
        {
            for (x = 4; x < 32; x += 8)
            {
                int drawn = mode == 0 || mode == 4 ? 1 : mode == 1 ? x > 16
                        : mode == 2 ? x < 16 : mode == 3 ? x > 16 && y < 16 : x > 24;
                DWORD pixel = *(DWORD *)((BYTE *)locked.pBits + y * locked.Pitch + x * 4) & 0xffffff;
                DWORD expected = drawn ? 0xff0000 : 0x0000ff;
                if (!CHECK(pixel == expected, "clipped pixel matches half-space oracle"))
                    printf("D3D9_CLIP PIXEL mode=%u x=%u y=%u actual=%06lx expected=%06lx\n",
                            mode, x, y, (unsigned long)pixel, (unsigned long)expected);
            }
        }
        HR(IDirect3DSurface9_UnlockRect(readback));
        ++cases;
    }

done:
    if (vertex_shader) IDirect3DVertexShader9_Release(vertex_shader);
    if (readback) IDirect3DSurface9_Release(readback);
    if (target) IDirect3DSurface9_Release(target);
    if (device) IDirect3DDevice9_Release(device);
}

int main(int argc, char **argv)
{
    IDirect3D9 *d3d = NULL;
    D3DCAPS9 caps;
    HWND window = NULL;
    unsigned int shader, software;

    setvbuf(stdout, NULL, _IONBF, 0);
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    REQUIRE(d3d, "Direct3DCreate9");
    HR(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps));
    printf("D3D9_CLIP planes=%lu vs=%08lx ps=%08lx\n", (unsigned long)caps.MaxUserClipPlanes,
            (unsigned long)caps.VertexShaderVersion, (unsigned long)caps.PixelShaderVersion);
    if (argc > 1 && !strcmp(argv[1], "absent"))
    {
        CHECK(caps.MaxUserClipPlanes == 0, "unsupported extension advertises zero planes");
        goto done;
    }
    REQUIRE(caps.MaxUserClipPlanes >= 2, "at least two functional user clip planes");
    window = CreateWindowA("static", "Clip distance probe", WS_OVERLAPPEDWINDOW,
            0, 0, 64, 64, NULL, NULL, NULL, NULL);
    REQUIRE(window, "window");
    for (software = 0; software < 2; ++software)
        for (shader = 0; shader < 2; ++shader)
            run(d3d, window, software ? D3DCREATE_SOFTWARE_VERTEXPROCESSING
                    : D3DCREATE_HARDWARE_VERTEXPROCESSING, shader);
    CHECK(cases == 24, "all hardware/software and fixed/programmed vertex cases completed");

done:
    if (window) DestroyWindow(window);
    if (d3d) IDirect3D9_Release(d3d);
    printf("D3D9_CLIP SUMMARY checks=%u failures=%u cases=%u\n", checks, failures, cases);
    return failures ? 1 : 0;
}
