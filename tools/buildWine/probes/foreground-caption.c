/* Run in an isolated Wine desktop. Reproduce a foreground handoff to a
 * dialog which is already active on its own input queue. */
#include <windows.h>

static HWND dialog, helper;
static HANDLE ready, output;
static BOOL caption;
static unsigned int activations, caption_ons, checks, failures;

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (hwnd == dialog)
    {
        if (msg == WM_NCACTIVATE)
        {
            caption = !!wp;
            if (wp) ++caption_ons;
        }
        if (msg == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE) ++activations;
    }
    if (msg == WM_APP) return SetForegroundWindow(dialog);
    if (msg == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump(void)
{
    MSG msg;
    DWORD end = GetTickCount() + 300;
    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(10);
    } while ((LONG)(end - GetTickCount()) > 0);
}

static DWORD WINAPI run_helper(void *arg)
{
    MSG msg;
    (void)arg;
    helper = CreateWindowA("ForegroundTest", "Helper", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           450, 100, 250, 110, NULL, NULL, GetModuleHandleA(NULL), NULL);
    if (!helper) ExitProcess(2);
    SetForegroundWindow(helper);
    SetEvent(ready);
    while (GetMessageA(&msg, NULL, 0, 0) > 0) DispatchMessageA(&msg);
    return 0;
}

static void check(const char *step, BOOL foreground, unsigned int expected)
{
    char line[256];
    DWORD written;
    BOOL ok;
    pump();
    ok = GetActiveWindow() == dialog && GetFocus() == dialog &&
         GetForegroundWindow() == (foreground ? dialog : helper) &&
         caption == foreground && caption_ons == expected && activations == 1;
    ++checks;
    if (!ok) ++failures;
    wsprintfA(line, "%s %s active=%p focus=%p foreground=%p caption=%d on=%u activations=%u\r\n",
              ok ? "PASS" : "FAIL", step, GetActiveWindow(), GetFocus(), GetForegroundWindow(),
              caption, caption_ons, activations);
    WriteFile(output, line, lstrlenA(line), &written, NULL);
}

void __cdecl entry(void)
{
    WNDCLASSA wc = {0};
    HANDLE thread;
    char line[128];
    DWORD written;
    unsigned int i;

    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "ForegroundTest";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    if (!RegisterClassA(&wc)) ExitProcess(2);
    output = CreateFileA("C:\\foreground.log", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (output == INVALID_HANDLE_VALUE) ExitProcess(2);
    dialog = CreateWindowA("ForegroundTest", "Dialog", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                           100, 100, 250, 110, NULL, NULL, wc.hInstance, NULL);
    ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!dialog || !ready) ExitProcess(2);
    thread = CreateThread(NULL, 0, run_helper, NULL, 0, NULL);
    if (!thread || WaitForSingleObject(ready, 5000) != WAIT_OBJECT_0) ExitProcess(2);
    ShowWindow(dialog, SW_SHOWNOACTIVATE);
    pump();

    for (i = 0; i < 2; ++i)
    {
        SetForegroundWindow(helper);
        pump();
        activations = caption_ons = 0;
        SetActiveWindow(dialog);
        SetFocus(dialog);
        check("active in background", FALSE, 0);

        if (!i) PostMessageA(helper, WM_APP, 0, 0);
        else SetForegroundWindow(dialog);
        check(i ? "local request" : "helper request", TRUE, 1);

        SetForegroundWindow(dialog);
        SetActiveWindow(dialog);
        check("repeated request", TRUE, 1);
    }

    PostMessageA(helper, WM_CLOSE, 0, 0);
    WaitForSingleObject(thread, 2000);
    CloseHandle(thread);
    CloseHandle(ready);
    DestroyWindow(dialog);
    wsprintfA(line, "checks=%u failures=%u\r\n", checks, failures);
    WriteFile(output, line, lstrlenA(line), &written, NULL);
    CloseHandle(output);
    ExitProcess(failures != 0);
}
