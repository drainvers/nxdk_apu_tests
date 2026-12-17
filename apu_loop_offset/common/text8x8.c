// SPDX-License-Identifier: MIT
//
// Minimal 8x8 text output for the test report. nxdk's debugPrint() uses a
// built-in 8x16 font that fits about 25 lines on a 640x480 screen; this
// fits 43 lines of 73 characters. Otherwise it behaves like debugPrint():
// '\n' starts a new line, long lines wrap, and the screen is cleared when it
// is full. Assumes a 32 bpp video mode.
//
// The font is font8x8 (public domain), as shipped in nxdk's
// lib/hal/font_terminal.h; see font8x8.h.

#include <hal/video.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const unsigned char text_font[] = {
#include "font8x8.h"
};

#define TEXT_MARGIN 25 // keep clear of TV overscan, as debugPrint() does
#define TEXT_CELL_W FONT_WIDTH // glyphs have a blank column on the right
#define TEXT_CELL_H (FONT_HEIGHT + 2) // 2 px between lines

#define TEXT_FG 0x00FFFFFFu
#define TEXT_BG 0x00000000u

static int text_x = TEXT_MARGIN;
static int text_y = TEXT_MARGIN;

static void text_clear(void)
{
    VIDEO_MODE vm = XVideoGetMode();
    memset(XVideoGetFB(), 0, vm.width * vm.height * ((vm.bpp + 7) / 8));
    text_x = TEXT_MARGIN;
    text_y = TEXT_MARGIN;
}

static void text_draw_char(unsigned char c, int x, int y, int width)
{
    uint32_t *row = (uint32_t *)XVideoGetFB() + y * width + x;
    const unsigned char *glyph = &text_font[c * FONT_HEIGHT];

    for (int h = 0; h < FONT_HEIGHT; h++, row += width) {
        for (int w = 0; w < FONT_WIDTH; w++) {
            // font8x8 stores the leftmost pixel in bit 0
            row[w] = (glyph[h] >> w) & 1 ? TEXT_FG : TEXT_BG;
        }
    }
}

static void textPrint(const char *format, ...)
    __attribute__((format(printf, 1, 2)));

static void textPrint(const char *format, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    VIDEO_MODE vm = XVideoGetMode();
    for (const unsigned char *s = (const unsigned char *)buffer; *s; s++) {
        if (*s == '\n') {
            text_x = TEXT_MARGIN;
            text_y += TEXT_CELL_H;
            continue;
        }
        if (*s == '\r') {
            text_x = TEXT_MARGIN;
            continue;
        }
        if (text_x + FONT_WIDTH > vm.width - TEXT_MARGIN) {
            text_x = TEXT_MARGIN;
            text_y += TEXT_CELL_H;
        }
        if (text_y + FONT_HEIGHT > vm.height - TEXT_MARGIN) {
            text_clear();
        }
        text_draw_char(*s, text_x, text_y, vm.width);
        text_x += TEXT_CELL_W;
    }

    XVideoFlushFB();
}
