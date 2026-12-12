#include "oled.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i2c.h"

#define OLED_PAGES (OLED_H / 8)
#define GDDRAM_W 132 // an SH1106's RAM width; also covers an SSD1306's 128
#define CTRL_CMD 0x00
#define CTRL_DATA 0x40

static uint8_t fb[OLED_PAGES][OLED_W];
static uint8_t shown[OLED_PAGES][OLED_W];
static bool present;
static bool sh1106;
static bool forceAll;
static uint8_t addr;
static uint8_t colOffset;

static bool cmds(const uint8_t *c, size_t n)
{
    uint8_t buf[40];
    buf[0] = CTRL_CMD;
    memcpy(buf + 1, c, n);
    return i2cWrite(addr, buf, n + 1);
}

static bool writePage(uint8_t page, uint8_t col, const uint8_t *data, size_t n)
{
    const uint8_t a[] = {(uint8_t)(0xB0 | page), (uint8_t)(col & 0x0F), (uint8_t)(0x10 | (col >> 4))};
    if (!cmds(a, sizeof(a)))
        return false;
    static uint8_t buf[1 + GDDRAM_W];
    buf[0] = CTRL_DATA;
    memcpy(buf + 1, data, n);
    return i2cWrite(addr, buf, n + 1);
}

// Same status-register test as Meshtastic's probeOLED and the bootloader: an SH1106 reads
// 0x00/0x08 in the low nibble, an SSD1306 0x03..0x07. Retried until two reads agree.
static bool probe(bool *isSh1106)
{
    uint8_t r = 0, prev;
    int tries = 0;
    do {
        prev = r;
        uint8_t ctrl = CTRL_CMD;
        if (!i2cWrite(addr, &ctrl, 1)) {
            if (tries == 0)
                return false;
            break;
        }
        uint8_t status = 0;
        if (!i2cRead(addr, &status, 1))
            break;
        r = status & 0x0F;
    } while (r != prev && ++tries < 4);
    *isSh1106 = (r == 0x00 || r == 0x08);
    return true;
}

bool oledBegin()
{
    present = false;
    i2cSetClock(400000);
    const uint8_t addrs[] = {0x3C, 0x3D};
    bool found = false;
    for (uint8_t a : addrs) {
        addr = a;
        if (probe(&sh1106)) {
            found = true;
            break;
        }
    }
    if (!found)
        return false;
    colOffset = sh1106 ? 2 : 0; // an SH1106 centres the 128-column glass in 132 columns

    const uint8_t init[] = {
        0xAE,                                     // display off
        0xD5, 0x80,                               // clock divide / oscillator
        0xA8, OLED_H - 1,                         // multiplex
        0xD3, 0x00,                               // display offset
        0x40,                                     // start line 0
        (uint8_t)(sh1106 ? 0xAD : 0x8D),          // SH1106 DC-DC / SSD1306 charge pump...
        (uint8_t)(sh1106 ? 0x8B : 0x14),          // ...on
        0x20, 0x02,                               // SSD1306 page addressing (the SH1106's only mode)
        0xA0, 0xC0,                               // KeiMesh mounts the panel rotated 180 degrees
        0xDA, 0x12,                               // COM pins
        0x81, 0xCF,                               // contrast
        0xD9, 0xF1,                               // pre-charge
        0xDB, 0x40,                               // VCOMH
        0xA4, 0xA6, 0x2E,                         // show RAM, not inverted, no scroll
    };
    if (!cmds(init, sizeof(init)))
        return false;

    // GDDRAM is random at power-up, including the SH1106's columns outside the glass
    static uint8_t blank[GDDRAM_W];
    memset(blank, 0, sizeof(blank));
    for (uint8_t p = 0; p < OLED_PAGES; p++)
        if (!writePage(p, 0, blank, GDDRAM_W))
            return false;
    memset(shown, 0, sizeof(shown));
    forceAll = true;
    present = true;
    oledFlush();

    const uint8_t on[] = {0xAF};
    return cmds(on, sizeof(on));
}

bool oledIsSh1106()
{
    return sh1106;
}

void oledClear()
{
    memset(fb, 0, sizeof(fb));
}

static inline void pixel(int x, int y, bool on)
{
    if (x < 0 || y < 0 || x >= OLED_W || y >= OLED_H)
        return;
    uint8_t m = (uint8_t)(1u << (y & 7));
    if (on)
        fb[y >> 3][x] |= m;
    else
        fb[y >> 3][x] &= (uint8_t)~m;
}

void oledFill(int x, int y, int w, int h, bool on)
{
    for (int i = x; i < x + w; i++)
        for (int j = y; j < y + h; j++)
            pixel(i, j, on);
}

void oledHLine(int x, int y, int w)
{
    oledFill(x, y, w, 1, true);
}

void oledFrame(int x, int y, int w, int h)
{
    oledFill(x, y, w, 1, true);
    oledFill(x, y + h - 1, w, 1, true);
    oledFill(x, y, 1, h, true);
    oledFill(x + w - 1, y, 1, h, true);
}

void oledText(int x, int y, const char *s, bool on)
{
    for (; *s && x < OLED_W; s++, x += OLED_CHAR_W) {
        uint8_t c = (uint8_t)*s;
        if (c < FONT_FIRST || c >= FONT_FIRST + FONT_GLYPHS)
            c = '?';
        const uint8_t *g = &FONT6x8[(c - FONT_FIRST) * FONT_W];
        for (int i = 0; i < FONT_W; i++)
            for (int j = 0; j < 8; j++)
                if (g[i] & (1u << j))
                    pixel(x + i, y + j, on);
    }
}

void oledTextf(int x, int y, bool on, const char *fmt, ...)
{
    char buf[32];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    oledText(x, y, buf, on);
}

void oledTitle(const char *title, const char *right)
{
    oledFill(0, 0, OLED_W, 9, true);
    oledText(OLED_MARGIN, 1, title, false);
    if (right) // the glyphs' blank last column hangs into the margin
        oledText(OLED_W - OLED_MARGIN + 1 - (int)strlen(right) * OLED_CHAR_W, 1, right, false);
}

void oledFlush()
{
    if (!present)
        return;
    i2cSetClock(400000);
    for (uint8_t p = 0; p < OLED_PAGES; p++) {
        if (!forceAll && memcmp(fb[p], shown[p], OLED_W) == 0)
            continue;
        if (!writePage(p, colOffset, fb[p], OLED_W)) {
            present = false; // panel gone (rail off?); oledBegin() brings it back
            return;
        }
        memcpy(shown[p], fb[p], OLED_W);
    }
    forceAll = false;
}
