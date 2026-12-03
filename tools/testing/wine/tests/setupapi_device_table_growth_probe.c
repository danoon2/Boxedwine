#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>

#define THREADS 16
#define DEVICES_PER_THREAD 40
static const GUID class_id = {0x97317d1a,0x9d0b,0x4c93,{0x85,0xa6,0x88,0x61,0xd9,0x23,0x14,0x74}};
static HANDLE start_event;
static LONG ready, errors, created;

static DWORD WINAPI create_devices(void *parameter)
{
    unsigned int thread = (ULONG_PTR)parameter, index;
    HDEVINFO set = SetupDiCreateDeviceInfoList(&class_id, NULL);
    SP_DEVINFO_DATA info;
    WCHAR expected[MAX_DEVICE_ID_LEN], actual[MAX_DEVICE_ID_LEN];
    char ansi[MAX_DEVICE_ID_LEN], expected_ansi[MAX_DEVICE_ID_LEN];
    DEVINST located;
    ULONG size;

    InterlockedIncrement(&ready);
    WaitForSingleObject(start_event, INFINITE);
    if (set == INVALID_HANDLE_VALUE) { InterlockedIncrement(&errors); return 1; }
    for (index = 0; index < DEVICES_PER_THREAD; index++)
    {
        swprintf(expected, MAX_DEVICE_ID_LEN, L"ROOT\\BW_DEVICE_RACE74\\%u_%u", thread, index);
        info.cbSize = sizeof(info);
        if (!SetupDiCreateDeviceInfoW(set, expected, &class_id, NULL, NULL, 0, &info))
        { InterlockedIncrement(&errors); continue; }
        InterlockedIncrement(&created);
        if (CM_Get_Device_IDW(info.DevInst, actual, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS || wcscmp(expected, actual))
            InterlockedIncrement(&errors);
        WideCharToMultiByte(CP_ACP, 0, expected, -1, expected_ansi, sizeof(expected_ansi), NULL, NULL);
        if (CM_Get_Device_IDA(info.DevInst, ansi, sizeof(ansi), 0) != CR_SUCCESS || strcmp(expected_ansi, ansi))
            InterlockedIncrement(&errors);
        if (CM_Get_Device_ID_Size(&size, info.DevInst, 0) != CR_SUCCESS || size != wcslen(expected))
            InterlockedIncrement(&errors);
        if (CM_Locate_DevNodeW(&located, expected, 0) != CR_SUCCESS || located != info.DevInst)
            InterlockedIncrement(&errors);
    }
    SetupDiDestroyDeviceInfoList(set);
    return 0;
}

int main(void)
{
    HANDLE threads[THREADS];
    unsigned int i;
    DWORD status;
    /* Run only in a private Wine root: this creates temporary phantom devices. */
    if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) return 77;
    start_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!start_event) return 3;
    for (i = 0; i < THREADS; i++)
    {
        threads[i] = CreateThread(NULL, 0, create_devices, (void *)(ULONG_PTR)i, 0, NULL);
        if (!threads[i]) return 4;
    }
    while (InterlockedCompareExchange(&ready, 0, 0) != THREADS) Sleep(1);
    SetEvent(start_event);
    status = WaitForMultipleObjects(THREADS, threads, TRUE, 120000);
    if (status != WAIT_OBJECT_0) return 5;
    for (i = 0; i < THREADS; i++) CloseHandle(threads[i]);
    CloseHandle(start_event);
    printf("GROWTH COMPLETE created=%ld errors=%ld\n", created, errors);
    return errors || created != THREADS * DEVICES_PER_THREAD;
}
