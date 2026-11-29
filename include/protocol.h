// KeiMesh keypad I2C protocol. Shared contract with the host driver
// (Meshtastic: src/input/KeiMeshKeypad.h) - keep both in sync.
#pragma once

#define KM_I2C_ADDR 0x5E // 7-bit

#define KM_ID_VALUE 0x4B // 'K'
#define KM_FW_VERSION 0x01

// Registers. Write one byte to set the register pointer, then read.
// Reads auto-increment across registers, except KM_REG_FIFO, which pops one
// key code per byte read. The pointer is not moved by reads, so a host can
// re-read the same register without re-sending it.
#define KM_REG_ID 0x00          // R   KM_ID_VALUE
#define KM_REG_VERSION 0x01     // R   firmware version
#define KM_REG_FIFO_COUNT 0x02  // R   number of key codes waiting (0..KM_FIFO_SIZE)
#define KM_REG_FIFO 0x03        // R   next key code, 0x00 when empty
#define KM_REG_KEYS_L 0x04      // R   debounced key bitmap, keys 0..7
#define KM_REG_KEYS_H 0x05      // R   debounced key bitmap, keys 8..11
#define KM_REG_STATUS 0x06      // R   KM_STATUS_* bits; overflow clears once read
#define KM_REG_TAP_TIMEOUT 0x07 // R/W multi-tap commit timeout, 10 ms units (default 100)
#define KM_REG_LONG_PRESS 0x08  // R/W long-press threshold, 10 ms units (default 60)
#define KM_REG_CMD 0x09         // W   KM_CMD_*
#define KM_REG_COUNT 0x0A

#define KM_STATUS_SHIFT 0x01     // next letter is upper case
#define KM_STATUS_CAPS 0x02      // caps lock
#define KM_STATUS_COMPOSING 0x04 // a multi-tap character is still cycling
#define KM_STATUS_OVERFLOW 0x80  // FIFO dropped key codes

#define KM_CMD_RESET 0x01 // clear FIFO, shift state and pending multi-tap

#define KM_FIFO_SIZE 32

// Key codes delivered through KM_REG_FIFO. Printable ASCII 0x20..0x7E plus
// the CardKB control codes below.
#define KM_KEY_NONE 0x00
#define KM_KEY_BACKSPACE 0x08
#define KM_KEY_ENTER 0x0D
#define KM_KEY_ESC 0x1B
#define KM_KEY_LEFT 0xB4
#define KM_KEY_UP 0xB5
#define KM_KEY_DOWN 0xB6
#define KM_KEY_RIGHT 0xB7
