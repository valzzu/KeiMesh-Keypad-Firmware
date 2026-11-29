// Phone-style multi-tap text entry. Hardware independent.
#pragma once

#include <stdint.h>

typedef void (*MultitapEmitFn)(uint8_t code);

void multitap_init(MultitapEmitFn emit);
void multitap_reset(void);
void multitap_key_down(uint8_t key, uint32_t now);
void multitap_key_up(uint8_t key, uint32_t now);
// Call regularly (every scan) to fire long presses and commit timeouts.
void multitap_tick(uint32_t now);

uint8_t multitap_status(void); // KM_STATUS_* bits except overflow

void multitap_set_tap_timeout(uint16_t ms);
void multitap_set_long_press(uint16_t ms);
uint16_t multitap_tap_timeout(void);
uint16_t multitap_long_press(void);
