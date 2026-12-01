#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

static HWND background, popup;
static COLORREF background_color = RGB(210, 30, 20);

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rect;
        GetClientRect(window, &rect);
        HBRUSH brush = CreateSolidBrush(window == background ? background_color : RGB(20, 190, 50));
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
        EndPaint(window, &ps);
        return 0;
    }
    if (message == WM_KEYDOWN && wp == 'B') {
        background_color = RGB(20, 40, 210);
        InvalidateRect(background, NULL, FALSE);
        UpdateWindow(background);
        GdiFlush();
        puts("BACKGROUND_REPAINTED"); fflush(stdout);
        return 0;
    }
    if (message == WM_KEYDOWN && wp == VK_ESCAPE) {
        DestroyWindow(popup);
        DestroyWindow(background);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window, message, wp, lp);
}

int main(void) {
    WNDCLASSA cls = {0};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandle(NULL);
    cls.lpszClassName = "BoxedwinePopupRedrawProbe";
    if (!RegisterClassA(&cls)) return 2;
    background = CreateWindowExA(0, cls.lpszClassName, "Background", WS_POPUP,
        100, 100, 600, 400, NULL, NULL, cls.hInstance, NULL);
    popup = CreateWindowExA(0, cls.lpszClassName, "Clean foreground", WS_POPUP,
        250, 250, 200, 120, NULL, NULL, cls.hInstance, NULL);
    if (!background || !popup) return 3;
    ShowWindow(background, SW_SHOW); UpdateWindow(background);
    ShowWindow(popup, SW_SHOW); UpdateWindow(popup);
    SetForegroundWindow(popup); SetFocus(popup); GdiFlush();
    puts("POPUP_READY"); fflush(stdout);
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg); DispatchMessageA(&msg);
    }
    return 0;
}
