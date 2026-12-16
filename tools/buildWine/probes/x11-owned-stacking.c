/* Compare Win32 window order with the pixels actually presented by the driver.
 * Uses only Win32 APIs, so the same executable also runs on Windows 98.
 * Run on a private desktop: the test creates overlapping windows at (64,64).
 */
#include <windows.h>

static HWND windows[7];
static const COLORREF colors[7] = { RGB(255,0,0), RGB(0,0,255), RGB(0,255,0),
                                  RGB(255,255,0), RGB(255,0,255), RGB(0,255,255), RGB(255,255,255) };
static const char *names[7] = { "owner A", "owned B", "nested C", "unrelated D", "owned E", "topmost T", "thread-owned W" };
static HANDLE output, serial, worker_ready;
static unsigned int checks, failures;
static char line[1024];

static void log_line(const char *text)
{
    DWORD written, size = lstrlenA(text);
    if (output != INVALID_HANDLE_VALUE) WriteFile(output, text, size, &written, NULL);
    if (serial != INVALID_HANDLE_VALUE) WriteFile(serial, text, size, &written, NULL);
}

static void pump(void)
{
    MSG msg;
    DWORD end = GetTickCount() + 250;
    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(10);
    } while ((LONG)(end - GetTickCount()) > 0);
    GdiFlush();
}

static int index_of(HWND hwnd)
{
    unsigned int i;
    for (i = 0; i < 7; ++i) if (windows[i] == hwnd) return i;
    return -1;
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY && hwnd == windows[6]) PostQuitMessage(0);
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT paint;
        RECT rect;
        HBRUSH brush;
        int index = index_of(hwnd);
        BeginPaint(hwnd, &paint);
        GetClientRect(hwnd, &rect);
        brush = CreateSolidBrush(index < 0 ? 0 : colors[index]);
        FillRect(paint.hdc, &rect, brush);
        DeleteObject(brush);
        EndPaint(hwnd, &paint);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void check(const char *name)
{
    HWND hwnd, top = NULL;
    char order[16];
    int index, count = 0;
    COLORREF actual, expected;
    HDC dc;
    unsigned int i;
    pump();
    for (i = 0; i < 7; ++i)
        if (IsWindowVisible(windows[i])) RedrawWindow(windows[i], NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    pump();
    for (hwnd = GetTopWindow(NULL); hwnd; hwnd = GetWindow(hwnd, GW_HWNDNEXT))
    {
        if ((index = index_of(hwnd)) < 0 || !IsWindowVisible(hwnd)) continue;
        if (!top) top = hwnd;
        if (count < 15) order[count++] = "ABCDETW"[index];
    }
    order[count] = 0;
    dc = GetDC(NULL);
    actual = GetPixel(dc, 160, 160);
    ReleaseDC(NULL, dc);
    expected = top ? colors[index_of(top)] : CLR_INVALID;
    ++checks;
    if (actual != expected) ++failures;
    wsprintfA(line, "%s %s order=%s pixel=%06lx expected=%06lx\r\n",
              actual == expected ? "PASS" : "FAIL", name, order, actual, expected);
    log_line(line);
    /* Owned popups are smaller than A and D. This point catches a driver
     * incorrectly raising A along with a popup, even while that popup covers
     * the first sample. */
    for (hwnd = GetTopWindow(NULL); hwnd; hwnd = GetWindow(hwnd, GW_HWNDNEXT))
    {
        RECT rect;
        if ((index = index_of(hwnd)) < 0 || !IsWindowVisible(hwnd)) continue;
        GetWindowRect(hwnd, &rect);
        if (rect.left > 80 || rect.top > 80 || rect.right <= 80 || rect.bottom <= 80) continue;
        dc = GetDC(NULL);
        actual = GetPixel(dc, 80, 80);
        ReleaseDC(NULL, dc);
        ++checks;
        if (actual != colors[index])
        {
            ++failures;
            wsprintfA(line, "FAIL %s owner-area pixel=%06lx expected=%06lx\r\n", name, actual, colors[index]);
            log_line(line);
        }
        break;
    }
    /* The owned-window invariant must also hold in the logical order. */
    for (i = 1; i < 7; ++i)
    {
        HWND owner = GetWindow(windows[i], GW_OWNER);
        if (!owner || !IsWindowVisible(windows[i]) || !IsWindowVisible(owner)) continue;
        for (hwnd = GetTopWindow(NULL); hwnd && hwnd != owner && hwnd != windows[i];
             hwnd = GetWindow(hwnd, GW_HWNDNEXT)) {}
        ++checks;
        if (hwnd != windows[i])
        {
            ++failures;
            wsprintfA(line, "FAIL %s: %s is below its owner\r\n", name, names[i]);
            log_line(line);
        }
    }
}

static void position(unsigned int index, HWND after, UINT flags)
{
    SetWindowPos(windows[index], after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | flags);
}

/* Assign the owner after the hidden popup has already been placed below it.
 * A SWP_NOZORDER show must still put B above A, without raising either past D.
 * Check both the Win32 list and the pixels, including after D goes away. */
static void check_late_owner(void)
{
    HWND first;

    ShowWindow(windows[2], SW_HIDE);
    ShowWindow(windows[4], SW_HIDE);
    ShowWindow(windows[1], SW_HIDE);
    ShowWindow(windows[5], SW_HIDE);
    SetWindowLongPtrA(windows[1], GWLP_HWNDPARENT, 0);
    position(1, HWND_BOTTOM, 0);
    position(0, HWND_TOP, 0);
    ShowWindow(windows[3], SW_SHOWNOACTIVATE);
    position(3, HWND_TOP, 0);
    SetWindowLongPtrA(windows[1], GWLP_HWNDPARENT, (LONG_PTR)windows[0]);
    position(1, NULL, SWP_NOZORDER | SWP_SHOWWINDOW);
    check("show popup with late owner below unrelated window");
    for (first = GetTopWindow(NULL); first; first = GetWindow(first, GW_HWNDNEXT))
        if (index_of(first) >= 0 && IsWindowVisible(first)) break;
    ++checks;
    if (first != windows[3] || GetWindow(windows[1], GW_OWNER) != windows[0] || !IsWindowVisible(windows[1]))
    {
        ++failures;
        log_line("FAIL late owner: expected visible B owned by A, with D on top\r\n");
    }
    ShowWindow(windows[3], SW_HIDE);
    check("reveal popup with late owner");
}

static DWORD WINAPI worker_proc(void *argument)
{
    MSG msg;
    HINSTANCE instance = GetModuleHandleA(NULL);
    (void)argument;
    windows[6] = CreateWindowA("owned_stacking_probe", names[6], WS_POPUP,
                               96, 96, 240, 160, windows[0], NULL, instance, NULL);
    ShowWindow(windows[6], SW_SHOWNOACTIVATE);
    SetEvent(worker_ready);
    if (!windows[6]) return 1;
    while (GetMessageA(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}

void __cdecl entry(void)
{
    static WNDCLASSA wc;
    static DCB dcb;
    unsigned int i;
    DWORD end;
    HANDLE worker;
    HINSTANCE instance = GetModuleHandleA(NULL);
    output = CreateFileA("C:\\stack.log", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    serial = CreateFileA("COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (serial != INVALID_HANDLE_VALUE)
    {
        dcb.DCBlength = sizeof(dcb);
        GetCommState(serial, &dcb);
        dcb.BaudRate = CBR_115200; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
        dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fOutX = dcb.fInX = FALSE;
        SetCommState(serial, &dcb);
    }
    log_line("Owned-window stacking probe\r\n");
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = "owned_stacking_probe";
    RegisterClassA(&wc);
    for (i = 0; i < 6; ++i)
    {
        HWND owner = (i == 1 || i == 4) ? windows[0] : (i == 2 ? windows[1] : NULL);
        windows[i] = CreateWindowExA(i == 5 ? WS_EX_TOPMOST : 0, wc.lpszClassName, names[i],
                                     WS_POPUP, owner ? 96 : 64, owner ? 96 : 64,
                                     owner ? 240 : 320, owner ? 160 : 240, owner, NULL, instance, NULL);
        if (!windows[i]) { log_line("FAIL CreateWindow\r\n"); ExitProcess(2); }
    }
    ShowWindow(windows[1], SW_SHOWNOACTIVATE); check("show popup before owner");
    ShowWindow(windows[0], SW_SHOW); check("show owner after popup");
    SetForegroundWindow(windows[0]); SetFocus(windows[0]); check("focus owner");
    position(0, HWND_TOP, 0); check("raise owner");
    ShowWindow(windows[2], SW_SHOWNOACTIVATE); check("show nested popup");
    SetForegroundWindow(windows[0]); SetFocus(windows[0]); check("focus nested owner");
    ShowWindow(windows[4], SW_SHOWNOACTIVATE); check("show second owned popup");
    ShowWindow(windows[3], SW_SHOW); check("activate unrelated window");
    /* Keep NOOWNERZORDER separate from the nested-popup test: Windows 98
     * can move an intermediate owner above its own popup with that flag. */
    position(4, HWND_TOP, SWP_NOOWNERZORDER); check("raise popup without owner");
    position(0, HWND_TOP, 0); check("raise owner with several popups");
    position(0, HWND_BOTTOM, 0); check("lower owner");
    position(4, HWND_BOTTOM, 0); check("lower owned popup");
    position(1, windows[3], 0); check("place popup after unrelated window");
    ShowWindow(windows[5], SW_SHOWNOACTIVATE); check("show unrelated topmost");
    SetForegroundWindow(windows[0]); SetFocus(windows[0]); check("activate owner below topmost");
    position(3, HWND_TOP, 0); check("raise unrelated below topmost");
    position(5, HWND_NOTOPMOST, 0); check("remove topmost");
    ShowWindow(windows[1], SW_HIDE); check("hide popup");
    ShowWindow(windows[1], SW_SHOWNOACTIVATE); check("show popup again");
    position(0, NULL, SWP_NOZORDER); check("no z-order change");
    SetWindowPos(windows[2], NULL, 97, 96, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
    check("move nested popup without changing order");
    position(0, HWND_TOPMOST, 0); check("make owner topmost");
    position(3, HWND_TOP, 0); check("raise unrelated below topmost family");
    position(0, HWND_NOTOPMOST, 0); check("remove owner topmost");
    worker_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    worker = CreateThread(NULL, 0, worker_proc, NULL, 0, NULL);
    end = GetTickCount() + 5000;
    while (worker && WaitForSingleObject(worker_ready, 0) != WAIT_OBJECT_0 &&
           (LONG)(end - GetTickCount()) > 0) pump();
    ++checks;
    if (!worker || !windows[6]) { ++failures; log_line("FAIL worker startup\r\n"); }
    else
    {
        check("show cross-thread owned popup");
        SetForegroundWindow(windows[0]); SetFocus(windows[0]); check("activate cross-thread owner");
        position(0, HWND_TOP, 0); check("raise cross-thread owner");
        PostMessageA(windows[6], WM_CLOSE, 0, 0);
        end = GetTickCount() + 5000;
        while (WaitForSingleObject(worker, 0) != WAIT_OBJECT_0 &&
               (LONG)(end - GetTickCount()) > 0) pump();
        ++checks;
        if (WaitForSingleObject(worker, 0) != WAIT_OBJECT_0)
        { ++failures; log_line("FAIL worker shutdown\r\n"); }
        windows[6] = NULL;
        check("destroy cross-thread popup");
    }
    if (worker) CloseHandle(worker);
    if (worker_ready) CloseHandle(worker_ready);
    check_late_owner();
    wsprintfA(line, "RESULT checks=%u failures=%u\r\n", checks, failures);
    log_line(line);
    DestroyWindow(windows[2]); DestroyWindow(windows[4]); DestroyWindow(windows[1]);
    DestroyWindow(windows[5]); DestroyWindow(windows[3]); DestroyWindow(windows[0]);
    if (serial != INVALID_HANDLE_VALUE) CloseHandle(serial);
    if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
    ExitProcess(failures != 0);
}
