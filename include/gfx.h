#ifndef _LOS_GFX_H
#define _LOS_GFX_H

#include "types.h"

#define GFX_W 320
#define GFX_H 200

/* Index into our own custom 256-colour palette, not the classic VGA 16. */
enum gfx_color {
    GC_BLACK = 0, GC_DESKTOP, GC_DESKTOP_DARK, GC_WIN_BG, GC_WIN_BORDER,
    GC_TITLE_ACTIVE, GC_TITLE_INACTIVE, GC_TITLE_TEXT, GC_TEXT, GC_TEXT_DIM,
    GC_TASKBAR, GC_TASKBAR_HI, GC_BUTTON, GC_BUTTON_HI, GC_CLOSE, GC_WHITE,
    GC_ICON_TERM, GC_ICON_INFO, GC_ICON_PAINT, GC_ICON_POWER, GC_CURSOR,
    GC_SHADOW, GC_SELECT, GC_PAINT_BG, GC_COUNT
};

void gfx_enter_mode13h(void);
void gfx_leave_mode13h(void);   /* restores classic 80x25 text mode */

void gfx_clear(uint8_t color);
void gfx_putpixel(int x, int y, uint8_t color);
void gfx_fill_rect(int x, int y, int w, int h, uint8_t color);
void gfx_draw_rect(int x, int y, int w, int h, uint8_t color);
void gfx_draw_hline(int x, int y, int w, uint8_t color);
void gfx_draw_vline(int x, int y, int h, uint8_t color);
void gfx_draw_line(int x0, int y0, int x1, int y1, uint8_t color);
void gfx_draw_char(int x, int y, char c, uint8_t color);
void gfx_draw_text(int x, int y, const char *s, uint8_t color);
int  gfx_text_width(const char *s);
void gfx_blit(void);            /* copies the back buffer to 0xA0000 */

#endif
