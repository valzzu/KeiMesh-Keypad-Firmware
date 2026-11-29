// Board configuration for the KeiMesh V0.1 PCB (U1 = CH32V003F4U6).
#pragma once

#include "ch32v00x.h"

typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;
} PinDef;

#define MATRIX_ROWS 4
#define MATRIX_COLS 3
#define MATRIX_KEYS (MATRIX_ROWS * MATRIX_COLS)

// Rows: inputs with pull-up (schematic nets Row1..Row4).
#define ROW_PINS                                                                                                       \
    {                                                                                                                  \
        {GPIOD, GPIO_Pin_0}, {GPIOD, GPIO_Pin_2}, {GPIOD, GPIO_Pin_3}, { GPIOD, GPIO_Pin_4 }                           \
    }

// Columns: open-drain outputs, pulled low one at a time (nets Column1..Column3).
#define COL_PINS                                                                                                       \
    {                                                                                                                  \
        {GPIOC, GPIO_Pin_3}, {GPIOC, GPIO_Pin_4}, { GPIOC, GPIO_Pin_5 }                                                \
    }

// Optional open-drain "key waiting" line to the host, low while the FIFO is not
// empty. Comment out if not routed.
//#define INT_PIN {GPIOC, GPIO_Pin_0}

// I2C1 default mapping: PC1 = SDA, PC2 = SCL (external pull-ups on the host side).
// PD1 = SWIO (PROG), PD7 = NRST.

#define DEBOUNCE_MS 5
#define SCAN_SETTLE_US 10

#define DEFAULT_TAP_TIMEOUT_MS 1000
#define DEFAULT_LONG_PRESS_MS 600
#define NAV_REPEAT_MS 200
