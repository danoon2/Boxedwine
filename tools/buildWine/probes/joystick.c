/* Compile with DIRECTINPUT_VERSION=0x0700 or 0x0800. See joystick.md. */
#define COBJMACROS
#include <windows.h>
#include <dinput.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include <xinput.h>

static int test_gamepad(void)
{
    DWORD start = GetTickCount();
    int seen = 0;
    while (GetTickCount() - start < 15000)
    {
        XINPUT_STATE state = {0};
        XINPUT_GAMEPAD *pad = &state.Gamepad;
        DWORD result = XInputGetState(0, &state);
        if (!result)
        {
            printf("XInput X=%d buttons=%x LT=%u\n", pad->sThumbLX, pad->wButtons, pad->bLeftTrigger);
            if (pad->sThumbLX < -23000 && !pad->wButtons && !pad->bLeftTrigger) seen |= 1;
            if (pad->sThumbLX > 23000 && pad->wButtons == (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_RIGHT)
                && pad->bLeftTrigger == 255) seen |= 2;
            if (seen == 3) { puts("PASS gamepad"); return 0; }
        }
        Sleep(75);
    }
    printf("FAIL XInput states=%d\n", seen);
    return 1;
}

#if DIRECTINPUT_VERSION >= 0x0800
static IDirectInput8A *di;
static IDirectInputDevice8A *device;
#define DEVICE_CLASS DI8DEVCLASS_GAMECTRL
#else
static IDirectInput7A *di;
static IDirectInputDevice7A *device;
#define DEVICE_CLASS DIDEVTYPE_JOYSTICK
#endif

static BOOL CALLBACK open_stick(const DIDEVICEINSTANCEA *info, void *context)
{
    HRESULT hr;
    printf("controller %s\n", info->tszProductName);
    if (!context && !strstr(info->tszProductName, "Boxedwine Test Stick")) return DIENUM_CONTINUE;
#if DIRECTINPUT_VERSION >= 0x0800
    hr = IDirectInput8_CreateDevice(di, &info->guidInstance, &device, NULL);
#else
    hr = IDirectInput7_CreateDeviceEx(di, &info->guidInstance, &IID_IDirectInputDevice7A, (void **)&device, NULL);
#endif
    printf("create %#lx\n", hr);
    return SUCCEEDED(hr) ? DIENUM_STOP : DIENUM_CONTINUE;
}

static int sample(LONG x, BOOL pressed, DWORD pov, BOOL raw)
{
    if (x < 12000 && !pressed && (raw || LOWORD(pov) == 0xffff)) return 1;
    if (x > 53000 && pressed && (raw || pov == 9000)) return 2;
    return 0;
}

int main(int argc, char **argv)
{
    DWORD start = GetTickCount();
    HRESULT hr;
    DIDEVCAPS caps = {sizeof(caps)};
    int direct = 0, winmm = 0;
    BOOL raw = argc > 2 && !strcmp(argv[2], "raw");
    BOOL inspect = argc > 2 && !strcmp(argv[2], "inspect");
    if (argc > 1 && !freopen(argv[1], "w", stdout)) return 2;
    setbuf(stdout, NULL);
    if (argc > 2 && !strcmp(argv[2], "pad")) return test_gamepad();
    printf("joystick probe DirectInput %#x\n", DIRECTINPUT_VERSION);
#if DIRECTINPUT_VERSION >= 0x0800
    hr = DirectInput8Create(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8A, (void **)&di, NULL);
#else
    hr = DirectInputCreateEx(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput7A, (void **)&di, NULL);
#endif
    if (FAILED(hr)) { printf("DirectInput create failed %#lx\n", hr); return 1; }
    while (!device && GetTickCount() - start < 10000)
    {
        di->lpVtbl->EnumDevices(di, DEVICE_CLASS, open_stick, inspect ? &inspect : NULL, DIEDFL_ATTACHEDONLY);
        if (!device) Sleep(200);
    }
    if (!device) { puts("FAIL missing joystick"); return 1; }
    if (FAILED(hr = device->lpVtbl->GetCapabilities(device, &caps)) ||
        FAILED(hr = device->lpVtbl->SetDataFormat(device, &c_dfDIJoystick)) ||
        FAILED(hr = device->lpVtbl->SetCooperativeLevel(device, NULL, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE)) ||
        FAILED(hr = device->lpVtbl->Acquire(device)))
    {
        printf("FAIL setup %#lx\n", hr);
        return 1;
    }
    printf("axes %lu buttons %lu hats %lu\n", caps.dwAxes, caps.dwButtons, caps.dwPOVs);
    start = GetTickCount();
    while (GetTickCount() - start < 6000 && (direct != 3 || winmm != 3))
    {
        DIJOYSTATE state = {0};
        JOYINFOEX joy = {sizeof(joy), JOY_RETURNALL};
        MMRESULT result;
        device->lpVtbl->Poll(device);
        hr = device->lpVtbl->GetDeviceState(device, sizeof(state), &state);
        result = joyGetPosEx(JOYSTICKID1, &joy);
        if (SUCCEEDED(hr)) direct |= sample(state.lX, state.rgbButtons[0] & 128, state.rgdwPOV[0], raw);
        if (!result) winmm |= sample(joy.dwXpos, joy.dwButtons & 1, joy.dwPOV, raw);
        printf("DI %#lx %ld %u %lu MM %u %lu %lu %lu\n", hr, state.lX, state.rgbButtons[0],
               state.rgdwPOV[0], result, joy.dwXpos, joy.dwButtons, joy.dwPOV);
        if (inspect && SUCCEEDED(hr) && !result)
        {
            XINPUT_STATE x = {0};
            DWORD status = XInputGetState(0, &x);
            printf("XInput status=%lu X=%d Y=%d buttons=%x\n", status, x.Gamepad.sThumbLX,
                   x.Gamepad.sThumbLY, x.Gamepad.wButtons);
            direct = winmm = 3;
        }
        Sleep(75);
    }
    device->lpVtbl->Unacquire(device);
    device->lpVtbl->Release(device);
    di->lpVtbl->Release(di);
    if (inspect && direct == 3 && winmm == 3) { puts("PASS read controller"); return 0; }
    if (caps.dwAxes != 4 || caps.dwButtons != 8 || caps.dwPOVs != (raw ? 0 : 1) || direct != 3 || winmm != 3)
    {
        printf("FAIL DI=%d WinMM=%d\n", direct, winmm);
        return 1;
    }
    puts("PASS joystick");
    return 0;
}
