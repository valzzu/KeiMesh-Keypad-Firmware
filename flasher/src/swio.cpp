#include "swio.h"

#include <Arduino.h>

// A frame is a start '1', 7 address bits, a write(1)/read(0) bit and 32 data bits, MSB first.
// '1' is a short low pulse and '0' a long one. When reading, the host sends short pulses and the
// target stretches the low time to answer '0'. Windows from ch32fun's programmers: '1' low
// 40-310 ns, '0' low 420-1000 ns, and a target '0' holds the line for about 1 us.
#define CYCLES(ns) ((uint32_t)(((ns) * (F_CPU / 1000000UL) + 999UL) / 1000UL))
#define T_ONE_LOW CYCLES(200)
#define T_ZERO_LOW CYCLES(750)
#define T_HIGH CYCLES(400)
#define T_SAMPLE_DEFAULT CYCLES(600) // from the falling edge of a read slot
#define T_RELEASE_TIMEOUT CYCLES(10000)
#define FRAME_GAP_US 10

static NRF_GPIO_Type *port;
static uint32_t pinNum;
static uint32_t mask;
static uint32_t sampleCycles = T_SAMPLE_DEFAULT;

static inline uint32_t now()
{
    return DWT->CYCCNT;
}

static inline void waitUntil(uint32_t start, uint32_t cycles)
{
    while (now() - start < cycles) {
    }
}

void swioBegin(uint32_t pin)
{
    port = pin < 32 ? NRF_P0 : NRF_P1;
    pinNum = pin & 31;
    mask = 1UL << pinNum;

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    // Input buffer stays connected so the line can be read while driving; pull-up holds it while released
    port->OUTSET = mask;
    port->PIN_CNF[pinNum] = (GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos) |
                            (GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos) |
                            (GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos) |
                            (GPIO_PIN_CNF_DRIVE_H0H1 << GPIO_PIN_CNF_DRIVE_Pos);
    delayMicroseconds(100);
}

void swioSetSampleNs(uint32_t ns)
{
    sampleCycles = CYCLES(ns);
}

void swioRelease()
{
    if (!port)
        return;
    port->PIN_CNF[pinNum] = (GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos) |
                            (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos);
}

static inline void sendBit(bool one)
{
    uint32_t low = one ? T_ONE_LOW : T_ZERO_LOW;
    uint32_t t = now();
    port->OUTCLR = mask;
    waitUntil(t, low);
    port->OUTSET = mask;
    waitUntil(t, low + T_HIGH);
}

// Returns 0 or 1, or -1 if the target never let go of the line.
static inline int readBit()
{
    uint32_t t = now();
    port->OUTCLR = mask;
    waitUntil(t, T_ONE_LOW);
    port->DIRCLR = mask; // release: the pull-up raises it unless the target answers '0'
    port->OUTSET = mask;
    waitUntil(t, sampleCycles);
    int bit = (port->IN & mask) ? 1 : 0;

    uint32_t r = now();
    while (!(port->IN & mask)) {
        if (now() - r > T_RELEASE_TIMEOUT) {
            port->DIRSET = mask;
            return -1;
        }
    }
    port->DIRSET = mask;
    waitUntil(now(), T_HIGH);
    return bit;
}

static void sendHeader(uint8_t reg, bool write)
{
    sendBit(true);
    for (uint8_t m = 0x40; m; m >>= 1)
        sendBit(reg & m);
    sendBit(write);
}

void swioWrite(uint8_t reg, uint32_t value)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    sendHeader(reg, true);
    for (uint32_t m = 0x80000000UL; m; m >>= 1)
        sendBit(value & m);
    __set_PRIMASK(primask);
    delayMicroseconds(FRAME_GAP_US);
}

bool swioRead(uint8_t reg, uint32_t *value)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    sendHeader(reg, false);
    uint32_t v = 0;
    bool ok = true;
    for (int i = 0; i < 32; i++) {
        int b = readBit();
        if (b < 0) {
            ok = false;
            break;
        }
        v = (v << 1) | (uint32_t)b;
    }
    __set_PRIMASK(primask);
    delayMicroseconds(FRAME_GAP_US);
    if (ok)
        *value = v;
    return ok;
}
