# Converts the firmware .hex to a UF2 for the Adafruit nRF52 bootloader, refusing any image
# that would reach Meshtastic's storage (warm node store at 0xEA000, LittleFS at 0xED000).
import os
import struct

Import("env")  # noqa: F821

APP_START = 0x26000
APP_END = 0xEA000
FAMILY_NRF52840 = 0xADA52840
UF2_MAGIC0, UF2_MAGIC1, UF2_MAGIC_END = 0x0A324655, 0x9E5D5157, 0x0AB16F30
UF2_FLAG_FAMILY = 0x00002000
PAYLOAD = 256


def read_hex(path):
    data, base = {}, 0
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line.startswith(":"):
                continue
            raw = bytes.fromhex(line[1:])
            count, addr, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
            payload = raw[4 : 4 + count]
            if rtype == 0x00:
                for i, b in enumerate(payload):
                    data[base + addr + i] = b
            elif rtype == 0x02:
                base = ((payload[0] << 8) | payload[1]) << 4
            elif rtype == 0x04:
                base = ((payload[0] << 8) | payload[1]) << 16
            elif rtype == 0x01:
                break
    return data


def make_uf2(source, target, env):
    hex_path = str(target[0])
    data = read_hex(hex_path)
    lo, hi = min(data), max(data)
    if lo < APP_START or hi >= APP_END:
        raise Exception("Image spans 0x%X-0x%X, outside the app region 0x%X-0x%X" % (lo, hi, APP_START, APP_END))

    chunks = sorted({a & ~(PAYLOAD - 1) for a in data})
    blocks = []
    for n, addr in enumerate(chunks):
        payload = bytes(data.get(addr + i, 0xFF) for i in range(PAYLOAD))
        header = struct.pack(
            "<IIIIIIII", UF2_MAGIC0, UF2_MAGIC1, UF2_FLAG_FAMILY, addr, PAYLOAD, n, len(chunks), FAMILY_NRF52840
        )
        blocks.append(header + payload.ljust(476, b"\x00") + struct.pack("<I", UF2_MAGIC_END))

    out = os.path.join(env.subst("$BUILD_DIR"), "keimesh-keypad-flasher.uf2")
    with open(out, "wb") as f:
        f.write(b"".join(blocks))
    print("UF2: %s (0x%X-0x%X, below 0x%X)" % (out, lo, hi, APP_END))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.hex", make_uf2)
