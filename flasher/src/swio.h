// Bit-banged WCH single-wire debug (SWIO) on one nRF52840 pin.
#pragma once

#include <stdint.h>

// Drives the line high (idle) and enables the cycle counter used for timing.
void swioBegin(uint32_t pin);

// When a read slot is sampled, measured from its falling edge. Later suits weaker pull-ups.
void swioSetSampleNs(uint32_t ns);

// Floats the pin so a powered-down target is not back-fed through SWIO.
void swioRelease();

// Debug-module register access. swioRead returns false if the target did not answer.
void swioWrite(uint8_t reg, uint32_t value);
bool swioRead(uint8_t reg, uint32_t *value);
