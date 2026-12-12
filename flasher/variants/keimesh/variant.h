// KeiMesh (Pro Micro nRF52840) pins used by the keypad flasher.
#ifndef _VARIANT_KEIMESH_FLASHER_
#define _VARIANT_KEIMESH_FLASHER_

#define VARIANT_MCK (64000000ul)
#define USE_LFRC

#include "WVariant.h"

#ifdef __cplusplus
extern "C" {
#endif

// Arduino pin N is P0.N for N < 32 and P1.(N-32) above
#define PINS_COUNT (48)
#define NUM_DIGITAL_PINS (48)
#define NUM_ANALOG_INPUTS (1)
#define NUM_ANALOG_OUTPUTS (0)

#define PIN_LED1 (0 + 15) // P0.15, onboard LED
#define LED_BUILTIN PIN_LED1
#define LED_BLUE PIN_LED1
#define LED_STATE_ON 1

#define PIN_3V3_EN (0 + 13)  // P0.13, switched 3.3 V that powers the keypad
#define PIN_SWIO (32 + 6)    // P1.06, to CH32V003 PD1 (SWIO) through JP1
#define PIN_BUTTON1 (32 + 2) // P1.02, scroll wheel push, active low
#define PIN_ENCODER_A (32 + 1) // P1.01, scroll wheel CCW, active low
#define PIN_ENCODER_B (32 + 7) // P1.07, scroll wheel CW, active low

// Required by the core even though the flasher never opens them
#define PIN_SERIAL1_TX (0 + 20)
#define PIN_SERIAL1_RX (0 + 22)

#define WIRE_INTERFACES_COUNT 1
#define PIN_WIRE_SDA (32 + 4)
#define PIN_WIRE_SCL (0 + 11)

#define SPI_INTERFACES_COUNT 1
#define PIN_SPI_MISO (0 + 2)
#define PIN_SPI_MOSI (32 + 15)
#define PIN_SPI_SCK (32 + 11)

#ifdef __cplusplus
}
#endif

#endif
