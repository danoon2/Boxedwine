/* Build: i686-w64-mingw32-gcc -O2 -Wall -Wextra surface-first-expose.c
 *        -o surface-first-expose.exe -lgdi32
 * Run on an isolated Wine X11 display without a compositor. See the companion
 * surface-first-expose.md for coverage, expected failures, and limitations.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

static int failures, checks;
static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void idle(DWORD duration)
{
    MSG msg;
    DWORD start = GetTickCount();
    do {
        /* Process driver events and flush pending GDI output, while leaving
         * WM_PAINT pending as a busy application is allowed to do. */
        PeekMessageA(&msg, NULL, WM_USER, WM_APP, PM_NOREMOVE);
        Sleep(2);
    } while (GetTickCount() - start < duration);
}

static void fill(HWND hwnd, COLORREF color, const RECT *rect)
{
    HDC dc = GetDC(hwnd);
    HBRUSH brush = CreateSolidBrush(color);
    RECT client;
    GetClientRect(hwnd, &client);
    FillRect(dc, rect ? rect : &client, brush);
    DeleteObject(brush);
    ReleaseDC(hwnd, dc);
    ValidateRect(hwnd, rect);
    idle(100);
}

static void check(const char *name, int x, COLORREF expected)
{
    HDC screen = GetDC(NULL);
    COLORREF actual = GetPixel(screen, x, 150);
    ReleaseDC(NULL, screen);
    printf("%s %s actual=%06lx expected=%06lx\n", actual == expected ? "PASS" : "FAIL", name,
           (unsigned long)actual, (unsigned long)expected);
    fflush(stdout);
    ++checks;
    if (actual != expected) ++failures;
}

int main(void)
{
    WNDCLASSA cls = {0};
    HWND background, fresh, cover;
    RECT left = {0, 0, 120, 160};
    if (!GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version")) return 77;
    cls.lpfnWndProc = proc;
    cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "SurfaceFirstExpose";
    RegisterClassA(&cls);
    background = CreateWindowA(cls.lpszClassName, "background", WS_POPUP,
                               100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(background, SW_SHOWNOACTIVATE);
    fill(background, RGB(128, 0, 128), NULL);
    check("background", 150, RGB(128, 0, 128));

    fresh = CreateWindowA(cls.lpszClassName, "unpainted", WS_POPUP,
                         100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(fresh, SW_SHOWNOACTIVATE);
    idle(250);
    check("unpainted expose preserves screen", 150, RGB(128, 0, 128));
    fill(fresh, RGB(255, 255, 255), NULL);
    check("intentional white paint is visible", 150, RGB(255, 255, 255));
    fill(fresh, RGB(255, 0, 0), &left);
    check("partial drawing", 150, RGB(255, 0, 0));
    check("unchanged area", 300, RGB(255, 255, 255));

    cover = CreateWindowA(cls.lpszClassName, "cover", WS_POPUP,
                         100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    fill(cover, RGB(0, 0, 255), NULL);
    check("covered", 150, RGB(0, 0, 255));
    ShowWindow(cover, SW_HIDE);
    idle(250);
    check("painted surface survives expose", 150, RGB(255, 0, 0));
    check("painted white survives expose", 300, RGB(255, 255, 255));
    DestroyWindow(cover);
    DestroyWindow(fresh);
    idle(100);

    /* A partial first draw must not make the untouched half into output. */
    fresh = CreateWindowA(cls.lpszClassName, "partial", WS_POPUP,
                         100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(fresh, SW_SHOWNOACTIVATE);
    {
        HDC dc = GetDC(fresh);
        HBRUSH brush = CreateSolidBrush(RGB(255, 0, 0));
        FillRect(dc, &left, brush);
        DeleteObject(brush);
        ReleaseDC(fresh, dc);
    }
    idle(250);
    check("first partial paint", 150, RGB(255, 0, 0));
    check("first partial paint leaves right side", 300, RGB(128, 0, 128));
    DestroyWindow(fresh);
    idle(100);

    /* Separately flushed rectangles must stay separate when exposed again. */
    fresh = CreateWindowA(cls.lpszClassName, "disjoint", WS_POPUP,
                         100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(fresh, SW_SHOWNOACTIVATE);
    {
        RECT first = {0, 0, 64, 160}, last = {176, 0, 240, 160};
        fill(fresh, RGB(255, 0, 0), &first);
        fill(fresh, RGB(0, 0, 255), &last);
    }
    check("disjoint first rectangle", 150, RGB(255, 0, 0));
    check("disjoint last rectangle", 300, RGB(0, 0, 255));
    check("disjoint untouched gap", 220, RGB(128, 0, 128));
    ValidateRect(fresh, NULL);
    cover = CreateWindowA(cls.lpszClassName, "cover", WS_POPUP,
                         100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    fill(cover, RGB(0, 255, 0), NULL);
    ShowWindow(cover, SW_HIDE);
    idle(250);
    check("exposed first rectangle", 150, RGB(255, 0, 0));
    check("exposed last rectangle", 300, RGB(0, 0, 255));
    /* A server with retained window pixels may not send Expose at all. If
     * the gap was lost, the application must be asked to paint it. */
    {
        HRGN update = CreateRectRgn(0, 0, 0, 0);
        BOOL pending, retained;
        HDC screen = GetDC(NULL);
        retained = GetPixel(screen, 220, 150) == RGB(128, 0, 128);
        ReleaseDC(NULL, screen);
        GetUpdateRgn(fresh, update, FALSE);
        pending = PtInRegion(update, 120, 50);
        printf("%s unpainted gap retained or repaint requested (retained=%d pending=%d)\n",
               pending || retained ? "PASS" : "FAIL", retained, pending);
        ++checks;
        if (!pending && !retained) ++failures;
        DeleteObject(update);
    }
    DestroyWindow(cover);

    /* A replacement surface must keep the pixels copied from the old one. */
    fill(fresh, RGB(255, 0, 0), NULL);
    SetWindowPos(fresh, NULL, 0, 0, 400, 240, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    idle(250);
    check("resize keeps old contents", 150, RGB(255, 0, 0));
    fill(fresh, RGB(0, 0, 255), NULL);
    check("resize paints new area", 450, RGB(0, 0, 255));
    SetWindowPos(fresh, NULL, 0, 0, 200, 140, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    idle(250);
    check("shrink keeps contents", 150, RGB(0, 0, 255));

    /* Shape metadata and the cached color image must still agree. */
    SetWindowRgn(fresh, CreateRectRgn(0, 0, 180, 140), TRUE);
    idle(100);
    check("shaped painted window", 150, RGB(0, 0, 255));
    SetWindowRgn(fresh, NULL, TRUE);
    idle(100);
    check("shape removed", 150, RGB(0, 0, 255));
    DestroyWindow(fresh);
    idle(100);

    {
        typedef BOOL (WINAPI *set_layered_fn)(HWND, COLORREF, BYTE, DWORD);
        set_layered_fn set_layered;
        FARPROC address = GetProcAddress(GetModuleHandleA("user32.dll"), "SetLayeredWindowAttributes");
        /* Avoid casting incompatible function pointer types. */
        union { FARPROC generic; set_layered_fn layered; } fn;
        fn.generic = address;
        set_layered = fn.layered;
        if (set_layered)
        {
            fresh = CreateWindowExA(WS_EX_LAYERED, cls.lpszClassName, "layered", WS_POPUP,
                                    100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
            set_layered(fresh, 0, 255, LWA_ALPHA);
            ShowWindow(fresh, SW_SHOWNOACTIVATE);
            fill(fresh, RGB(255, 0, 0), NULL);
            check("opaque layered drawing", 150, RGB(255, 0, 0));
            cover = CreateWindowA(cls.lpszClassName, "cover", WS_POPUP,
                                 100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
            ShowWindow(cover, SW_SHOWNOACTIVATE);
            fill(cover, RGB(0, 0, 255), NULL);
            ShowWindow(cover, SW_HIDE);
            idle(250);
            check("opaque layered expose", 150, RGB(255, 0, 0));
            DestroyWindow(cover);
            DestroyWindow(fresh);
        }
        else printf("SKIP layered windows are unavailable\n");
    }

    /* Client origins and RTL regions use different coordinate spaces. */
    fresh = CreateWindowA(cls.lpszClassName, "framed", WS_POPUP | WS_CAPTION,
                         100, 100, 240, 200, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(fresh, SW_SHOWNOACTIVATE);
    fill(fresh, RGB(255, 0, 0), NULL);
    check("framed client paint", 150, RGB(255, 0, 0));
    cover = CreateWindowA(cls.lpszClassName, "cover", WS_POPUP,
                         100, 100, 240, 200, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    fill(cover, RGB(0, 0, 255), NULL);
    ShowWindow(cover, SW_HIDE);
    idle(250);
    check("framed client expose", 150, RGB(255, 0, 0));
    DestroyWindow(cover);
    DestroyWindow(fresh);
    idle(100);
    fill(background, RGB(128, 0, 128), NULL);
    fresh = CreateWindowExA(WS_EX_LAYOUTRTL, cls.lpszClassName, "rtl", WS_POPUP,
                           100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(fresh, SW_SHOWNOACTIVATE);
    {
        HDC dc = GetDC(fresh);
        HBRUSH brush = CreateSolidBrush(RGB(255, 0, 0));
        FillRect(dc, &left, brush);
        DeleteObject(brush);
        ReleaseDC(fresh, dc);
    }
    idle(250);
    check("RTL first paint", 300, RGB(255, 0, 0));
    check("RTL untouched side", 150, RGB(128, 0, 128));
    cover = CreateWindowA(cls.lpszClassName, "cover", WS_POPUP,
                         100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    fill(cover, RGB(0, 0, 255), NULL);
    ShowWindow(cover, SW_HIDE);
    idle(250);
    check("RTL exposed paint", 300, RGB(255, 0, 0));
    DestroyWindow(cover);
    DestroyWindow(fresh);
    fresh = CreateWindowA(cls.lpszClassName, "clipped", WS_POPUP,
                         -100, 100, 240, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(fresh, SW_SHOWNOACTIVATE);
    fill(fresh, RGB(255, 0, 0), NULL);
    check("offscreen window paint", 50, RGB(255, 0, 0));
    cover = CreateWindowA(cls.lpszClassName, "cover", WS_POPUP,
                         0, 100, 140, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    fill(cover, RGB(0, 0, 255), NULL);
    ShowWindow(cover, SW_HIDE);
    idle(250);
    check("offscreen window expose", 50, RGB(255, 0, 0));
    DestroyWindow(cover);
    DestroyWindow(fresh);
    DestroyWindow(background);
    printf("RESULT checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
