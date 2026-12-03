#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <stdio.h>

#define THREADS 32
static HANDLE start_event;
static LONG ready, errors, devices;

static DWORD WINAPI enumerate_devices(void *unused)
{
    HDEVINFO set;
    SP_DEVINFO_DATA info;
    WCHAR id[MAX_DEVICE_ID_LEN];
    unsigned int index;
    (void)unused;
    InterlockedIncrement(&ready);
    WaitForSingleObject(start_event, INFINITE);
    set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) { InterlockedIncrement(&errors); return 1; }
    for (index = 0;; index++)
    {
        info.cbSize = sizeof(info);
        if (!SetupDiEnumDeviceInfo(set, index, &info)) break;
        if (CM_Get_Device_IDW(info.DevInst, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
            InterlockedIncrement(&errors);
        InterlockedIncrement(&devices);
    }
    if (GetLastError() != ERROR_NO_MORE_ITEMS) InterlockedIncrement(&errors);
    SetupDiDestroyDeviceInfoList(set);
    return 0;
}

int main(void)
{
    HANDLE threads[THREADS];
    unsigned int i;
    DWORD status;
    HMODULE module = GetModuleHandleW(L"setupapi.dll");
    printf("SETUPAPI module=%p enum=%p threads=%u\n", module,
        GetProcAddress(module, "SetupDiGetClassDevsW"), THREADS);
    fflush(stdout);
    start_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!start_event) return 3;
    for (i = 0; i < THREADS; i++)
    {
        threads[i] = CreateThread(NULL, 0, enumerate_devices, NULL, 0, NULL);
        if (!threads[i]) return 4;
    }
    while (InterlockedCompareExchange(&ready, 0, 0) != THREADS) Sleep(1);
    SetEvent(start_event);
    status = WaitForMultipleObjects(THREADS, threads, TRUE, 90000);
    if (status != WAIT_OBJECT_0) { printf("SETUPAPI TIMEOUT status=%lu\n", status); return 5; }
    for (i = 0; i < THREADS; i++) CloseHandle(threads[i]);
    CloseHandle(start_event);
    printf("SETUPAPI COMPLETE devices=%ld errors=%ld\n", devices, errors);
    return errors ? 1 : 0;
}
