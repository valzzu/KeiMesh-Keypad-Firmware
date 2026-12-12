#include "i2c.h"

#include <Arduino.h>

#define TWIM NRF_TWIM1
#define I2C_TIMEOUT_US 20000 // a full OLED page at 100 kHz takes ~12 ms

static bool active;

static void configPin(uint32_t pin, bool bus)
{
    NRF_GPIO_Type *port = pin < 32 ? NRF_P0 : NRF_P1;
    uint32_t n = pin & 31;
    if (bus)
        port->PIN_CNF[n] = (GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos) |
                           (GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos) |
                           (GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos) |
                           (GPIO_PIN_CNF_DRIVE_S0D1 << GPIO_PIN_CNF_DRIVE_Pos);
    else
        port->PIN_CNF[n] = (GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos) |
                           (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos);
}

void i2cBegin()
{
    configPin(PIN_WIRE_SCL, true);
    configPin(PIN_WIRE_SDA, true);
    TWIM->PSEL.SCL = PIN_WIRE_SCL;
    TWIM->PSEL.SDA = PIN_WIRE_SDA;
    TWIM->FREQUENCY = TWIM_FREQUENCY_FREQUENCY_K400;
    TWIM->SHORTS = 0;
    TWIM->ENABLE = TWIM_ENABLE_ENABLE_Enabled << TWIM_ENABLE_ENABLE_Pos;
    active = true;
}

void i2cEnd()
{
    TWIM->ENABLE = TWIM_ENABLE_ENABLE_Disabled << TWIM_ENABLE_ENABLE_Pos;
    TWIM->PSEL.SCL = 0xFFFFFFFFUL;
    TWIM->PSEL.SDA = 0xFFFFFFFFUL;
    configPin(PIN_WIRE_SCL, false);
    configPin(PIN_WIRE_SDA, false);
    active = false;
}

void i2cSetClock(uint32_t hz)
{
    TWIM->FREQUENCY = hz >= 400000 ? TWIM_FREQUENCY_FREQUENCY_K400 : TWIM_FREQUENCY_FREQUENCY_K100;
}

static void clearEvents()
{
    TWIM->EVENTS_STOPPED = 0;
    TWIM->EVENTS_ERROR = 0;
    TWIM->EVENTS_LASTTX = 0;
    TWIM->EVENTS_LASTRX = 0;
    TWIM->EVENTS_SUSPENDED = 0;
    TWIM->EVENTS_TXSTARTED = 0;
    TWIM->EVENTS_RXSTARTED = 0;
    TWIM->ERRORSRC = TWIM->ERRORSRC; // write-1-to-clear
}

static bool finish()
{
    uint32_t t = micros();
    bool timedOut = false;
    while (!TWIM->EVENTS_STOPPED && !TWIM->EVENTS_ERROR) {
        if (micros() - t > I2C_TIMEOUT_US) {
            timedOut = true;
            break;
        }
    }
    bool ok = !timedOut && !TWIM->EVENTS_ERROR;
    if (!ok) {
        // NACK or stuck bus: RESUME before STOP, as nrfx does after an error
        TWIM->TASKS_RESUME = 1;
        TWIM->TASKS_STOP = 1;
        t = micros();
        while (!TWIM->EVENTS_STOPPED && micros() - t < I2C_TIMEOUT_US) {
        }
        if (!TWIM->EVENTS_STOPPED) {
            TWIM->ENABLE = TWIM_ENABLE_ENABLE_Disabled << TWIM_ENABLE_ENABLE_Pos;
            TWIM->ENABLE = TWIM_ENABLE_ENABLE_Enabled << TWIM_ENABLE_ENABLE_Pos;
        }
    }
    TWIM->SHORTS = 0;
    clearEvents();
    return ok;
}

bool i2cWrite(uint8_t addr, const uint8_t *buf, size_t len)
{
    if (!active || len == 0)
        return false;
    TWIM->ADDRESS = addr;
    clearEvents();
    TWIM->TXD.PTR = (uint32_t)buf;
    TWIM->TXD.MAXCNT = len;
    TWIM->SHORTS = TWIM_SHORTS_LASTTX_STOP_Msk;
    TWIM->TASKS_STARTTX = 1;
    return finish();
}

bool i2cRead(uint8_t addr, uint8_t *buf, size_t len)
{
    if (!active || len == 0)
        return false;
    TWIM->ADDRESS = addr;
    clearEvents();
    TWIM->RXD.PTR = (uint32_t)buf;
    TWIM->RXD.MAXCNT = len;
    TWIM->SHORTS = TWIM_SHORTS_LASTRX_STOP_Msk;
    TWIM->TASKS_STARTRX = 1;
    return finish();
}

bool i2cReadReg(uint8_t addr, uint8_t reg, uint8_t *buf, size_t len)
{
    uint8_t r = reg;
    if (!i2cWrite(addr, &r, 1))
        return false;
    return i2cRead(addr, buf, len);
}

bool i2cProbe(uint8_t addr)
{
    uint8_t b;
    return i2cRead(addr, &b, 1);
}
