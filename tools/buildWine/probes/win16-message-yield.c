/* Exercise real Wine Win16 message APIs with a contended, nested Win16 lock.
 * See win16-message-yield.md for the scheduling contract and usage.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef WORD (WINAPI *load16_fn)(const char *);
typedef DWORD (WINAPI *proc16_fn)(DWORD, const char *);
typedef BOOL (WINAPI *callback16_fn)(DWORD, DWORD, DWORD, void *, DWORD *);
typedef void (WINAPI *lock_fn)(void *);
static lock_fn enter_lock, leave_lock;
static CRITICAL_SECTION *win16_lock;
static volatile LONG worker_ran;

#pragma pack(push, 1)
typedef struct { WORD hwnd, message, wp; DWORD lp, time; SHORT x, y; } message16;
typedef struct { WORD last, first, hwnd; DWORD message; } get_args;
typedef struct { WORD flags, last, first, hwnd; DWORD message; } peek_args;
#pragma pack(pop)

static DWORD WINAPI worker(void *unused)
{
    (void)unused;
    enter_lock(win16_lock);
    InterlockedIncrement(&worker_ran);
    leave_lock(win16_lock);
    return 0;
}

int main(int argc, char **argv)
{
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    load16_fn load16 = (load16_fn)GetProcAddress(kernel, (LPCSTR)35);
    proc16_fn proc16 = (proc16_fn)GetProcAddress(kernel, (LPCSTR)37);
    callback16_fn callback = (callback16_fn)GetProcAddress(kernel, (LPCSTR)55);
    void (WINAPI *get_lock)(void **) = (void *)GetProcAddress(kernel, (LPCSTR)93);
    DWORD (WINAPI *map_ls)(void *) = (void *)GetProcAddress(kernel, "MapLS");
    void (WINAPI *unmap_ls)(DWORD) = (void *)GetProcAddress(kernel, "UnMapLS");
    DWORD get16, peek16, mapped;
    WORD user16;
    message16 msg16;
    MSG msg;
    unsigned i, round, failures = 0, maximum_calls = 0;
    unsigned rounds = 3;
    char *end_arg, summary[128];
    struct { const char *name; UINT message; BOOL peek; WORD flags; BOOL yields; } cases[] = {
        {"GetMessage timer", WM_TIMER, FALSE, 0, TRUE},
        {"GetMessage paint", WM_PAINT, FALSE, 0, TRUE},
        {"GetMessage posted application", WM_APP, FALSE, 0, FALSE},
        {"PeekMessage timer", WM_TIMER, TRUE, PM_REMOVE, TRUE},
        {"PeekMessage paint retained", WM_PAINT, TRUE, PM_NOREMOVE, TRUE},
        {"PeekMessage timer no yield", WM_TIMER, TRUE, PM_REMOVE | PM_NOYIELD, FALSE},
        {"PeekMessage paint no yield", WM_PAINT, TRUE, PM_NOREMOVE | PM_NOYIELD, FALSE},
        {"PeekMessage posted application", WM_APP, TRUE, PM_REMOVE, FALSE},
        {"GetMessage quit", WM_QUIT, FALSE, 0, FALSE},
    };
    if (argc > 2) return 2;
    if (argc == 2)
    {
        unsigned long value = strtoul(argv[1], &end_arg, 10);
        if (!*argv[1] || *end_arg || value < 1 || value > 100) return 2;
        rounds = value;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    enter_lock = (lock_fn)GetProcAddress(kernel, (LPCSTR)97);
    leave_lock = (lock_fn)GetProcAddress(kernel, (LPCSTR)98);
    if (!load16 || !proc16 || !callback || !get_lock || !map_ls || !unmap_ls || !enter_lock || !leave_lock)
    {
        puts("ERROR: required Wine Win16 APIs missing");
        return 2;
    }
    user16 = load16("user.exe");
    get16 = proc16(user16, (const char *)108);
    peek16 = proc16(user16, (const char *)109);
    get_lock((void **)&win16_lock);
    printf("Win16 user=%04x get=%08lx peek=%08lx lock=%p\n", user16, get16, peek16, win16_lock);
    if (user16 < 32 || !get16 || !peek16 || !win16_lock) return 2;
    mapped = map_ls(&msg16);
    PeekMessageA(&msg, NULL, 0, 0, PM_NOREMOVE);
    for (round = 0; round < rounds; ++round)
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        HANDLE thread;
        DWORD end, returned = 0;
        BOOL ok = TRUE, yielded;
        unsigned calls = 0;
        LONG depth;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {}
        InterlockedExchange(&worker_ran, 0);
        ZeroMemory(&msg16, sizeof(msg16));
        enter_lock(win16_lock);
        enter_lock(win16_lock);
        depth = win16_lock->RecursionCount;
        thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (!thread) return 2;
        end = GetTickCount() + 10000;
        while (win16_lock->LockCount < depth && (LONG)(end - GetTickCount()) > 0) Sleep(1);
        if (win16_lock->LockCount < depth)
        {
            puts("ERROR: worker did not wait on the Win16 lock");
            return 2;
        }
        /* A yield permits another runnable thread; it does not select a
         * particular waiter. Require progress while the queue stays busy,
         * without releasing our nested lock or sleeping in the harness. */
        end = GetTickCount() + 2000;
        do
        {
            BOOL call_ok;
            if (!calls || !cases[i].peek || (cases[i].flags & PM_REMOVE))
                PostThreadMessageA(GetCurrentThreadId(), cases[i].message, 0x1234, 0x5678);
            if (cases[i].peek)
            {
                peek_args args = {cases[i].flags, 0, 0, 0, mapped};
                call_ok = callback(peek16, 0, sizeof(args), &args, &returned);
            }
            else
            {
                get_args args = {0, 0, 0, mapped};
                call_ok = callback(get16, 0, sizeof(args), &args, &returned);
            }
            ++calls;
            ok = ok && call_ok && !!LOWORD(returned) == (cases[i].peek || cases[i].message != WM_QUIT) &&
                 msg16.message == cases[i].message &&
                 msg16.wp == 0x1234 && msg16.lp == 0x5678 &&
                 win16_lock->OwningThread == (HANDLE)(ULONG_PTR)GetCurrentThreadId() &&
                 win16_lock->RecursionCount == depth;
        } while (ok && !worker_ran && calls < 128 && (LONG)(end - GetTickCount()) > 0);
        if (cases[i].yields && calls > maximum_calls) maximum_calls = calls;
        yielded = worker_ran != 0;
        ok = ok && yielded == cases[i].yields;
        if (!ok) printf("FAIL: %s; yielded=%u expected=%u message=%04x depth=%ld/%ld\n",
               cases[i].name, yielded, cases[i].yields,
               msg16.message, win16_lock->RecursionCount, depth);
        if (!ok) ++failures;
        leave_lock(win16_lock);
        leave_lock(win16_lock);
        if (WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0) return 2;
        CloseHandle(thread);
    }
    unmap_ls(mapped);
    printf("MAXIMUM_CALLS: %u\n", maximum_calls);
    snprintf(summary, sizeof(summary), "WIN16_YIELD_RESULT failures=%u cases=%u", failures,
             (unsigned)(rounds * sizeof(cases) / sizeof(cases[0])));
    puts(summary);
    return failures ? 1 : 0;
}
