/* Exercise Wine's actual joy.cpl property sheets in a private guest. */
#include <windows.h>
#include <commctrl.h>
#include <cpl.h>
#include <stdio.h>
#include <string.h>

static HWND sheet;
static unsigned step, failures;
static BOOL pad, stick;

static BOOL CALLBACK find_sheet(HWND hwnd, LPARAM data)
{
    if (FindWindowExW(hwnd, NULL, WC_TABCONTROLW, NULL)) sheet = hwnd;
    return !sheet;
}

static int items(HWND page, int id, BOOL combo)
{
    HWND control = GetDlgItem(page, id);
    int count = control ? SendMessageW(control, combo ? CB_GETCOUNT : LB_GETCOUNT, 0, 0) : -1;
    WCHAR name[512] = {0};
    if (count > 0) SendMessageW(control, combo ? CB_GETLBTEXT : LB_GETTEXT, 0, (LPARAM)name);
    printf("id=%d count=%d name=%ls\n", id, count, name);
    if (count < 0 || (count && !name[0])) failures++;
    return count;
}

static void CALLBACK advance(HWND unused, UINT msg, UINT_PTR timer, DWORD time)
{
    HWND page;
    if (!sheet) EnumThreadWindows(GetCurrentThreadId(), find_sheet, 0);
    if (!sheet || !(page = PropSheet_GetCurrentPageHwnd(sheet))) return;
    KillTimer(NULL, timer);
    printf("step %u\n", step);
    switch (step % 4)
    {
    case 0:
    {
        int di = items(page, 2000, FALSE), xi = items(page, 2001, FALSE);
        if (di + xi < 1 || (pad && xi != 1) || (stick && di != 1)) failures++;
        break;
    }
    case 1:
        if (items(page, 2100, TRUE) < 1) failures++;
        break;
    case 2:
        if (!GetDlgItem(page, 2200) || (pad && !IsWindowVisible(GetDlgItem(page, 2200)))) failures++;
        break;
    case 3:
        if (items(page, 2300, TRUE) < 1 || items(page, 2301, TRUE) < 1) failures++;
        break;
    }
    if (step == 8)
    {
        PostMessageW(sheet, WM_CLOSE, 0, 0);
        return;
    }
    step++;
    if (!PropSheet_SetCurSel(sheet, NULL, step % 4)) failures++;
    SetTimer(NULL, 0, 700, advance);
}

int main(int argc, char **argv)
{
    HMODULE mod = LoadLibraryW(L"joy.cpl");
    APPLET_PROC run = (APPLET_PROC)GetProcAddress(mod, "CPlApplet");
    if (argc < 3 || !freopen(argv[1], "w", stdout)) return 1;
    setbuf(stdout, NULL);
    pad = !strcmp(argv[2], "pad");
    stick = !strcmp(argv[2], "stick");
    if (!run || !run(NULL, CPL_INIT, 0, 0)) { puts("FAIL init"); return 1; }
    SetTimer(NULL, 0, 700, advance);
    run(NULL, CPL_DBLCLK, 0, 0);
    run(NULL, CPL_STOP, 0, 0);
    run(NULL, CPL_EXIT, 0, 0);
    if (step != 8 || failures) { printf("FAIL joy.cpl failures=%u\n", failures); return 1; }
    puts("PASS joy.cpl");
    return 0;
}
