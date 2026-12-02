// KeiMesh keypad flasher. Powers the keypad, programs the embedded CH32V003 image over SWIO,
// verifies it, then reboots into the UF2 bootloader so Meshtastic can be dropped back on.
// Only the app region is used; Meshtastic's settings above 0xEA000 are never touched.
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>

#include "ch32.h"
#include "keypad_image.h"

#define ATTEMPTS 3
#define POWER_OFF_MS 300
#define POWER_ON_SETTLE_MS 20
#define SERIAL_WAIT_MS 3000
#define UF2_AFTER_SUCCESS_MS 3000 // 0 keeps the flasher running after success
#define HOLD_FOR_UF2_MS 2000

enum Outcome { RUNNING, DONE, FAILED };
static Outcome outcome = RUNNING;
static uint32_t doneAt;

static void logLine(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Serial.print(buf);
    Serial.print("\r\n");
}

static void powerCycleKeypad()
{
    pinMode(PIN_SWIO, INPUT); // don't back-feed the CH32 while it is off
    digitalWrite(PIN_3V3_EN, LOW);
    delay(POWER_OFF_MS);
    digitalWrite(PIN_3V3_EN, HIGH);
    delay(POWER_ON_SETTLE_MS);
}

static uint32_t imageWord(uint32_t offset)
{
    uint8_t b[4] = {0xff, 0xff, 0xff, 0xff};
    for (uint32_t i = 0; i < 4 && offset + i < KEYPAD_IMAGE_SIZE; i++)
        b[i] = KEYPAD_IMAGE[offset + i];
    uint32_t w;
    memcpy(&w, b, 4);
    return w;
}

static Ch32Result flashOnce()
{
    int lo = 0, hi = 0;
    Ch32Result r = ch32Attach(PIN_SWIO, &lo, &hi);
    if (r != CH32_OK)
        return r;
    logLine("SWIO up, read sample window %d-%d ns", lo, hi);

    uint32_t chipId = 0;
    r = ch32HaltAndReset(&chipId);
    logLine("chip id 0x%08lx", (unsigned long)chipId);
    if (r != CH32_OK)
        return r;

    const uint32_t padded = (KEYPAD_IMAGE_SIZE + CH32_PAGE_SIZE - 1) & ~(CH32_PAGE_SIZE - 1);
    uint8_t page[CH32_PAGE_SIZE];
    for (uint32_t off = 0; off < padded; off += CH32_PAGE_SIZE) {
        for (uint32_t i = 0; i < CH32_PAGE_SIZE; i += 4) {
            uint32_t w = imageWord(off + i);
            memcpy(page + i, &w, 4);
        }
        r = ch32WritePage(CH32_FLASH_BASE + off, page);
        if (r != CH32_OK) {
            logLine("write failed at 0x%04lx", (unsigned long)off);
            return r;
        }
        digitalToggle(LED_BUILTIN);
    }
    logLine("wrote %lu bytes, verifying", (unsigned long)padded);

    for (uint32_t off = 0; off < padded; off += 4) {
        uint32_t got = 0;
        r = ch32ReadWord(CH32_FLASH_BASE + off, &got);
        if (r != CH32_OK)
            return r;
        if (got != imageWord(off)) {
            logLine("verify failed at 0x%04lx: 0x%08lx != 0x%08lx", (unsigned long)off, (unsigned long)got,
                (unsigned long)imageWord(off));
            return CH32_VERIFY_FAILED;
        }
    }

    ch32Run();
    return CH32_OK;
}

static void runFlasher()
{
    outcome = RUNNING;
    logLine("KeiMesh keypad flasher: image %lu bytes, crc32 0x%08lx", (unsigned long)KEYPAD_IMAGE_SIZE,
        (unsigned long)KEYPAD_IMAGE_CRC32);

    for (int attempt = 1; attempt <= ATTEMPTS; attempt++) {
        logLine("attempt %d", attempt);
        powerCycleKeypad();
        Ch32Result r = flashOnce();
        if (r == CH32_OK) {
            logLine("done, keypad is running the new firmware");
            outcome = DONE;
            doneAt = millis();
            digitalWrite(LED_BUILTIN, LED_STATE_ON);
            return;
        }
        logLine("failed: %s", ch32ResultName(r));
        if (r == CH32_WRONG_CHIP || r == CH32_PROTECTED)
            break; // retrying won't help
    }
    logLine("giving up. Press the wheel to retry, hold it %d s for the UF2 bootloader", HOLD_FOR_UF2_MS / 1000);
    outcome = FAILED;
}

void setup()
{
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, !LED_STATE_ON);
    pinMode(PIN_BUTTON1, INPUT_PULLUP);
    pinMode(PIN_3V3_EN, OUTPUT);

    Serial.begin(115200);
    uint32_t start = millis();
    while (!Serial && millis() - start < SERIAL_WAIT_MS)
        delay(10);

    runFlasher();
}

void loop()
{
    if (outcome == DONE) {
        if (UF2_AFTER_SUCCESS_MS && millis() - doneAt > UF2_AFTER_SUCCESS_MS) {
            logLine("rebooting into the UF2 bootloader");
            Serial.flush();
            delay(100);
            enterUf2Dfu();
        }
        delay(10);
        return;
    }

    // Failed: fast blink, short press retries, long press goes to the bootloader
    digitalWrite(LED_BUILTIN, (millis() / 100) & 1);
    if (digitalRead(PIN_BUTTON1) == LOW) {
        uint32_t pressed = millis();
        while (digitalRead(PIN_BUTTON1) == LOW) {
            if (millis() - pressed > HOLD_FOR_UF2_MS) {
                logLine("rebooting into the UF2 bootloader");
                Serial.flush();
                delay(100);
                enterUf2Dfu();
            }
            delay(10);
        }
        runFlasher();
    }
    delay(10);
}
