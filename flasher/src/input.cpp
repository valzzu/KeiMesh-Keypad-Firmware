#include "input.h"

#include <Arduino.h>

// The WS-003CB is not a quadrature encoder: CW (B) and CCW (A) are separate contacts that each
// close once per click. Same decoding as Meshtastic's KeiMesh variant (QuadratureEncoder in
// pulse mode): a closing counts only if that contact had been open PULSE_DEBOUNCE_US, so bounce
// on either edge of a click is not counted twice.
#define PULSE_DEBOUNCE_US 5000
#define DEBOUNCE_MS 30
#define LONG_PRESS_MS 800

static volatile uint8_t abState;
static uint32_t openSinceUs[2]; // bit 0 = B, bit 1 = A
static volatile int16_t detents;
static volatile uint32_t edgesA, edgesB;
static volatile int32_t totalDetents;

static uint8_t readAB()
{
    uint8_t a = digitalRead(PIN_ENCODER_A) ? 0 : 1;
    uint8_t b = digitalRead(PIN_ENCODER_B) ? 0 : 1;
    return (uint8_t)((a << 1) | b);
}

static void onEdge()
{
    uint8_t ab = readAB();
    uint8_t changed = ab ^ abState;
    uint32_t nowUs = micros();
    abState = ab;
    if (changed & 2)
        edgesA++;
    if (changed & 1)
        edgesB++;
    for (uint8_t bit = 0; bit < 2; bit++) {
        uint8_t mask = (uint8_t)(1u << bit);
        if (!(changed & mask))
            continue;
        if (!(ab & mask)) {
            openSinceUs[bit] = nowUs; // contact opened
            continue;
        }
        if (nowUs - openSinceUs[bit] < PULSE_DEBOUNCE_US)
            continue; // bounce
        int step = bit == 0 ? +1 : -1; // B clockwise, A counter-clockwise
        detents += step;
        totalDetents += step;
    }
}

void inputBegin()
{
    pinMode(PIN_ENCODER_A, INPUT_PULLUP);
    pinMode(PIN_ENCODER_B, INPUT_PULLUP);
    pinMode(PIN_BUTTON1, INPUT_PULLUP);
    abState = readAB();
    attachInterrupt(PIN_ENCODER_A, onEdge, CHANGE);
    attachInterrupt(PIN_ENCODER_B, onEdge, CHANGE);
}

int inputTakeDetents()
{
    noInterrupts();
    int d = detents;
    detents = 0;
    interrupts();
    return d;
}

bool inputButtonHeld()
{
    return digitalRead(PIN_BUTTON1) == LOW;
}

ButtonEvent inputButton()
{
    static bool pressed;
    static bool longFired;
    static uint32_t changedAt, downAt;

    uint32_t now = millis();
    bool level = inputButtonHeld();
    if (level != pressed && now - changedAt >= DEBOUNCE_MS) {
        changedAt = now;
        pressed = level;
        if (pressed) {
            downAt = now;
            longFired = false;
        } else if (!longFired) {
            return BUTTON_SHORT;
        }
    }
    if (pressed && !longFired && now - downAt >= LONG_PRESS_MS) {
        longFired = true;
        return BUTTON_LONG;
    }
    return BUTTON_NONE;
}

WheelDebug inputWheelDebug()
{
    WheelDebug d;
    noInterrupts();
    d.edgesA = edgesA;
    d.edgesB = edgesB;
    d.detents = totalDetents;
    interrupts();
    uint8_t ab = readAB();
    d.a = ab & 2;
    d.b = ab & 1;
    return d;
}
