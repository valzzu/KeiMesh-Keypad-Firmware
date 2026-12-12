#!/usr/bin/env bash
# Builds the keypad firmware and the nRF52 flasher, then packs them into dist/<name>.zip.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

PIO="${PIO:-$(command -v pio || echo "$HOME/.platformio/penv/bin/pio")}"
OBJCOPY="${OBJCOPY:-$HOME/.platformio/packages/toolchain-riscv/bin/riscv32-wch-elf-objcopy}"

FW_VERSION=$(sed -n 's/^#define KM_FW_VERSION 0x\([0-9A-Fa-f]*\).*/\1/p' include/protocol.h)
FW_VERSION=$((16#$FW_VERSION))
GIT_REV=$(git rev-parse --short HEAD)
git diff --quiet HEAD -- include src flasher/src flasher/scripts flasher/variants platformio.ini flasher/platformio.ini \
  || GIT_REV="$GIT_REV-dirty"
NAME="keimesh-keypad-v${FW_VERSION}-${GIT_REV}"

"$PIO" run -d . -e keimesh_keypad
"$PIO" run -d flasher -e keimesh_flasher   # rebuilds the keypad image and embeds it

STAGE="$ROOT/dist/$NAME"
rm -rf "$STAGE" "$ROOT/dist/$NAME.zip"
mkdir -p "$STAGE"

KP=.pio/build/keimesh_keypad
cp "$KP/firmware.bin" "$STAGE/keimesh-keypad.bin"
cp "$KP/firmware.elf" "$STAGE/keimesh-keypad.elf"
"$OBJCOPY" -O ihex "$KP/firmware.elf" "$STAGE/keimesh-keypad.hex"
cp flasher/.pio/build/keimesh_flasher/keimesh-keypad-flasher.uf2 "$STAGE/"
cp README.md "$STAGE/README.md"

cat > "$STAGE/INSTALL.txt" <<EOF
KeiMesh keypad firmware v${FW_VERSION} (${GIT_REV})

Files
  keimesh-keypad-flasher.uf2  Flash the keypad from the KeiMesh board itself (no programmer).
  keimesh-keypad.bin          Raw keypad image for a WCH-LinkE (start of flash, 0x08000000).
  keimesh-keypad.hex          Same image as Intel HEX.
  keimesh-keypad.elf          Same image with debug symbols.
  SHA256SUMS                  Checksums for the files above.

Option A: from the KeiMesh board (no WCH-LinkE)
  1. Fit jumper JP1 (connects nRF P1.06 to the keypad's SWIO pin).
  2. Double-tap reset on the Pro Micro. A USB drive appears.
  3. Copy keimesh-keypad-flasher.uf2 onto it.
  4. The menu opens with "Flash keypad" selected; nothing is written until you push the
     scroll wheel. The keypad is then written and verified, with each step and a
     progress bar on screen.
  5. On success push the wheel for the keypad test: every key lights up while held and
     typed text appears at the bottom. Push again for the menu.
  6. Choose "Reboot to USB drive" and copy the Meshtastic UF2 back on.
     Meshtastic settings, node database and keys are kept.
  Menu (turn the wheel or hold the push 1 s to move, push to select): Flash keypad,
  Keypad test, Wheel test, I2C scan, Keypad debug, Restart keypad, Reboot to USB drive.
  If it fails, the reason is on screen and on the USB serial port at 115200 baud.
  If it can't connect, fit a 4.7-10 kOhm pull-up from SWIO to 3.3 V.

Option B: with a WCH-LinkE
  wlink flash keimesh-keypad.bin
  (or WCH-LinkUtility / minichlink with keimesh-keypad.hex)

See README.md for the key map and the I2C protocol.
EOF

(cd "$STAGE" && sha256sum keimesh-keypad-flasher.uf2 keimesh-keypad.bin keimesh-keypad.hex keimesh-keypad.elf > SHA256SUMS)

(cd "$ROOT/dist" && zip -rq -X "$NAME.zip" "$NAME")
echo "Wrote dist/$NAME.zip"
