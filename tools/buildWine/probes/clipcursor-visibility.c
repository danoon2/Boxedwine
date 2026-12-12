/* Copyright (C) 2026 The BoxedWine Team. GPL-2.0-or-later.
 * Check the displayed X11 cursor with clipcursor-visibility.py. GetCursorInfo
 * alone cannot detect a stale native cursor on the independent input thread. */
#include <windows.h>
#include <stdio.h>

static const char *ack_path;
static unsigned stage_index;

static void pump(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    Sleep(10);
}

static void stage(const char *name)
{
    DWORD deadline = GetTickCount() + 10000;
    printf("STAGE %u %s\n", stage_index, name);
    fflush(stdout);
    while ((LONG)(deadline - GetTickCount()) > 0)
    {
        unsigned ack = ~0u;
        FILE *file = fopen(ack_path, "r");
        if (file) { if (fscanf(file, "%u", &ack) != 1) ack = ~0u; fclose(file); }
        if (ack == stage_index) { ++stage_index; return; }
        pump();
    }
    fprintf(stderr, "Timed out at %s\n", name);
    ExitProcess(2);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SETCURSOR) return TRUE; /* Preserve the explicitly selected cursor. */
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int main(int argc, char **argv)
{
    WNDCLASSA cls = {0};
    HWND window;
    RECT clip;
    POINT origin = {0, 0};
    HCURSOR arrow = LoadCursorA(NULL, IDC_ARROW), cross = LoadCursorA(NULL, IDC_CROSS);
    if (argc != 2) return 2;
    ack_path = argv[1];
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "ClipCursorVisibility";
    RegisterClassA(&cls);
    window = CreateWindowA(cls.lpszClassName, "Clipped cursor visibility probe",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 640, 480,
        NULL, NULL, cls.hInstance, NULL);
    if (!window || !arrow || !cross) return 2;
    SetForegroundWindow(window);
    SetFocus(window);
    puts("WINDOW_READY"); fflush(stdout);
    stage("ready");
    ClientToScreen(window, &origin);
    clip.left = origin.x + 40; clip.top = origin.y + 40;
    clip.right = origin.x + 500; clip.bottom = origin.y + 350;
    SetCursorPos(origin.x + 200, origin.y + 150);
    SetCursor(arrow); stage("arrow_reference");
    SetCursor(cross); stage("cross_reference");
    SetCursor(arrow);
    if (!ClipCursor(&clip)) return 3;
    stage("clipped_arrow");
    clip.right -= 20;
    if (!ClipCursor(&clip)) return 3;
    stage("resized_arrow");
    SetCursor(cross); stage("changed_cross");
    ShowCursor(FALSE); stage("hidden_count");
    ClipCursor(NULL);
    if (!ClipCursor(&clip)) return 3;
    stage("reacquired_hidden_count");
    ShowCursor(TRUE); stage("reshown_cross");
    SetCursor(NULL); stage("hidden_null");
    ClipCursor(NULL);
    if (!ClipCursor(&clip)) return 3;
    stage("reacquired_null");
    SetCursor(arrow); stage("restored_arrow");
    ClipCursor(NULL); stage("released_arrow");
    DestroyWindow(window);
    puts("CLIPCURSOR_VISIBILITY_COMPLETE");
    return 0;
}
