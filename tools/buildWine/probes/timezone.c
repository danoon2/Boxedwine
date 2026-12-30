/* Build with i686-w64-mingw32-gcc -O2 timezone.c -o timezone.exe
 * Run in a fresh Boxedwine prefix with Europe/London as /etc/localtime:
 *   /bin/wine C:\timezone.exe
 * Repeat with -env TZ=UTC0 and pass UTC0 to the probe to check overrides.
 * To test startup repair, close Wine after the London run, set StandardName
 * in system.reg to "" or dword:00000001 without changing TimeZoneKeyName,
 * then repeat the London run.
 * March 20 is between the US and UK spring transitions in 2026. MSVCRT
 * uses US DST rules if the Unix TZ string leaks into the Windows process.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv)
{
    SYSTEMTIME utc = { 2026, 3, 0, 20, 12, 0, 0, 0 }, local;
    __time32_t timestamp = 1774008000; /* 2026-03-20 12:00 UTC */
    struct tm *crt;
    char tz[256];
    DWORD len;
    WCHAR standard_name[32];

    SetLastError(ERROR_SUCCESS);
    len = GetEnvironmentVariableA("TZ", tz, sizeof(tz));
    if (argc == 1 ? (len || GetLastError() != ERROR_ENVVAR_NOT_FOUND)
                  : (!len || len >= sizeof(tz) || strcmp(tz, argv[1])))
    {
        fprintf(stderr, "Unexpected Windows TZ, expected %s\n", argc == 1 ? "unset" : argv[1]);
        return 1;
    }

    if (!SystemTimeToTzSpecificLocalTime(NULL, &utc, &local))
    {
        fprintf(stderr, "Win32 conversion failed: %lu\n", GetLastError());
        return 1;
    }
    _tzset();
    crt = _localtime32(&timestamp);
    if (!crt || local.wHour != 12 || local.wMinute || crt->tm_hour != 12 || crt->tm_min || crt->tm_isdst)
    {
        fprintf(stderr, "Expected noon in London, Win32 %02u:%02u, CRT %02d:%02d DST %d\n",
                local.wHour, local.wMinute, crt ? crt->tm_hour : -1, crt ? crt->tm_min : -1,
                crt ? crt->tm_isdst : -1);
        return 1;
    }
    len = sizeof(standard_name);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\TimeZoneInformation",
                     L"StandardName", RRF_RT_REG_SZ, NULL, standard_name, &len) ||
        len < 2 * sizeof(WCHAR) || !standard_name[0])
    {
        fprintf(stderr, "Expected a nonempty StandardName string after Wine startup\n");
        return 1;
    }
    puts("PASS: Windows TZ and local time");
    return 0;
}
