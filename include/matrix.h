#pragma once

#include <stdint.h>

// Key index = row * MATRIX_COLS + col, i.e. SW2 = 0 ... SW13 = 11.
typedef void (*MatrixEventFn)(uint8_t key, uint8_t pressed);

void matrix_init(void);
// Call once per millisecond. Reports debounced edges through cb.
void matrix_scan(MatrixEventFn cb);
uint16_t matrix_state(void);
