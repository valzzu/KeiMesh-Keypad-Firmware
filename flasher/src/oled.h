// 128x64 I2C OLED, SSD1306 or SH1106 (probed at start-up like the KeiMesh bootloader does),
// drawn into a RAM frame buffer. oledFlush() only sends the pages that changed.
#pragma once

#include <stdint.h>

#define OLED_W 128
#define OLED_H 64
#define OLED_CHAR_W 6
#define OLED_LINE_H 9
#define OLED_MARGIN 3 // left and right text inset; a 21-character line still fits

// Probes 0x3C/0x3D and initialises the panel. Call with the bus up and the rail powered.
// The frame buffer is kept, so after a power cycle the next flush redraws it all.
bool oledBegin();
bool oledIsSh1106();

void oledClear();
void oledFill(int x, int y, int w, int h, bool on);
void oledFrame(int x, int y, int w, int h);
void oledHLine(int x, int y, int w);
// Draws text with its top-left at (x, y). on = false draws dark text over a filled area.
void oledText(int x, int y, const char *s, bool on = true);
void oledTextf(int x, int y, bool on, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
// Inverted bar across the top with a title and optional right-aligned text.
void oledTitle(const char *title, const char *right = nullptr);
void oledFlush();
