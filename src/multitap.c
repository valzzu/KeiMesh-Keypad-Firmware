#include "multitap.h"

#include "config.h"
#include "protocol.h"

#define KEY_NONE 0xFF
#define KEY_DEL 9

// Long-press action that cycles shift instead of emitting a code.
#define ACTION_SHIFT 0x01

typedef enum { SHIFT_OFF = 0, SHIFT_ONCE, SHIFT_CAPS } ShiftState;

// Tap cycles, in PCB order (SW2..SW13). Printed legend first, extras after.
static const char *const tapCycle[MATRIX_KEYS] = {
    ".,?!1-'\":;()/", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9",
    "",            // DEL: handled separately
    " 0_",         // _0
    "#*@+=&%$<>\\" // #*@+
};

// Held keys: 2/4/5/6/8 form a D-pad, DEL cancels, # cycles shift.
static const uint8_t longAction[MATRIX_KEYS] = {
    '1', KM_KEY_UP, '3', KM_KEY_LEFT, KM_KEY_ENTER, KM_KEY_RIGHT, '7', KM_KEY_DOWN, '9', KM_KEY_ESC, '0', ACTION_SHIFT,
};

static MultitapEmitFn emitFn;

static uint16_t tapTimeoutMs = DEFAULT_TAP_TIMEOUT_MS;
static uint16_t longPressMs = DEFAULT_LONG_PRESS_MS;

static uint8_t heldKey = KEY_NONE;
static uint32_t heldSince;
static uint32_t lastRepeat;
static uint8_t longFired;
static uint8_t continueCycle;

static uint8_t composing;
static uint8_t composeKey = KEY_NONE;
static uint8_t composeIdx;
static uint8_t composeChar;
static uint32_t lastTap;

static ShiftState shift = SHIFT_OFF;

static uint8_t cycle_len(uint8_t key)
{
    uint8_t n = 0;
    while (tapCycle[key][n])
        n++;
    return n;
}

static uint8_t is_nav(uint8_t code)
{
    return code >= KM_KEY_LEFT && code <= KM_KEY_RIGHT;
}

static uint8_t char_for(uint8_t key, uint8_t idx)
{
    uint8_t c = (uint8_t)tapCycle[key][idx];
    if (shift != SHIFT_OFF && c >= 'a' && c <= 'z')
        c = (uint8_t)(c - 'a' + 'A');
    return c;
}

static void commit(void)
{
    if (!composing)
        return;
    composing = 0;
    if (shift == SHIFT_ONCE && composeChar >= 'A' && composeChar <= 'Z')
        shift = SHIFT_OFF;
}

static void do_long(uint8_t key)
{
    uint8_t action = longAction[key];
    commit();
    if (action == ACTION_SHIFT) {
        shift = (ShiftState)((shift + 1) % 3);
        return;
    }
    emitFn(action);
}

static void do_tap(uint8_t key)
{
    if (key == KEY_DEL) {
        commit();
        emitFn(KM_KEY_BACKSPACE);
        return;
    }
    uint8_t len = cycle_len(key);
    if (continueCycle && composing && key == composeKey && len > 1) {
        composeIdx = (uint8_t)((composeIdx + 1) % len);
        composeChar = char_for(key, composeIdx);
        emitFn(KM_KEY_BACKSPACE);
        emitFn(composeChar);
        return;
    }
    commit();
    composeKey = key;
    composeIdx = 0;
    composeChar = char_for(key, 0);
    composing = len > 1;
    emitFn(composeChar);
}

void multitap_init(MultitapEmitFn emit)
{
    emitFn = emit;
    multitap_reset();
}

void multitap_reset(void)
{
    heldKey = KEY_NONE;
    longFired = 0;
    continueCycle = 0;
    composing = 0;
    composeKey = KEY_NONE;
    shift = SHIFT_OFF;
}

void multitap_key_down(uint8_t key, uint32_t now)
{
    if (key >= MATRIX_KEYS || heldKey != KEY_NONE)
        return; // one key at a time; chords are ignored
    heldKey = key;
    heldSince = now;
    longFired = 0;
    continueCycle = composing && key == composeKey && (uint32_t)(now - lastTap) < tapTimeoutMs;
}

void multitap_key_up(uint8_t key, uint32_t now)
{
    if (key != heldKey)
        return;
    heldKey = KEY_NONE;
    if (!longFired)
        do_tap(key);
    continueCycle = 0;
    lastTap = now;
}

void multitap_tick(uint32_t now)
{
    if (heldKey != KEY_NONE) {
        uint32_t held = now - heldSince;
        if (!longFired && held >= longPressMs) {
            longFired = 1;
            lastRepeat = now;
            do_long(heldKey);
        } else if (longFired && is_nav(longAction[heldKey]) && (uint32_t)(now - lastRepeat) >= NAV_REPEAT_MS) {
            lastRepeat = now;
            emitFn(longAction[heldKey]);
        }
        return; // a held key keeps its composition open
    }
    if (composing && (uint32_t)(now - lastTap) >= tapTimeoutMs)
        commit();
}

uint8_t multitap_status(void)
{
    uint8_t s = 0;
    if (shift == SHIFT_ONCE)
        s |= KM_STATUS_SHIFT;
    if (shift == SHIFT_CAPS)
        s |= KM_STATUS_CAPS;
    if (composing)
        s |= KM_STATUS_COMPOSING;
    return s;
}

void multitap_set_tap_timeout(uint16_t ms)
{
    tapTimeoutMs = ms ? ms : DEFAULT_TAP_TIMEOUT_MS;
}

void multitap_set_long_press(uint16_t ms)
{
    longPressMs = ms ? ms : DEFAULT_LONG_PRESS_MS;
}

uint16_t multitap_tap_timeout(void)
{
    return tapTimeoutMs;
}

uint16_t multitap_long_press(void)
{
    return longPressMs;
}
