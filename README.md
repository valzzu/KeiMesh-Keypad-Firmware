# KeiMesh Keypad Firmware

Firmware for the KeiMesh 4x3 phone-style keypad, built on a CH32V003F4U6. The chip scans the key matrix, turns presses into text using multi-tap (press a key repeatedly to cycle through its letters, like an old phone), and hands the result to a host over I2C. Meshtastic supports it out of the box (`src/input/KeiMeshKeypad.*`).

## Build and flash

```sh
pio run                  # build
pio run -t upload        # flash over SWIO with a WCH-LinkE
```

## Pins

Pins are set in `include/config.h` and match the KeiMesh V0.1 schematic:

| Signal          | Pin                    |
| --------------- | ---------------------- |
| Row1..Row4      | PD0, PD2, PD3, PD4     |
| Column1..3      | PC3, PC4, PC5          |
| I2C SDA / SCL   | PC1 / PC2              |
| INT             | PC0, active low        |
| SWIO (PROG)     | PD1                    |

Rows are inputs with pull-ups, and columns are open-drain outputs. No diodes are needed, because only one key is accepted at a time. The host provides the I2C pull-ups.

## Keys

| Key    | Tap cycles through   | Hold           |
| ------ | -------------------- | -------------- |
| .,?!1  | `.,?!1-'":;()/`      | `1`            |
| abc2   | `abc2`               | Up             |
| def3   | `def3`               | `3`            |
| ghi4   | `ghi4`               | Left           |
| jkl5   | `jkl5`               | Enter          |
| mno6   | `mno6`               | Right          |
| pqrs7  | `pqrs7`              | `7`            |
| tuv8   | `tuv8`               | Down           |
| wxyz9  | `wxyz9`              | `9`            |
| DEL    | Backspace            | Esc            |
| _0     | space, `0`, `_`      | `0`            |
| #*@+   | `#*@+=&%$<>\`        | Shift: off → next letter → caps lock |

- Each tap of the same key within 1 s replaces the last character: the keypad sends a backspace followed by the next character.
- The character is locked in when 1 s passes or you press a different key.
- Holding a direction key repeats it every 200 ms.

## I2C protocol

The keypad answers at 7-bit address `0x5E`, at standard (100 kHz) or fast (400 kHz) speed. To read a register, write its address as one byte, then read. A repeated start or a STOP between the write and the read both work.

| Reg  | Name        | Access | Meaning |
| ---- | ----------- | ------ | ------- |
| 0x00 | ID          | R      | `0x4B` (`'K'`) |
| 0x01 | VERSION     | R      | Firmware version |
| 0x02 | FIFO_COUNT  | R      | Number of key codes waiting (0..32) |
| 0x03 | FIFO        | R      | Next key code. Each byte read removes one code from the FIFO. Reads `0x00` when empty |
| 0x04 | KEYS_L      | R      | Raw key bitmap for keys 0..7 (bit n = SW(n+2)) |
| 0x05 | KEYS_H      | R      | Raw key bitmap for keys 8..11 |
| 0x06 | STATUS      | R      | bit0 shift, bit1 caps lock, bit2 multi-tap pending, bit7 FIFO overflow (cleared once read) |
| 0x07 | TAP_TIMEOUT | R/W    | Multi-tap timeout in 10 ms units (default 100) |
| 0x08 | LONG_PRESS  | R/W    | Hold threshold in 10 ms units (default 60) |
| 0x09 | CMD         | W      | `0x01`: clear FIFO and reset shift/multi-tap state |

- Reads move forward through the registers automatically, except FIFO.
- Reading never changes the register pointer.
- A code is only removed from the FIFO once the host has actually received it, so a short read never loses keys.

Key codes: printable ASCII `0x20..0x7E`, `0x08` backspace, `0x0D` enter, `0x1B` esc, and the arrows `0xB4` left, `0xB5` up, `0xB6` down, `0xB7` right. These are the same codes the M5Stack CardKB sends.

To read keys, the host reads `FIFO_COUNT`, then reads that many bytes from `FIFO`. INT stays low while the FIFO holds any codes.
