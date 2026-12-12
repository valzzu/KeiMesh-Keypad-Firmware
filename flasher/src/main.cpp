// KeiMesh keypad flasher. Powers the keypad and opens a menu on the OLED (scroll wheel to move,
// push to select): flash the embedded CH32V003 image over SWIO and verify it, a keypad test, an
// I2C scan, restart the keypad, or reboot into the UF2 bootloader so Meshtastic can be dropped
// back on. Nothing is flashed until it is picked. Without a display a push of the wheel flashes,
// and on success the board reboots into the bootloader on its own. Only the app region is used;
// Meshtastic's settings above 0xEA000 are never touched.
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>

#include "../../include/protocol.h"
#include "ch32.h"
#include "i2c.h"
#include "input.h"
#include "keypad_image.h"
#include "oled.h"

#define ATTEMPTS 3
#define POWER_OFF_MS 300
#define POWER_ON_SETTLE_MS 20
#define OLED_POWER_ON_MS 100      // rail settle before the panel is initialised
#define UF2_AFTER_SUCCESS_MS 3000 // headless only; 0 keeps the flasher running after success
#define HOLD_FOR_UF2_MS 2000      // headless only
#define KEYPAD_I2C_HZ 100000      // what Meshtastic's nRF52 Wire runs at
#define KEYPAD_POLL_MS 25
#define KEYPAD_ID_CHECK_MS 1000

enum Outcome { IDLE, RUNNING, DONE, FAILED };
static Outcome outcome = IDLE;
static uint32_t doneAt;
static bool haveDisplay;
static uint32_t railOnAt;

enum Screen { SCREEN_MENU, SCREEN_FLASH, SCREEN_TEST, SCREEN_WHEEL, SCREEN_SCAN, SCREEN_DEBUG };
static Screen screen = SCREEN_FLASH;

// ---------------------------------------------------------------------------------------------
// Serial log and flash screen

#define LOG_LINES 4
#define LOG_COLS 21

static struct {
    char lines[LOG_LINES][LOG_COLS + 1];
    int count;
    int attempt;
    char barLabel[LOG_COLS + 1];
    int barPercent; // -1 hides the bar
    char result[LOG_COLS + 1];
} fl;

// TinyUSB's CDC drops whatever is written while no terminal has the port open, and the port only
// appears after the board re-enumerates as the flasher, so everything logged is also kept in RAM
// and replayed each time a terminal opens the port.
#define LOG_BUF_SIZE 8192

static char logBuf[LOG_BUF_SIZE];
static uint32_t logTotal; // bytes ever logged; the buffer holds the last LOG_BUF_SIZE of them
static bool hostOpen;

static void logStore(const char *s)
{
    for (; *s; s++)
        logBuf[logTotal++ % LOG_BUF_SIZE] = *s;
}

#define HOST_SETTLE_MS 150 // hosts flush their input while still setting up a freshly opened port

static void serialService()
{
    static uint32_t openedAt;
    bool open = Serial;
    if (!open) {
        openedAt = 0;
    } else if (!hostOpen && !openedAt) {
        openedAt = millis() | 1;
        open = false;
    } else if (!hostOpen && millis() - openedAt < HOST_SETTLE_MS) {
        open = false; // lines logged meanwhile go into the buffer and the replay
    }
    if (open && !hostOpen) {
        Serial.print("\r\n--- KeiMesh flasher log since power-on ---\r\n");
        uint32_t start = 0;
        if (logTotal > LOG_BUF_SIZE) {
            Serial.print("[older lines dropped]\r\n");
            start = logTotal - LOG_BUF_SIZE;
            while (start < logTotal && logBuf[start++ % LOG_BUF_SIZE] != '\n') // skip the cut line
                ;
        }
        uint32_t s = start % LOG_BUF_SIZE, n = logTotal - start;
        uint32_t first = n < LOG_BUF_SIZE - s ? n : LOG_BUF_SIZE - s;
        Serial.write((const uint8_t *)logBuf + s, first);
        Serial.write((const uint8_t *)logBuf, n - first);
        Serial.print("--- live ---\r\n");
    }
    hostOpen = open;
}

static void logEmit(const char *line)
{
    serialService(); // replay the backlog first so lines stay in order
    logStore(line);
    logStore("\r\n");
    if (hostOpen) {
        Serial.print(line);
        Serial.print("\r\n");
    }
}

static void logLine(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logEmit(buf);
}

static void drawFlashScreen()
{
    if (!haveDisplay)
        return;
    char right[8] = "";
    if (fl.attempt)
        snprintf(right, sizeof(right), "%d/%d", fl.attempt, ATTEMPTS);
    oledClear();
    oledTitle("Flash keypad", right);
    for (int i = 0; i < fl.count; i++)
        oledText(OLED_MARGIN, 11 + i * OLED_LINE_H, fl.lines[i]);
    if (fl.result[0]) {
        oledText(OLED_MARGIN, 47, fl.result);
        oledText(OLED_MARGIN, 56, outcome == DONE ? "push: keypad test" : "push: menu");
    } else if (fl.barPercent >= 0) {
        oledTextf(OLED_MARGIN, 47, true, "%-15s%3d%%", fl.barLabel, fl.barPercent);
        oledFrame(0, 56, OLED_W, 8);
        oledFill(2, 58, (OLED_W - 4) * fl.barPercent / 100, 4, true);
    }
    oledFlush();
}

// Logs to serial and adds a (truncated) line to the flash screen.
static void say(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logEmit(buf);

    if (fl.count == LOG_LINES) {
        memmove(fl.lines[0], fl.lines[1], sizeof(fl.lines[0]) * (LOG_LINES - 1));
        fl.count--;
    }
    snprintf(fl.lines[fl.count++], LOG_COLS + 1, "%s", buf);
    drawFlashScreen();
}

static void showProgress(const char *label, uint32_t done, uint32_t total)
{
    int pct = total ? (int)(done * 100 / total) : 100;
    if (pct == fl.barPercent && strcmp(label, fl.barLabel) == 0)
        return;
    fl.barPercent = pct;
    snprintf(fl.barLabel, sizeof(fl.barLabel), "%s", label);
    drawFlashScreen();
}

static const char *shortResult(Ch32Result r)
{
    switch (r) {
    case CH32_OK:
        return "ok";
    case CH32_NO_RESPONSE:
        return "no SWIO response";
    case CH32_NOT_HALTED:
        return "core won't halt";
    case CH32_WRONG_CHIP:
        return "not a CH32V003";
    case CH32_PROTECTED:
        return "flash protected";
    case CH32_UNLOCK_FAILED:
        return "unlock failed";
    case CH32_DEBUG_ERROR:
        return "debug cmd failed";
    case CH32_FLASH_ERROR:
        return "flash op failed";
    case CH32_VERIFY_FAILED:
        return "verify mismatch";
    }
    return "?";
}

// ---------------------------------------------------------------------------------------------
// Power. The switched 3.3 V rail feeds the keypad and the OLED alike.

static void railOff()
{
    i2cEnd(); // don't back-feed the OLED or the CH32 through SDA/SCL
    pinMode(PIN_SWIO, INPUT); // ...or through SWIO
    digitalWrite(PIN_3V3_EN, LOW);
}

static void railOn()
{
    digitalWrite(PIN_3V3_EN, HIGH);
    railOnAt = millis();
}

// Restarts I2C once the rail has settled and brings the OLED back; its frame buffer is kept, so
// it shows what it did before the rail was cycled.
static bool displayAfterPowerOn()
{
    while (millis() - railOnAt < OLED_POWER_ON_MS)
        delay(1);
    i2cBegin();
    return haveDisplay && oledBegin();
}

static void powerCycleKeypad()
{
    railOff();
    delay(POWER_OFF_MS);
    railOn();
    delay(POWER_ON_SETTLE_MS);
}

// ---------------------------------------------------------------------------------------------
// Flashing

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
    // Attach first, while the target has only just powered up, then wake the display
    Ch32Result r = ch32Attach(PIN_SWIO, &lo, &hi);
    displayAfterPowerOn();
    if (r != CH32_OK)
        return r;
    say("SWIO ok %d-%d ns", lo, hi);

    uint32_t chipId = 0;
    r = ch32HaltAndReset(&chipId);
    say("chip id %08lx", (unsigned long)chipId);
    if (r != CH32_OK)
        return r;

    const uint32_t padded = (KEYPAD_IMAGE_SIZE + CH32_PAGE_SIZE - 1) & ~(CH32_PAGE_SIZE - 1);
    uint8_t page[CH32_PAGE_SIZE];
    for (uint32_t off = 0; off < padded; off += CH32_PAGE_SIZE) {
        showProgress("Writing", off, padded);
        for (uint32_t i = 0; i < CH32_PAGE_SIZE; i += 4) {
            uint32_t w = imageWord(off + i);
            memcpy(page + i, &w, 4);
        }
        r = ch32WritePage(CH32_FLASH_BASE + off, page);
        if (r != CH32_OK) {
            say("write failed @%04lx", (unsigned long)off);
            return r;
        }
        digitalToggle(LED_BUILTIN);
    }
    showProgress("Writing", padded, padded);
    say("wrote %lu bytes", (unsigned long)padded);

    for (uint32_t off = 0; off < padded; off += 4) {
        if ((off & (CH32_PAGE_SIZE - 1)) == 0)
            showProgress("Verifying", off, padded);
        uint32_t got = 0;
        r = ch32ReadWord(CH32_FLASH_BASE + off, &got);
        if (r != CH32_OK)
            return r;
        if (got != imageWord(off)) {
            logLine("verify failed at 0x%04lx: 0x%08lx != 0x%08lx", (unsigned long)off, (unsigned long)got,
                (unsigned long)imageWord(off));
            say("bad @%04lx", (unsigned long)off);
            return CH32_VERIFY_FAILED;
        }
    }
    showProgress("Verifying", padded, padded);

    ch32Run();
    return CH32_OK;
}

static void runFlasher()
{
    screen = SCREEN_FLASH;
    memset(&fl, 0, sizeof(fl));
    fl.barPercent = -1;
    outcome = RUNNING;
    logLine("KeiMesh keypad flasher: image %lu bytes, crc32 0x%08lx", (unsigned long)KEYPAD_IMAGE_SIZE,
        (unsigned long)KEYPAD_IMAGE_CRC32);
    digitalWrite(LED_BUILTIN, !LED_STATE_ON);

    for (int attempt = 1; attempt <= ATTEMPTS; attempt++) {
        fl.attempt = attempt;
        fl.barPercent = -1;
        say("power-cycling keypad");
        powerCycleKeypad();
        Ch32Result r = flashOnce();
        if (r == CH32_OK) {
            logLine("done, keypad is running the new firmware");
            outcome = DONE;
            doneAt = millis();
            digitalWrite(LED_BUILTIN, LED_STATE_ON);
            snprintf(fl.result, sizeof(fl.result), "OK: flashed+verified");
            drawFlashScreen();
            return;
        }
        logLine("failed: %s", ch32ResultName(r));
        say("failed: %s", shortResult(r));
        if (r == CH32_WRONG_CHIP || r == CH32_PROTECTED)
            break; // retrying won't help
    }
    logLine("giving up");
    outcome = FAILED;
    snprintf(fl.result, sizeof(fl.result), "FAILED, see log");
    fl.barPercent = -1;
    drawFlashScreen();
}

// ---------------------------------------------------------------------------------------------
// Menu

enum MenuItem { ITEM_FLASH, ITEM_TEST, ITEM_WHEEL, ITEM_SCAN, ITEM_DEBUG, ITEM_RESTART, ITEM_UF2, ITEM_COUNT };
static const char *const MENU_LABELS[ITEM_COUNT] = {
    "Flash keypad", "Keypad test", "Wheel test", "I2C scan", "Keypad debug", "Restart keypad", "Reboot to USB drive",
};
static int menuSel;

static void drawMenu()
{
    oledClear();
    oledTitle("KeiMesh flasher");
    for (int i = 0; i < ITEM_COUNT; i++) {
        int y = 9 + i * 8;
        if (i == menuSel) {
            oledFill(0, y, OLED_W, 8, true);
            oledText(OLED_MARGIN, y, MENU_LABELS[i], false);
        } else {
            oledText(OLED_MARGIN, y, MENU_LABELS[i]);
        }
    }
    oledFlush();
}

static void openMenu(int sel)
{
    if (outcome != DONE)
        digitalWrite(LED_BUILTIN, !LED_STATE_ON);
    screen = SCREEN_MENU;
    menuSel = sel;
    drawMenu();
}

static void rebootToUf2()
{
    logLine("rebooting into the UF2 bootloader");
    if (haveDisplay) {
        oledClear();
        oledTitle("USB drive");
        oledText(OLED_MARGIN, 20, "Rebooting into the");
        oledText(OLED_MARGIN, 29, "UF2 bootloader...");
        oledFlush();
    }
    Serial.flush();
    delay(300);
    enterUf2Dfu();
}

// ---------------------------------------------------------------------------------------------
// Keypad test: polls the keypad the way a host would and shows what it reports

#define TEST_TEXT_MAX 64
static const char *const KEY_LABELS[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "DEL", "0", "#"};

static struct {
    bool ack;       // something answered at KM_I2C_ADDR
    uint8_t id, version;
    uint16_t keys;
    uint8_t status;
    uint8_t last;
    uint32_t received;
    bool overflowSeen;
    char text[TEST_TEXT_MAX + 1];
    uint32_t lastPoll, lastIdCheck;
} kp;

static bool keypadRead(uint8_t reg, uint8_t *buf, size_t n)
{
    i2cSetClock(KEYPAD_I2C_HZ);
    return i2cReadReg(KM_I2C_ADDR, reg, buf, n);
}

static void keyName(uint8_t c, char *out, size_t n)
{
    switch (c) {
    case KM_KEY_BACKSPACE:
        snprintf(out, n, "BKSP");
        break;
    case KM_KEY_ENTER:
        snprintf(out, n, "ENTER");
        break;
    case KM_KEY_ESC:
        snprintf(out, n, "ESC");
        break;
    case KM_KEY_LEFT:
        snprintf(out, n, "LEFT");
        break;
    case KM_KEY_UP:
        snprintf(out, n, "UP");
        break;
    case KM_KEY_DOWN:
        snprintf(out, n, "DOWN");
        break;
    case KM_KEY_RIGHT:
        snprintf(out, n, "RIGHT");
        break;
    default:
        if (c >= 0x20 && c < 0x7F)
            snprintf(out, n, "'%c'", c);
        else
            snprintf(out, n, "?");
    }
}

static void testHandleKey(uint8_t c)
{
    kp.last = c;
    kp.received++;
    size_t len = strlen(kp.text);
    if (c == KM_KEY_BACKSPACE) {
        if (len)
            kp.text[len - 1] = 0;
    } else if (c == KM_KEY_ENTER || c == KM_KEY_ESC) {
        kp.text[0] = 0;
    } else if (c >= 0x20 && c < 0x7F) {
        if (len == TEST_TEXT_MAX) {
            memmove(kp.text, kp.text + 1, len);
            len--;
        }
        kp.text[len] = (char)c;
        kp.text[len + 1] = 0;
    }
    char name[8];
    keyName(c, name, sizeof(name));
    logLine("key 0x%02x %s", c, name);
}

static void testPoll()
{
    uint32_t now = millis();
    if (!kp.ack || now - kp.lastIdCheck >= KEYPAD_ID_CHECK_MS) {
        kp.lastIdCheck = now;
        uint8_t idv[2] = {0, 0};
        bool ack = keypadRead(KM_REG_ID, idv, 2);
        if (ack != kp.ack || idv[0] != kp.id)
            logLine(ack ? "keypad answers: id 0x%02x version %u" : "keypad not answering at 0x%02x",
                ack ? idv[0] : KM_I2C_ADDR, idv[1]);
        kp.ack = ack;
        kp.id = idv[0];
        kp.version = idv[1];
    }
    if (!kp.ack)
        return;

    uint8_t count = 0;
    if (!keypadRead(KM_REG_FIFO_COUNT, &count, 1)) {
        kp.ack = false;
        return;
    }
    if (count) {
        uint8_t codes[KM_FIFO_SIZE];
        if (count > KM_FIFO_SIZE)
            count = KM_FIFO_SIZE;
        if (keypadRead(KM_REG_FIFO, codes, count))
            for (uint8_t i = 0; i < count; i++)
                if (codes[i] != KM_KEY_NONE)
                    testHandleKey(codes[i]);
    }
    uint8_t st[3];
    if (keypadRead(KM_REG_KEYS_L, st, 3)) {
        uint16_t keys = (uint16_t)(st[0] | (st[1] << 8));
        if (keys != kp.keys) {
            char held[64] = "";
            int n = 0;
            for (int k = 0; k < 12; k++)
                if (keys & (1U << k))
                    n += snprintf(held + n, sizeof(held) - n, " %s", KEY_LABELS[k]);
            logLine("%7lu ms  held:%s", (unsigned long)now, n ? held : " none");
        }
        kp.keys = keys;
        kp.status = st[2];
        if (st[2] & KM_STATUS_OVERFLOW)
            kp.overflowSeen = true;
    }
}

static void drawTest()
{
    char right[12];
    if (!kp.ack)
        snprintf(right, sizeof(right), "NO ACK");
    else if (kp.id == KM_ID_VALUE)
        snprintf(right, sizeof(right), "v%u", kp.version);
    else
        snprintf(right, sizeof(right), "ID %02x?", kp.id);
    oledClear();
    oledTitle("Keypad test", right);

    // 4x3 grid in the keypad's layout; pressed keys light up
    for (int k = 0; k < 12; k++) {
        int x = OLED_MARGIN + (k % 3) * 21, y = 11 + (k / 3) * 11;
        bool down = kp.ack && (kp.keys & (1u << k));
        const char *label = KEY_LABELS[k];
        int tx = x + (20 - (int)strlen(label) * OLED_CHAR_W) / 2 + 1;
        if (down) {
            oledFill(x, y, 20, 10, true);
            oledText(tx, y + 1, label, false);
        } else {
            oledFrame(x, y, 20, 10);
            oledText(tx, y + 1, label);
        }
    }

    const int rx = OLED_MARGIN + 67;
    if (!kp.ack) {
        oledText(rx, 11, "no answer");
        oledTextf(rx, 20, true, "at 0x%02X", KM_I2C_ADDR);
        oledText(rx, 29, "menu:");
        oledText(rx, 38, "Restart");
    } else {
        if (kp.received) {
            char name[8];
            keyName(kp.last, name, sizeof(name));
            oledText(rx, 11, name);
            oledTextf(rx, 20, true, "0x%02X", kp.last);
        } else {
            oledText(rx, 11, "press a");
            oledText(rx, 20, "key");
        }
        oledTextf(rx, 29, true, "%s%s%s", kp.status & KM_STATUS_CAPS ? "CAPS " : "",
            kp.status & KM_STATUS_SHIFT ? "Sh " : "", kp.status & KM_STATUS_COMPOSING ? "..." : "");
        if (kp.overflowSeen)
            oledText(rx, 38, "OVERFLOW");
    }
    oledText(rx, 47, "push:back");

    // Typed text, scrolled to the end, with a cursor
    char line[LOG_COLS + 1];
    size_t len = strlen(kp.text);
    const char *tail = len > LOG_COLS - 1 ? kp.text + len - (LOG_COLS - 1) : kp.text;
    snprintf(line, sizeof(line), "%s_", tail);
    oledText(OLED_MARGIN, 56, line);
    oledFlush();
}

static void openTest()
{
    screen = SCREEN_TEST;
    memset(&kp, 0, sizeof(kp));
    testPoll();
    drawTest();
}

// ---------------------------------------------------------------------------------------------
// Wheel test: raw A/B/push levels and edge counts, plus every other free Pro Micro pad (with a
// pull-up) that changes level, to find where the wheel is really wired.

static const uint8_t PROBE_PINS[] = {
    0 + 2, 0 + 6, 0 + 8, 0 + 9, 0 + 10, 0 + 17, 0 + 20, 0 + 22, 0 + 24, 0 + 29, 0 + 31,
    32 + 0, 32 + 11, 32 + 13, 32 + 15,
};
#define PROBE_COUNT (sizeof(PROBE_PINS) / sizeof(PROBE_PINS[0]))
static uint32_t probeLevels, probeMoved;
static uint32_t wheelDrawnAt;

static void pinName(uint8_t pin, char *out, size_t n)
{
    snprintf(out, n, "P%d.%02d", pin / 32, pin % 32);
}

static void setPinCnf(uint8_t pin, uint32_t cnf)
{
    (pin < 32 ? NRF_P0 : NRF_P1)->PIN_CNF[pin & 31] = cnf;
}

static uint32_t readProbes()
{
    uint32_t v = 0;
    for (size_t i = 0; i < PROBE_COUNT; i++) {
        uint8_t p = PROBE_PINS[i];
        if (((p < 32 ? NRF_P0 : NRF_P1)->IN >> (p & 31)) & 1)
            v |= 1UL << i;
    }
    return v;
}

static void openWheel()
{
    screen = SCREEN_WHEEL;
    for (size_t i = 0; i < PROBE_COUNT; i++)
        setPinCnf(PROBE_PINS[i], (GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos) |
                                     (GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos) |
                                     (GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos));
    delay(5);
    probeLevels = readProbes();
    probeMoved = 0;
    wheelDrawnAt = 0;
}

static void closeWheel()
{
    for (size_t i = 0; i < PROBE_COUNT; i++)
        setPinCnf(PROBE_PINS[i], (GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos) |
                                     (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos));
}

static void wheelPoll()
{
    uint32_t v = readProbes();
    uint32_t changed = (v ^ probeLevels) & ~probeMoved;
    probeLevels = v;
    for (size_t i = 0; i < PROBE_COUNT; i++)
        if (changed & (1UL << i)) {
            char name[8];
            pinName(PROBE_PINS[i], name, sizeof(name));
            logLine("wheel test: %s changed", name);
        }
    probeMoved |= changed;
}

static void drawWheel()
{
    WheelDebug d = inputWheelDebug();
    char na[8], nb[8], nbtn[8];
    pinName(PIN_ENCODER_A, na, sizeof(na));
    pinName(PIN_ENCODER_B, nb, sizeof(nb));
    pinName(PIN_BUTTON1, nbtn, sizeof(nbtn));
    oledClear();
    oledTitle("Wheel test", "push:back");
    oledTextf(OLED_MARGIN, 11, true, "A %s %s %5lu", na, d.a ? "lo" : "hi", (unsigned long)d.edgesA);
    oledTextf(OLED_MARGIN, 20, true, "B %s %s %5lu", nb, d.b ? "lo" : "hi", (unsigned long)d.edgesB);
    oledTextf(OLED_MARGIN, 29, true, "push %s %s", nbtn, inputButtonHeld() ? "lo" : "hi");
    oledTextf(OLED_MARGIN, 38, true, "clicks %+ld", (long)d.detents);
    oledText(OLED_MARGIN, 47, "other pins moved:");
    char line[LOG_COLS + 1] = "";
    size_t used = 0;
    for (size_t i = 0; i < PROBE_COUNT && used + 6 <= LOG_COLS; i++)
        if (probeMoved & (1UL << i)) {
            pinName(PROBE_PINS[i], line + used, sizeof(line) - used);
            used = strlen(line);
            line[used++] = ' ';
            line[used] = 0;
        }
    oledText(OLED_MARGIN, 56, used ? line : "none");
    oledFlush();
}

// ---------------------------------------------------------------------------------------------
// I2C scan

#define SCAN_MS 1000
static uint8_t scanFound[16];
static int scanCount;
static uint32_t scanAt;

static void doScan()
{
    i2cSetClock(KEYPAD_I2C_HZ);
    scanCount = 0;
    for (uint8_t a = 0x08; a < 0x78; a++)
        if (i2cProbe(a) && scanCount < (int)sizeof(scanFound))
            scanFound[scanCount++] = a;
    scanAt = millis();
}

static void drawScan()
{
    char right[8];
    snprintf(right, sizeof(right), "%d", scanCount);
    oledClear();
    oledTitle("I2C scan", right);
    if (!scanCount)
        oledText(OLED_MARGIN, 11, "nothing found");
    for (int i = 0; i < scanCount && i < 5; i++) {
        uint8_t a = scanFound[i];
        const char *name = a == KM_I2C_ADDR ? "keypad" : (a == 0x3C || a == 0x3D) ? (oledIsSh1106() ? "OLED SH1106" : "OLED SSD1306") : "";
        oledTextf(OLED_MARGIN, 11 + i * OLED_LINE_H, true, "0x%02X %s", a, name);
    }
    oledText(OLED_MARGIN, 56, "push: back");
    oledFlush();
}

static void openScan()
{
    screen = SCREEN_SCAN;
    doScan();
    for (int i = 0; i < scanCount; i++)
        logLine("i2c: 0x%02x", scanFound[i]);
    drawScan();
}

// ---------------------------------------------------------------------------------------------
// Keypad debug: boot the keypad as Meshtastic would, give it time to come up, then halt it over
// SWIO and dump where it is and how its clocks, pins and I2C are set up. Then check the bus wiring
// both ways (nRF drives SDA/SCL and the CH32 reads PC1/PC2, then the reverse), send a STOP, resume
// the keypad and probe it again. Everything goes to the serial log; a summary goes on the OLED.

#define DEBUG_BOOT_MS 1500
#define DEBUG_PC_SAMPLES 8
#define DEBUG_RAM_BYTES 0x80

static char dbgLines[6][LOG_COLS + 1];
static int dbgCount;

static void dbgSay(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logEmit(buf);
    if (dbgCount < 6)
        snprintf(dbgLines[dbgCount++], LOG_COLS + 1, "%s", buf);
}

static void drawDebug(const char *status)
{
    oledClear();
    oledTitle("Keypad debug");
    for (int i = 0; i < dbgCount; i++)
        oledText(OLED_MARGIN, 10 + i * 8, dbgLines[i]);
    oledText(OLED_MARGIN, 57, status);
    oledFlush();
}

static void dbgReg(const char *name, uint32_t addr)
{
    uint32_t v = 0;
    Ch32Result r = ch32ReadWord(addr, &v);
    if (r == CH32_OK)
        logLine("  %-14s @%08lx = %08lx", name, (unsigned long)addr, (unsigned long)v);
    else
        logLine("  %-14s @%08lx : %s", name, (unsigned long)addr, ch32ResultName(r));
}

static void dbgCsr(const char *name, uint16_t regno)
{
    uint32_t v = 0;
    Ch32Result r = ch32ReadCpuReg(regno, &v);
    if (r == CH32_OK)
        logLine("  %-8s = %08lx", name, (unsigned long)v);
    else
        logLine("  %-8s : %s", name, ch32ResultName(r));
}

static void dbgDumpPeripherals()
{
    dbgReg("RCC_CTLR", 0x40021000);
    dbgReg("RCC_CFGR0", 0x40021004);
    dbgReg("RCC_APB2PCENR", 0x40021018);
    dbgReg("RCC_APB1PCENR", 0x4002101C);
    dbgReg("RCC_RSTSCKR", 0x40021024);
    dbgReg("AFIO_PCFR1", 0x40010004);
    dbgReg("GPIOC_CFGLR", 0x40011000);
    dbgReg("GPIOC_INDR", 0x40011008);
    dbgReg("GPIOC_OUTDR", 0x4001100C);
    dbgReg("GPIOD_CFGLR", 0x40011400);
    dbgReg("GPIOD_INDR", 0x40011408);
    dbgReg("GPIOD_OUTDR", 0x4001140C);
    dbgReg("I2C1_CTLR1", 0x40005400);
    dbgReg("I2C1_CTLR2", 0x40005404);
    dbgReg("I2C1_OADDR1", 0x40005408);
    dbgReg("I2C1_STAR1", 0x40005414);
    dbgReg("I2C1_STAR2", 0x40005418);
    dbgReg("I2C1_CKCFGR", 0x4000541C);
    dbgReg("SYSTICK_CTLR", 0xE000F000);
    dbgReg("SYSTICK_CNT", 0xE000F008);
    dbgReg("PFIC_ISR0", 0xE000E000);
    dbgReg("PFIC_IPR0", 0xE000E020);
    dbgReg("PFIC_SCTLR", 0xE000ED10);
    dbgReg("FLASH_STATR", 0x4002200C);
    dbgReg("FLASH_OBR", 0x4002201C);
    dbgReg("OB 0x1ffff800", 0x1FFFF800);
    dbgReg("OB 0x1ffff804", 0x1FFFF804);
    logLine("ram:");
    for (uint32_t off = 0; off < DEBUG_RAM_BYTES; off += 16) {
        uint32_t w[4] = {0, 0, 0, 0};
        for (int i = 0; i < 4; i++)
            ch32ReadWord(0x20000000UL + off + i * 4, &w[i]);
        logLine("  %08lx: %08lx %08lx %08lx %08lx", (unsigned long)(0x20000000UL + off), (unsigned long)w[0],
            (unsigned long)w[1], (unsigned long)w[2], (unsigned long)w[3]);
    }
}

// Open-drain drive of one of the nRF's bus pins, with its pull-up on.
static void busPin(uint32_t pin, bool low)
{
    NRF_GPIO_Type *port = pin < 32 ? NRF_P0 : NRF_P1;
    uint32_t n = pin & 31;
    if (low)
        port->OUTCLR = 1UL << n;
    else
        port->OUTSET = 1UL << n;
    port->PIN_CNF[n] = (GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos) |
                       (GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos) |
                       (GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos) |
                       (GPIO_PIN_CNF_DRIVE_S0D1 << GPIO_PIN_CNF_DRIVE_Pos);
}

static void dbgBusState(const char *what)
{
    uint32_t pa = 0, indr = 0, pd = 0, star2 = 0;
    ch32ReadWord(0x40010808, &pa);
    ch32ReadWord(0x40011008, &indr);
    ch32ReadWord(0x40011408, &pd);
    ch32ReadWord(0x40005418, &star2);
    logLine("  %-22s CH32 PC1(SDA)=%lu PC2(SCL)=%lu  I2C BUSY=%lu  PA=%02lx PC=%02lx PD=%02lx", what,
        (unsigned long)((indr >> 1) & 1), (unsigned long)((indr >> 2) & 1), (unsigned long)((star2 >> 1) & 1),
        (unsigned long)(pa & 0xff), (unsigned long)(indr & 0xff), (unsigned long)(pd & 0xff));
}

static bool dbgProbe(const char *when)
{
    i2cSetClock(KEYPAD_I2C_HZ);
    bool ack = i2cProbe(KM_I2C_ADDR);
    uint8_t idv[2] = {0, 0};
    if (ack)
        i2cReadReg(KM_I2C_ADDR, KM_REG_ID, idv, 2);
    if (ack)
        dbgSay("%s: id %02x v%u", when, idv[0], idv[1]);
    else
        dbgSay("%s: no ACK", when);
    return ack;
}

static void runDebug()
{
    screen = SCREEN_DEBUG;
    dbgCount = 0;
    logLine("--- keypad debug ---");
    drawDebug("booting keypad...");

    railOff();
    delay(POWER_OFF_MS);
    railOn();
    displayAfterPowerOn();
    delay(DEBUG_BOOT_MS);

    dbgProbe("boot");
    drawDebug("attaching...");

    int lo = 0, hi = 0;
    Ch32Result r = ch32Attach(PIN_SWIO, &lo, &hi);
    if (r != CH32_OK) {
        dbgSay("SWIO: %s", shortResult(r));
        drawDebug("push: menu");
        return;
    }
    logLine("SWIO window %d-%d ns", lo, hi);

    // Where the core spends its time: halt, read dpc, let it go, repeat
    uint32_t pcs[DEBUG_PC_SAMPLES];
    uint32_t statusBefore = 0;
    int got = 0;
    for (int i = 0; i < DEBUG_PC_SAMPLES; i++) {
        r = ch32Halt(i == 0 ? &statusBefore : nullptr);
        if (r != CH32_OK)
            break;
        if (ch32ReadCpuReg(0x7b1, &pcs[got]) == CH32_OK)
            got++;
        ch32Resume();
        delay(37);
    }
    logLine("dmstatus before halt %08lx (%s)", (unsigned long)statusBefore,
        statusBefore & (1UL << 11) ? "running" : statusBefore & (1UL << 9) ? "halted" : "?");
    char pcLine[128];
    int n = snprintf(pcLine, sizeof(pcLine), "pc samples:");
    for (int i = 0; i < got && n < (int)sizeof(pcLine) - 10; i++)
        n += snprintf(pcLine + n, sizeof(pcLine) - n, " %04lx", (unsigned long)pcs[i]);
    logLine("%s", pcLine);

    // Halt, save what the memory reads borrow, look, put it back and resume
    if (r == CH32_OK)
        r = ch32Halt(nullptr);
    if (r == CH32_OK)
        r = ch32SaveRegs();
    if (r != CH32_OK) {
        dbgSay("halt: %s", shortResult(r));
        drawDebug("push: menu");
        return;
    }
    logLine("cpu:");
    dbgCsr("dpc", 0x7b1);
    dbgCsr("mcause", 0x342);
    dbgCsr("mepc", 0x341);
    dbgCsr("mstatus", 0x300);
    dbgCsr("ra", 0x1001);
    dbgCsr("sp", 0x1002);
    logLine("peripherals:");
    dbgDumpPeripherals();

    // Bus wiring and BUSY: pull each line low from the nRF and see what the CH32 reads
    logLine("bus test (nRF drives, CH32 reads):");
    dbgBusState("bus as found");
    i2cEnd();
    busPin(PIN_WIRE_SCL, false);
    busPin(PIN_WIRE_SDA, false);
    delay(2);
    dbgBusState("nRF both released");
    busPin(PIN_WIRE_SDA, true);
    delay(2);
    dbgBusState("nRF SDA low");
    busPin(PIN_WIRE_SDA, false); // SDA rising while SCL is high: a STOP
    delay(2);
    dbgBusState("after STOP");
    busPin(PIN_WIRE_SCL, true);
    delay(2);
    dbgBusState("nRF SCL low");
    busPin(PIN_WIRE_SCL, false);
    delay(2);
    dbgBusState("nRF SCL released");

    // The other way round: the CH32 drives PC1 / PC2 low as plain GPIO, the nRF reads its pins
    logLine("bus test (CH32 drives, nRF reads):");
    uint32_t cfglr = 0, outdr = 0;
    ch32ReadWord(0x40011000, &cfglr);
    ch32ReadWord(0x4001100C, &outdr);
    NRF_GPIO_Type *sdaPort = PIN_WIRE_SDA < 32 ? NRF_P0 : NRF_P1, *sclPort = PIN_WIRE_SCL < 32 ? NRF_P0 : NRF_P1;
    for (int bit = 1; bit <= 2; bit++) {
        ch32WriteWord(0x4001100C, outdr & ~(1UL << bit));
        ch32WriteWord(0x40011000, (cfglr & ~(0xFUL << (bit * 4))) | (0x6UL << (bit * 4))); // GP open-drain
        delay(2);
        logLine("  CH32 PC%d low: nRF SDA=%lu SCL=%lu", bit, (unsigned long)((sdaPort->IN >> (PIN_WIRE_SDA & 31)) & 1),
            (unsigned long)((sclPort->IN >> (PIN_WIRE_SCL & 31)) & 1));
        ch32WriteWord(0x40011000, cfglr);
        ch32WriteWord(0x4001100C, outdr);
        delay(2);
    }
    logLine("  both released: nRF SDA=%lu SCL=%lu", (unsigned long)((sdaPort->IN >> (PIN_WIRE_SDA & 31)) & 1),
        (unsigned long)((sclPort->IN >> (PIN_WIRE_SCL & 31)) & 1));

    i2cBegin();
    dbgReg("I2C1_STAR1", 0x40005414);
    dbgReg("I2C1_STAR2", 0x40005418);

    r = ch32RestoreRegs();
    ch32Resume();
    if (r != CH32_OK)
        logLine("restore regs: %s", ch32ResultName(r));
    delay(20);
    bool ackAfterStop = dbgProbe("after STOP");

    if (!ackAfterStop) {
        // Last try: reset the CH32 now that the bus is idle and pulled up
        ch32Run();
        delay(200);
        dbgProbe("after reset");
    }
    logLine("--- end of keypad debug ---");
    drawDebug("push: menu");
}

// ---------------------------------------------------------------------------------------------

static void restartKeypad()
{
    logLine("restarting keypad");
    if (haveDisplay) {
        oledClear();
        oledTitle("Restart keypad");
        oledText(OLED_MARGIN, 20, "Power-cycling...");
        oledFlush();
    }
    railOff();
    delay(POWER_OFF_MS);
    railOn();
    displayAfterPowerOn();
}

static void menuSelect()
{
    switch (menuSel) {
    case ITEM_FLASH:
        runFlasher();
        break;
    case ITEM_TEST:
        openTest();
        break;
    case ITEM_WHEEL:
        openWheel();
        break;
    case ITEM_SCAN:
        openScan();
        break;
    case ITEM_DEBUG:
        runDebug();
        break;
    case ITEM_RESTART:
        restartKeypad();
        openTest();
        break;
    case ITEM_UF2:
        rebootToUf2();
        break;
    }
}

static void uiLoop()
{
    int turn = inputTakeDetents();
    ButtonEvent button = inputButton();

    switch (screen) {
    case SCREEN_MENU:
        if (button == BUTTON_LONG)
            turn++; // holding the push moves down too, so the menu works without the wheel
        if (turn) {
            menuSel = ((menuSel + turn) % ITEM_COUNT + ITEM_COUNT) % ITEM_COUNT;
            drawMenu();
        }
        if (button == BUTTON_SHORT)
            menuSelect();
        break;

    case SCREEN_FLASH:
        if (button == BUTTON_SHORT) {
            if (outcome == DONE)
                openTest();
            else
                openMenu(ITEM_FLASH);
        }
        if (outcome == FAILED)
            digitalWrite(LED_BUILTIN, (millis() / 100) & 1);
        break;

    case SCREEN_TEST:
        if (button == BUTTON_SHORT || button == BUTTON_LONG) {
            openMenu(ITEM_TEST);
            break;
        }
        if (millis() - kp.lastPoll >= KEYPAD_POLL_MS) {
            kp.lastPoll = millis();
            testPoll();
            drawTest();
        }
        break;

    case SCREEN_WHEEL:
        if (button == BUTTON_SHORT) {
            closeWheel();
            openMenu(ITEM_WHEEL);
            break;
        }
        wheelPoll();
        if (millis() - wheelDrawnAt >= 50) {
            wheelDrawnAt = millis();
            drawWheel();
        }
        break;

    case SCREEN_DEBUG:
        if (button == BUTTON_SHORT || button == BUTTON_LONG)
            openMenu(ITEM_DEBUG);
        break;

    case SCREEN_SCAN:
        if (button == BUTTON_SHORT || button == BUTTON_LONG) {
            openMenu(ITEM_SCAN);
            break;
        }
        if (millis() - scanAt >= SCAN_MS) {
            doScan();
            drawScan();
        }
        break;
    }
}

// No display: the LED blinks slowly until a push of the wheel flashes; on success the board reboots
// into the bootloader, on failure the LED blinks fast and another push retries. Holding the wheel
// gets the USB drive back at any time.
static void headlessLoop()
{
    if (outcome == DONE) {
        if (UF2_AFTER_SUCCESS_MS && millis() - doneAt > UF2_AFTER_SUCCESS_MS)
            rebootToUf2();
        return;
    }
    digitalWrite(LED_BUILTIN, (millis() / (outcome == FAILED ? 100 : 500)) & 1);
    if (inputButtonHeld()) {
        uint32_t pressed = millis();
        while (inputButtonHeld()) {
            if (millis() - pressed > HOLD_FOR_UF2_MS)
                rebootToUf2();
            delay(10);
        }
        runFlasher();
    }
}

void setup()
{
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, !LED_STATE_ON);
    pinMode(PIN_3V3_EN, OUTPUT);
    inputBegin();

    railOn();
    haveDisplay = true; // until the probe says otherwise
    haveDisplay = displayAfterPowerOn();

    Serial.begin(115200);
    logLine("KeiMesh keypad flasher: image %lu bytes, crc32 0x%08lx, %s", (unsigned long)KEYPAD_IMAGE_SIZE,
        (unsigned long)KEYPAD_IMAGE_CRC32,
        haveDisplay ? "pick Flash keypad in the menu" : "no display, push the wheel to flash");
    if (haveDisplay)
        openMenu(ITEM_FLASH);
}

// One-letter commands on the USB serial port, so the flasher can be driven from a computer:
// f = flash, d = keypad debug, t = keypad test, z = I2C stress test, s = I2C scan, u = reboot to USB drive.
static void serialCommands()
{
    while (Serial.available()) {
        switch (Serial.read()) {
        case 'f':
            runFlasher();
            break;
        case 'd':
            runDebug();
            break;
        case 'z': {
            // Stress: reads of registers with known contents, counting wrong answers
            i2cSetClock(KEYPAD_I2C_HZ);
            int bad = 0, nack = 0, total = 0;
            for (int i = 0; i < 500; i++) {
                static const uint8_t regs[3] = {0, 7, 1};
                static const uint8_t lens[3] = {2, 2, 1};
                static const uint8_t want[3][2] = {{0x4b, 0x01}, {0x64, 0x3c}, {0x01, 0}};
                for (int k = 0; k < 3; k++) {
                    uint8_t b[2] = {0, 0};
                    total++;
                    if (!i2cReadReg(KM_I2C_ADDR, regs[k], b, lens[k])) {
                        nack++;
                        continue;
                    }
                    if (b[0] != want[k][0] || (lens[k] > 1 && b[1] != want[k][1])) {
                        if (bad < 5)
                            logLine("  wrong: reg %u -> %02x %02x", regs[k], b[0], b[1]);
                        bad++;
                    }
                }
            }
            logLine("stress: %d reads, %d wrong, %d failed", total, bad, nack);
            break;
        }
        case 't':
            if (haveDisplay)
                openTest();
            break;
        case 's':
            if (haveDisplay) {
                openScan(); // logs what it finds
            } else {
                doScan();
                for (int i = 0; i < scanCount; i++)
                    logLine("i2c: 0x%02x", scanFound[i]);
            }
            break;
        case 'u':
            rebootToUf2();
            break;
        }
    }
}

void loop()
{
    serialService();
    serialCommands();
    if (haveDisplay)
        uiLoop();
    else
        headlessLoop();
    delay(2);
}
