#pragma once

// /dev/input/boxedwine-v1. The Wine 11 winebus patch reads one little-endian
// snapshot per read. A zero instance disconnects the slot. A new instance
// replaces it even if the intervening disconnect was lost to queue overflow.
struct JoystickReport {
    U32 instance;
    U32 buttons;
    S16 axes[8];
    U8 hats[4]; // up, right, down, left in bits 0..3
    U8 slot;
    U8 gamepad;
    U8 axisCount;
    U8 buttonCount;
    U8 hatCount;
    char name[63];
};
static_assert(sizeof(JoystickReport) == 96, "winebus v1 ABI");
constexpr unsigned int joystickSlots = 4;

void publishJoystick(const JoystickReport& report);
FsOpenNode* openDevJoystick(const std::shared_ptr<FsNode>& node, U32 flags, U32 data);
