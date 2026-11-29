#pragma once

#include <stdint.h>

#include "keyfifo.h"

extern KeyFifo g_fifo;

void i2c_slave_init(uint8_t addr7);
// Returns and clears a command written to KM_REG_CMD (0 if none).
uint8_t i2c_slave_take_cmd(void);
