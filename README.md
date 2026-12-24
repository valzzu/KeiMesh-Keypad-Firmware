# KeiMesh Keypad Firmware

Firmware for the KeiMesh 4x3 phone-style keypad, built on a CH32V003F4U6. The chip scans the key matrix, turns presses into text using multi-tap (press a key repeatedly to cycle through its letters, like an old phone), and hands the result to a host over I2C. Meshtastic supports it out of the box (`src/input/KeiMeshKeypad.*`).

## Build and flash

```sh
pio run                  # build
pio run -t upload        # flash over SWIO with a WCH-LinkE
```

### Flashing from the KeiMesh board (no WCH-LinkE)

`flasher/` is a temporary nRF52840 firmware for the KeiMesh board. With JP1 fitted, P1.06 connects to the keypad's SWIO pin. The flasher programs the keypad over that pin and then hands the board back to the bootloader. Meshtastic's settings, node database and keys survive.

```sh
cd flasher
pio run    # builds the keypad firmware too and embeds it
```

1. Double-tap reset on the Pro Micro. A USB drive appears.
2. Copy `flasher/.pio/build/keimesh_flasher/keimesh-keypad-flasher.uf2` onto it.
3. The flasher opens its menu with **Flash keypad** selected. Nothing is written yet. Push the scroll wheel to power-cycle the keypad, write it and verify it. The OLED shows each step and a progress bar.
4. On success, push the wheel to open the keypad test. Push again for the menu.
5. Pick **Reboot to USB drive** and copy the Meshtastic UF2 back on.

Turn the wheel (or hold the push for 1 s) to move through the menu, and push it to select:

| Item                | What it does |
| ------------------- | ------------ |
| Flash keypad        | Flashes and verifies the keypad |
| Keypad test         | Reads the keypad over I2C like Meshtastic does. Shows its ID and version, lights each key in a 4x3 grid while it is held, shows the last key code, shift/caps state, and the text typed so far |
| Wheel test          | Shows the wheel's A/B/push levels and edge counts, the clicks decoded, and any other free Pro Micro pad that changes level while you turn it |
| I2C scan            | Lists every address that answers, refreshed every second |
| Keypad debug        | Boots the keypad, halts it over SWIO and logs its PC, trap cause, reset flags and clock/GPIO/I2C registers, then checks SDA and SCL continuity in both directions (nRF drives and CH32 reads, then the reverse), resumes it and probes it again. The full report goes to the serial port |
| Restart keypad      | Power-cycles the 3.3 V rail, then opens the keypad test |
| Reboot to USB drive | Restarts into the UF2 bootloader |

The reason for a failure is shown on screen and printed on the USB serial port at 115200 baud, along with every key the test receives.

Without a display the LED blinks slowly until you press the scroll wheel, which starts the flash. On success the LED stays on and after 3 s the board restarts into the USB drive by itself. If it fails, the LED blinks fast. Press the scroll wheel to retry. Holding it for 2 s gets the USB drive back at any point.

The flasher also takes one-letter commands on the serial port: `f` flash, `d` keypad debug, `t` keypad test (logs every change in which keys are held), `z` I2C stress test (1500 reads of registers with known contents, counting wrong answers), `s` I2C scan, `u` reboot to the USB drive.

The serial log is kept in RAM and replayed whenever a terminal opens the port, so you can connect after the fact and still see the whole run.

**Why the settings are safe:** the bootloader only rewrites the flash pages a UF2 file contains. The flasher is about 60 KB, starts at `0x26000`, and its build fails if the image would reach `0xEA000`. Meshtastic keeps its data from `0xEA000` up.

**Pull-up:** the flasher uses the nRF's internal pull-up on SWIO and works out the read timing at start-up. If it can't connect, fit a 4.7–10 kΩ pull-up from SWIO to 3.3 V.

**Embedding a different image:** set `custom_keypad_bin` in `flasher/platformio.ini`.

### Releases

`scripts/make_dist.sh` builds both firmwares and packs them into `dist/<name>.zip`. GitHub Actions runs it on every push to `main` or `develop` and every pull request, and keeps the files as a build artifact.

To release, publish a GitHub release (**Releases → Draft a new release**, pick or create a tag such as `v1.0.0`). The workflow builds that tag and attaches the zip, the flasher UF2, the keypad `.bin`/`.hex` and `SHA256SUMS` to the release a minute or so later.

It can also be run by hand for an existing tag: **Actions → Build → Run workflow**, enter the tag, or `gh workflow run build.yml -f tag=v1.0.0`. It builds the tag and attaches the files to its release, replacing any with the same name, and creates the release if there isn't one yet.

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
| .,?!1  | `.,?!1-'":;()/`      | -              |
| abc2   | `abc2`               | Up             |
| def3   | `def3`               | -              |
| ghi4   | `ghi4`               | Left           |
| jkl5   | `jkl5`               | Enter          |
| mno6   | `mno6`               | Right          |
| pqrs7  | `pqrs7`              | -              |
| tuv8   | `tuv8`               | Down           |
| wxyz9  | `wxyz9`              | -              |
| DEL    | Backspace            | Esc            |
| _0     | space, `0`, `_`      | -              |
| #*@+   | `#*@+=&%$<>\`        | Shift: off → next letter → caps lock |

- Each tap of the same key within 1 s replaces the last character: the keypad sends a backspace followed by the next character.
- The character is locked in when 1 s passes or you press a different key.
- A hold sends its action once and does not repeat. Release and hold again for the next step.
- Keys with no hold action (1, 3, 7, 9, 0) act as a normal tap when held. Digits are in their tap cycles.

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
