// Bounded I2C master on TWIM1 for the OLED and the keypad. Every transfer has a timeout, so a
// missing or stuck device can never hang the flasher. Buffers must live in RAM (EasyDMA).
#pragma once

#include <stddef.h>
#include <stdint.h>

void i2cBegin();
// Disables the bus and floats SDA/SCL so nothing is back-fed while the 3.3 V rail is off.
void i2cEnd();
void i2cSetClock(uint32_t hz); // 100000 or 400000

bool i2cWrite(uint8_t addr, const uint8_t *buf, size_t len);
bool i2cRead(uint8_t addr, uint8_t *buf, size_t len);
// Writes the register pointer, STOP, then reads, the way Meshtastic's I2C scan probes.
bool i2cReadReg(uint8_t addr, uint8_t reg, uint8_t *buf, size_t len);
// True if something ACKs a one-byte read at addr.
bool i2cProbe(uint8_t addr);
