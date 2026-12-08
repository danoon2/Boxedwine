/* D3D7 vertex-buffer storage and draw-coherence regression.
 * Build with i686-w64-mingw32-gcc -O2 -Wall -Wextra -o probe.exe <file> -lddraw -ldxguid.
 * The compatibility case deliberately writes through a retained Lock pointer
 * after Unlock + DrawIndexedPrimitiveVB. Default: XYZRHW on the HAL device.
 * --tnl selects hardware transforms; --xyz uses untransformed vertices.
 * --lvertex uses the legacy prelit XYZ + RESERVED1 layout.
 * --discard tests full replacement; --draw-primitive tests nonindexed draws.
 * --legal-only never dereferences an unlocked pointer (use for GPU buffers).
 * --observe-retained reports coherence without requiring it (native research).
 * --expect-stale checks native T&L video-memory caching after an unlocked write.
 * --matrix checks both devices, three layouts, both draw methods and lock modes.
 * Retained-pointer writes are not guaranteed by the DX7 API contract.
 */
#define COBJMACROS
#define DIRECTDRAW_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdio.h>
#include <string.h>

static unsigned tests, failures, completed;
static volatile LONG writing_retained_pointer;
static const char *phase = "setup";
static BOOL xyz, lvertex, tnl, discard, nonindexed, legal_only, observe_retained, expect_stale;
struct vertex { float x, y, z, rhw; DWORD color; };
struct xyz_vertex { float x, y, z; DWORD color; };
struct lit_vertex { float x, y, z; DWORD reserved, color, specular; float u, v; };

#define CHECK(c, text) do { ++tests; if (!(c)) { ++failures; \
    printf("ddraw_vertex_buffer_lifetime_probe.c:%u: Test failed: %s (%s)\n", __LINE__, text, phase); } } while (0)
#define HR(call) do { HRESULT h = (call); ++tests; if (FAILED(h)) { ++failures; \
    printf("ddraw_vertex_buffer_lifetime_probe.c:%u: Test failed: %s hr=%08lx (%s)\n", __LINE__, #call, h, phase); goto done; } } while (0)

static LONG CALLBACK exception_handler(EXCEPTION_POINTERS *info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !writing_retained_pointer)
        return EXCEPTION_CONTINUE_SEARCH;
    printf("LIFETIME_FAULT phase=%s address=%p\n", phase,
            (void *)info->ExceptionRecord->ExceptionInformation[1]);
    printf("0000:vblifetime: %u tests executed (0 marked as todo, %u failures), 0 skipped.\n",
            tests + 1, failures + 1);
    ExitProcess(1);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void draw(IDirect3DDevice7 *device, IDirectDrawSurface7 *target,
        IDirect3DVertexBuffer7 *buffer, DWORD expected)
{
    WORD indices[] = {0, 1, 2};
    DDSURFACEDESC2 lock = {0};
    DWORD pixel;
    HR(IDirect3DDevice7_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0));
    HR(IDirect3DDevice7_BeginScene(device));
    if (nonindexed)
        HR(IDirect3DDevice7_DrawPrimitiveVB(device, D3DPT_TRIANGLELIST, buffer, 0, 3, 0));
    else
        HR(IDirect3DDevice7_DrawIndexedPrimitiveVB(device, D3DPT_TRIANGLELIST, buffer, 0, 3, indices, 3, 0));
    HR(IDirect3DDevice7_EndScene(device));
    lock.dwSize = sizeof(lock);
    HR(IDirectDrawSurface7_Lock(target, NULL, &lock, DDLOCK_WAIT | DDLOCK_READONLY, NULL));
    pixel = *(DWORD *)((BYTE *)lock.lpSurface + 8 * lock.lPitch + 8 * 4) & 0xffffff;
    HR(IDirectDrawSurface7_Unlock(target, NULL));
    printf("LIFETIME_PIXEL phase=%s actual=%06lx expected=%06lx\n", phase, pixel, expected);
    if (expected != 0xffffffff)
        CHECK(pixel == expected, "draw sees current vertex data");
    ++completed;
done: ;
}

static void fill_vertices(void *data, DWORD color, BOOL colors_only)
{
    unsigned i;
    if (lvertex)
    {
        struct lit_vertex *v = data;
        if (!colors_only)
        {
            v[0] = (struct lit_vertex){-1, 1, .5f, 0, color, 0, 0, 0};
            v[1] = (struct lit_vertex){1, 1, .5f, 0, color, 0, 0, 0};
            v[2] = (struct lit_vertex){-1, -1, .5f, 0, color, 0, 0, 0};
        }
        for (i = 0; i < 3; ++i) v[i].color = color;
    }
    else if (xyz)
    {
        struct xyz_vertex *v = data;
        if (!colors_only)
        {
            v[0] = (struct xyz_vertex){-1, 1, .5f, color};
            v[1] = (struct xyz_vertex){1, 1, .5f, color};
            v[2] = (struct xyz_vertex){-1, -1, .5f, color};
        }
        for (i = 0; i < 3; ++i) v[i].color = color;
    }
    else
    {
        struct vertex *v = data;
        if (!colors_only)
        {
            v[0] = (struct vertex){0, 0, .5f, 1, color};
            v[1] = (struct vertex){64, 0, .5f, 1, color};
            v[2] = (struct vertex){0, 64, .5f, 1, color};
        }
        for (i = 0; i < 3; ++i) v[i].color = color;
    }
}

static void run_case(void)
{
    IDirectDraw7 *ddraw = NULL;
    IDirect3D7 *d3d = NULL;
    IDirect3DDevice7 *device = NULL;
    IDirectDrawSurface7 *target = NULL;
    IDirect3DVertexBuffer7 *buffer = NULL;
    DDSURFACEDESC2 surface = {0};
    D3DVERTEXBUFFERDESC desc = {0}, actual = {0};
    D3DVIEWPORT7 viewport = {0, 0, 64, 64, 0, 1};
    void *vertices;
    HWND window = NULL;
    unsigned pass;
    DWORD size, lock_flags, stride;
    LPTOP_LEVEL_EXCEPTION_FILTER handler;

    completed = 0;
    phase = "setup";
    stride = lvertex ? sizeof(struct lit_vertex) : xyz ? sizeof(struct xyz_vertex) : sizeof(struct vertex);
    lock_flags = DDLOCK_WAIT | DDLOCK_WRITEONLY | (discard ? DDLOCK_DISCARDCONTENTS : 0);
    printf("LIFETIME_CONFIG device=%s fvf=%s discard=%u indexed=%u legal_only=%u observe=%u expect_stale=%u\n",
            tnl ? "tnl" : "hal", lvertex ? "lvertex" : xyz ? "xyz" : "xyzrhw", discard, !nonindexed,
            legal_only, observe_retained, expect_stale);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    handler = SetUnhandledExceptionFilter(exception_handler);
    window = CreateWindowA("static", "D3D7 vertex buffer lifetime", WS_OVERLAPPEDWINDOW,
            0, 0, 96, 96, NULL, NULL, NULL, NULL);
    HR(window ? S_OK : E_FAIL);
    HR(DirectDrawCreateEx(NULL, (void **)&ddraw, &IID_IDirectDraw7, NULL));
    {
        DDDEVICEIDENTIFIER2 id = {0};
        if (SUCCEEDED(IDirectDraw7_GetDeviceIdentifier(ddraw, &id, 0)))
            printf("LIFETIME_ADAPTER description=%s driver=%s vendor=%04lx device=%04lx\n",
                    id.szDescription, id.szDriver, id.dwVendorId, id.dwDeviceId);
    }
    HR(IDirectDraw7_SetCooperativeLevel(ddraw, window, DDSCL_NORMAL));
    HR(IDirectDraw7_QueryInterface(ddraw, &IID_IDirect3D7, (void **)&d3d));
    surface.dwSize = sizeof(surface);
    surface.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    surface.dwWidth = surface.dwHeight = 64;
    surface.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE;
    surface.ddpfPixelFormat.dwSize = sizeof(surface.ddpfPixelFormat);
    surface.ddpfPixelFormat.dwFlags = DDPF_RGB;
    surface.ddpfPixelFormat.dwRGBBitCount = 32;
    surface.ddpfPixelFormat.dwRBitMask = 0xff0000;
    surface.ddpfPixelFormat.dwGBitMask = 0xff00;
    surface.ddpfPixelFormat.dwBBitMask = 0xff;
    HR(IDirectDraw7_CreateSurface(ddraw, &surface, &target, NULL));
    HR(IDirect3D7_CreateDevice(d3d, tnl ? &IID_IDirect3DTnLHalDevice : &IID_IDirect3DHALDevice, target, &device));
    HR(IDirect3DDevice7_SetViewport(device, &viewport));
    HR(IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_ZENABLE, FALSE));
    HR(IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_LIGHTING, FALSE));
    HR(IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE));
    /* Match D3DVBCAPS_DONOTCLIP. Native software vertex processing faults on
     * the first draw if clipping is enabled for a buffer without clip data. */
    HR(IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_CLIPPING, FALSE));
    HR(IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    HR(IDirect3DDevice7_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    if (xyz)
    {
        D3DMATRIX matrix = {0};
        matrix._11 = matrix._22 = matrix._33 = matrix._44 = 1;
        HR(IDirect3DDevice7_SetTransform(device, D3DTRANSFORMSTATE_WORLD, &matrix));
        HR(IDirect3DDevice7_SetTransform(device, D3DTRANSFORMSTATE_VIEW, &matrix));
        HR(IDirect3DDevice7_SetTransform(device, D3DTRANSFORMSTATE_PROJECTION, &matrix));
    }

    for (pass = 0; pass < 2; ++pass)
    {
        phase = pass ? "system-memory" : "video-memory";
        desc.dwSize = sizeof(desc);
        desc.dwCaps = D3DVBCAPS_DONOTCLIP | D3DVBCAPS_WRITEONLY | (pass ? D3DVBCAPS_SYSTEMMEMORY : 0);
        desc.dwFVF = lvertex ? D3DFVF_LVERTEX : (xyz ? D3DFVF_XYZ : D3DFVF_XYZRHW) | D3DFVF_DIFFUSE;
        desc.dwNumVertices = 32768;
        printf("LIFETIME_BUFFER pass=%u caps=%08lx fvf=%08lx\n", pass, desc.dwCaps, desc.dwFVF);
        HR(IDirect3D7_CreateVertexBuffer(d3d, &desc, &buffer, 0));
        actual.dwSize = sizeof(actual);
        HR(IDirect3DVertexBuffer7_GetVertexBufferDesc(buffer, &actual));
        CHECK(actual.dwCaps == desc.dwCaps, "reported caps are preserved");
        HR(IDirect3DVertexBuffer7_Lock(buffer, lock_flags, &vertices, &size));
        CHECK(size == desc.dwNumVertices * stride, "reported size");
        memset(vertices, 0, size);
        fill_vertices(vertices, 0xffff0000, FALSE);
        HR(IDirect3DVertexBuffer7_Unlock(buffer));
        draw(device, target, buffer, 0xff0000);
        phase = pass ? "sysmem-retained-pointer" : "vidmem-retained-pointer";
        if (legal_only)
        {
            HR(IDirect3DVertexBuffer7_Lock(buffer, lock_flags, &vertices, &size));
            fill_vertices(vertices, 0xff00ff00, FALSE);
            HR(IDirect3DVertexBuffer7_Unlock(buffer));
        }
        else
        {
            writing_retained_pointer = 1;
            fill_vertices(vertices, 0xff00ff00, TRUE);
            writing_retained_pointer = 0;
        }
        draw(device, target, buffer, observe_retained && !legal_only ? 0xffffffff
                : expect_stale && !pass ? 0xff0000 : 0x00ff00);
        phase = pass ? "sysmem-relock" : "vidmem-relock";
        HR(IDirect3DVertexBuffer7_Lock(buffer, lock_flags, &vertices, &size));
        /* DISCARD makes all previous contents undefined, including positions. */
        fill_vertices(vertices, 0xff0000ff, FALSE);
        HR(IDirect3DVertexBuffer7_Unlock(buffer));
        draw(device, target, buffer, 0x0000ff);
        IDirect3DVertexBuffer7_Release(buffer);
        buffer = NULL;
    }
    CHECK(completed == 6, "six draws completed");
done:
    if (buffer) IDirect3DVertexBuffer7_Release(buffer);
    if (device) IDirect3DDevice7_Release(device);
    if (target) IDirectDrawSurface7_Release(target);
    if (d3d) IDirect3D7_Release(d3d);
    if (ddraw) IDirectDraw7_Release(ddraw);
    if (window) DestroyWindow(window);
    SetUnhandledExceptionFilter(handler);
    printf("LIFETIME_COVERAGE completed=%u expected=6\n", completed);
}

int main(int argc, char **argv)
{
    unsigned i, format, total_completed = 0, option_count = 0;
    BOOL matrix = FALSE;

    setvbuf(stdout, NULL, _IONBF, 0);
    for (i = 1; i < (unsigned)argc; ++i)
    {
        /* The Wine browser harness appends its test-group name. */
        if (!strcmp(argv[i], "vblifetime")) continue;
        ++option_count;
        if (!strcmp(argv[i], "--xyz")) xyz = TRUE;
        else if (!strcmp(argv[i], "--lvertex")) { xyz = TRUE; lvertex = TRUE; }
        else if (!strcmp(argv[i], "--tnl")) tnl = TRUE;
        else if (!strcmp(argv[i], "--discard")) discard = TRUE;
        else if (!strcmp(argv[i], "--draw-primitive")) nonindexed = TRUE;
        else if (!strcmp(argv[i], "--legal-only")) legal_only = TRUE;
        else if (!strcmp(argv[i], "--observe-retained")) observe_retained = TRUE;
        else if (!strcmp(argv[i], "--expect-stale")) expect_stale = TRUE;
        else if (!strcmp(argv[i], "--matrix")) matrix = TRUE;
        else { fprintf(stderr, "Unknown option: %s\n", argv[i]); return 2; }
    }
    if ((matrix && option_count != 1) || (expect_stale && (!tnl || !xyz || nonindexed || legal_only || observe_retained)))
    {
        fprintf(stderr, "Use --matrix alone; --expect-stale requires --tnl and --xyz/--lvertex without legal/observe mode\n");
        return 2;
    }
    if (matrix)
    {
        for (tnl = FALSE; tnl <= TRUE; ++tnl)
        for (format = 0; format < 3; ++format)
        for (discard = FALSE; discard <= TRUE; ++discard)
        for (nonindexed = FALSE; nonindexed <= TRUE; ++nonindexed)
        for (legal_only = FALSE; legal_only <= TRUE; ++legal_only)
        {
            xyz = format != 0;
            lvertex = format == 2;
            expect_stale = tnl && xyz && !nonindexed && !legal_only;
            /* Native indexed T&L draws retain uploaded data. Nonindexed
             * draws differ on the tested driver; record their undefined
             * coherence without imposing a CPU submission policy. */
            observe_retained = tnl && xyz && nonindexed && !legal_only;
            run_case();
            total_completed += completed;
        }
        CHECK(total_completed == 288, "matrix completed 288 draws");
        printf("LIFETIME_MATRIX completed=%u expected=288 cases=48\n", total_completed);
    }
    else run_case();
    printf("0000:vblifetime: %u tests executed (0 marked as todo, %u failures), 0 skipped.\n", tests, failures);
    return failures ? 1 : 0;
}
