/* Raw VGA mode 13h (320x200, 256 colours) driver. No BIOS calls: by the time
   kmain() runs we are already in 32-bit protected mode with no way back to
   real mode, so the mode switch is done the same way every "bare metal" OS
   does it - by writing the standard VGA hardware registers directly. The
   register values below are the well known mode 13h / mode 3 hardware
   tables (Sequencer, CRTC, Graphics Controller, Attribute Controller). */

#include "gfx.h"
#include "font8x8.h"
#include "io.h"
#include "string.h"

#define VGA_MISC_WRITE   0x3C2
#define VGA_SEQ_INDEX    0x3C4
#define VGA_SEQ_DATA     0x3C5
#define VGA_CRTC_INDEX   0x3D4
#define VGA_CRTC_DATA    0x3D5
#define VGA_GC_INDEX     0x3CE
#define VGA_GC_DATA      0x3CF
#define VGA_AC_INDEX     0x3C0
#define VGA_AC_WRITE     0x3C0
#define VGA_AC_READ      0x3C1
#define VGA_INSTAT_READ  0x3DA
#define VGA_DAC_INDEX    0x3C8
#define VGA_DAC_DATA     0x3C9

static uint8_t *const framebuffer = (uint8_t *)0xA0000;
static uint8_t backbuf[GFX_W * GFX_H];

struct vga_regs {
    uint8_t misc;
    uint8_t seq[5];
    uint8_t crtc[25];
    uint8_t gc[9];
    uint8_t ac[21];
};

static const struct vga_regs mode_13h = {
    .misc = 0x63,
    .seq  = { 0x03, 0x01, 0x0F, 0x00, 0x0E },
    .crtc = { 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F,
              0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
              0x9C, 0x0E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3, 0xFF },
    .gc   = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF },
    .ac   = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
              0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
              0x41, 0x00, 0x0F, 0x00, 0x00 },
};

static const struct vga_regs mode_text_03 = {
    .misc = 0x67,
    .seq  = { 0x03, 0x00, 0x03, 0x00, 0x02 },
    .crtc = { 0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F,
              0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x50,
              0x9C, 0x0E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3, 0xFF },
    .gc   = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF },
    .ac   = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
              0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
              0x0C, 0x00, 0x0F, 0x08, 0x00 },
};

static void apply_regs(const struct vga_regs *r)
{
    outb(VGA_MISC_WRITE, r->misc);

    for (int i = 0; i < 5; i++) {
        outb(VGA_SEQ_INDEX, (uint8_t)i);
        outb(VGA_SEQ_DATA, r->seq[i]);
    }

    /* Unlock CRTC registers 0-7 (bit 7 of index 0x11 otherwise protects
       them), write all 25, then restore the protection bit. */
    outb(VGA_CRTC_INDEX, 0x11);
    outb(VGA_CRTC_DATA, (uint8_t)(inb(VGA_CRTC_DATA) & ~0x80));
    for (int i = 0; i < 25; i++) {
        outb(VGA_CRTC_INDEX, (uint8_t)i);
        outb(VGA_CRTC_DATA, r->crtc[i]);
    }

    for (int i = 0; i < 9; i++) {
        outb(VGA_GC_INDEX, (uint8_t)i);
        outb(VGA_GC_DATA, r->gc[i]);
    }

    (void)inb(VGA_INSTAT_READ);        /* reset the AC index/data flip-flop */
    for (int i = 0; i < 21; i++) {
        outb(VGA_AC_INDEX, (uint8_t)i);
        outb(VGA_AC_WRITE, r->ac[i]);
    }
    (void)inb(VGA_INSTAT_READ);
    outb(VGA_AC_INDEX, 0x20);           /* re-enable the palette */
}

/* Our own 24 colour palette (6-bit DAC values, 0-63 per channel), loaded
   into DAC slots 0..GC_COUNT-1. Anything mode 13h needs beyond that keeps
   whatever the default 256-colour DAC table already has. */
static void load_palette(void)
{
    static const uint8_t pal[GC_COUNT][3] = {
        [GC_BLACK]          = { 0,  0,  0  },
        [GC_DESKTOP]        = { 8,  20, 36 },
        [GC_DESKTOP_DARK]   = { 4,  12, 24 },
        [GC_WIN_BG]         = { 48, 48, 50 },
        [GC_WIN_BORDER]     = { 20, 20, 22 },
        [GC_TITLE_ACTIVE]   = { 10, 28, 46 },
        [GC_TITLE_INACTIVE] = { 24, 24, 26 },
        [GC_TITLE_TEXT]     = { 63, 63, 63 },
        [GC_TEXT]           = { 8,  8,  8  },
        [GC_TEXT_DIM]       = { 30, 30, 32 },
        [GC_TASKBAR]        = { 6,  6,  8  },
        [GC_TASKBAR_HI]     = { 14, 14, 18 },
        [GC_BUTTON]         = { 40, 40, 42 },
        [GC_BUTTON_HI]      = { 52, 52, 54 },
        [GC_CLOSE]          = { 54, 10, 10 },
        [GC_WHITE]          = { 63, 63, 63 },
        [GC_ICON_TERM]      = { 10, 40, 16 },
        [GC_ICON_INFO]      = { 10, 24, 50 },
        [GC_ICON_PAINT]     = { 50, 30, 10 },
        [GC_ICON_POWER]     = { 50, 10, 10 },
        [GC_CURSOR]         = { 63, 63, 63 },
        [GC_SHADOW]         = { 2,  2,  2  },
        [GC_SELECT]         = { 16, 36, 54 },
        [GC_PAINT_BG]       = { 63, 63, 63 },
    };

    outb(VGA_DAC_INDEX, 0);
    for (int i = 0; i < GC_COUNT; i++) {
        outb(VGA_DAC_DATA, pal[i][0]);
        outb(VGA_DAC_DATA, pal[i][1]);
        outb(VGA_DAC_DATA, pal[i][2]);
    }
}

void gfx_enter_mode13h(void)
{
    apply_regs(&mode_13h);
    load_palette();
    memset(backbuf, GC_BLACK, sizeof(backbuf));
    gfx_blit();
}

void gfx_leave_mode13h(void)
{
    apply_regs(&mode_text_03);
}

void gfx_blit(void)
{
    memcpy(framebuffer, backbuf, sizeof(backbuf));
}

void gfx_clear(uint8_t color)
{
    memset(backbuf, color, sizeof(backbuf));
}

void gfx_putpixel(int x, int y, uint8_t color)
{
    if ((unsigned)x >= GFX_W || (unsigned)y >= GFX_H)
        return;
    backbuf[y * GFX_W + x] = color;
}

void gfx_fill_rect(int x, int y, int w, int h, uint8_t color)
{
    for (int row = 0; row < h; row++) {
        int yy = y + row;
        if ((unsigned)yy >= GFX_H)
            continue;
        int x0 = x, x1 = x + w;
        if (x0 < 0) x0 = 0;
        if (x1 > GFX_W) x1 = GFX_W;
        if (x0 < x1)
            memset(&backbuf[yy * GFX_W + x0], color, (size_t)(x1 - x0));
    }
}

void gfx_draw_hline(int x, int y, int w, uint8_t color)
{
    gfx_fill_rect(x, y, w, 1, color);
}

void gfx_draw_vline(int x, int y, int h, uint8_t color)
{
    for (int row = 0; row < h; row++)
        gfx_putpixel(x, y + row, color);
}

void gfx_draw_rect(int x, int y, int w, int h, uint8_t color)
{
    gfx_draw_hline(x, y, w, color);
    gfx_draw_hline(x, y + h - 1, w, color);
    gfx_draw_vline(x, y, h, color);
    gfx_draw_vline(x + w - 1, y, h, color);
}

void gfx_draw_line(int x0, int y0, int x1, int y1, uint8_t color)
{
    int dx = x1 - x0 < 0 ? x0 - x1 : x1 - x0;
    int dy = y1 - y0 < 0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = (dx > dy ? dx : -dy) / 2;

    for (;;) {
        gfx_putpixel(x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = err;
        if (e2 > -dx) { err -= dy; x0 += sx; }
        if (e2 <  dy) { err += dx; y0 += sy; }
    }
}

void gfx_draw_char(int x, int y, char c, uint8_t color)
{
    if (c < FONT8X8_FIRST || c > FONT8X8_LAST)
        return;
    const uint8_t *glyph = font8x8[(unsigned char)c - FONT8X8_FIRST];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++)
            if (bits & (0x80 >> col))
                gfx_putpixel(x + col, y + row, color);
    }
}

void gfx_draw_text(int x, int y, const char *s, uint8_t color)
{
    int cx = x;
    for (; *s; s++) {
        gfx_draw_char(cx, y, *s, color);
        cx += 8;
    }
}

int gfx_text_width(const char *s)
{
    return (int)strlen(s) * 8;
}
