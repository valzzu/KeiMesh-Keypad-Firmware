// WS-003CB scroll wheel: one contact per direction (A = CCW, B = CW) and a push switch, all active low.
#pragma once

#include <stdint.h>

enum ButtonEvent { BUTTON_NONE, BUTTON_SHORT, BUTTON_LONG };

void inputBegin();
// Whole detents turned since the last call; positive is clockwise (down a menu), as in Meshtastic.
int inputTakeDetents();
// Call often. A short press is reported on release; a long press once, while still held.
ButtonEvent inputButton();
bool inputButtonHeld();

// Raw wheel state for the wheel test: current A/B levels (1 = active/low), edges seen on each
// pin, and the net detent count since start-up.
struct WheelDebug {
    bool a, b;
    uint32_t edgesA, edgesB;
    int32_t detents;
};
WheelDebug inputWheelDebug();
