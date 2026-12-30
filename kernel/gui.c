/* A small desktop/window manager running on top of the mode 13h driver.
   This is deliberately modest: fixed-size, non-resizable windows, a
   handful of demo applications, no networking yet. Entered with the shell
   command "gui", left with Esc or the taskbar's "Shell" button, at which
   point the 80x25 text console the shell was already running in comes
   right back (we never left that session - it is simply not being drawn
   to while the GUI owns the screen). */

#include "gui.h"
#include "gfx.h"
#include "mouse.h"
#include "keyboard.h"
#include "timer.h"
#include "rtc.h"
#include "mem.h"
#include "version.h"
#include "string.h"
#include "io.h"

#define TASKBAR_H   12
#define SCREEN_W    GFX_W
#define SCREEN_H    GFX_H

enum app_kind { APP_TERMINAL, APP_INFO, APP_PAINT, APP_COUNT };

typedef struct {
    const char *title;
    int x, y, w, h;
    bool open;
    enum app_kind kind;
} window_t;

static window_t windows[APP_COUNT] = {
    { "Terminal",    20,  20, 170, 110, false, APP_TERMINAL },
    { "System Info", 70,  40, 180,  96, false, APP_INFO },
    { "Paint",       120, 55, 150, 100, false, APP_PAINT },
};
static int zorder[APP_COUNT] = { 0, 1, 2 };   /* front is the last entry */
static bool running;

/* --- terminal app ------------------------------------------------------- */

#define TERM_COLS 20
#define TERM_ROWS 10
static char term_lines[TERM_ROWS][TERM_COLS + 1];
static char term_input[TERM_COLS + 1];
static int  term_input_len;

static void term_scroll(void)
{
    for (int i = 0; i < TERM_ROWS - 1; i++)
        memcpy(term_lines[i], term_lines[i + 1], sizeof(term_lines[0]));
    memset(term_lines[TERM_ROWS - 1], 0, sizeof(term_lines[0]));
}

static void term_print(const char *s)
{
    term_scroll();
    strncpy(term_lines[TERM_ROWS - 1], s, TERM_COLS);
    term_lines[TERM_ROWS - 1][TERM_COLS] = '\0';
}

static void term_run_command(const char *cmd)
{
    if (strcmp(cmd, "help") == 0) {
        term_print("help version date");
        term_print("uptime clear exit");
    } else if (strcmp(cmd, "version") == 0) {
        term_print(LOS_NAME " " LOS_RELEASE);
    } else if (strcmp(cmd, "date") == 0) {
        rtc_time_t t;
        rtc_read(&t);
        char line[TERM_COLS + 1];
        int n = 0;
        line[n++] = (char)('0' + (t.day / 10) % 10);
        line[n++] = (char)('0' + t.day % 10);
        line[n++] = '/';
        line[n++] = (char)('0' + (t.month / 10) % 10);
        line[n++] = (char)('0' + t.month % 10);
        line[n++] = '/';
        int y = t.year;
        line[n++] = (char)('0' + (y / 1000) % 10);
        line[n++] = (char)('0' + (y / 100) % 10);
        line[n++] = (char)('0' + (y / 10) % 10);
        line[n++] = (char)('0' + y % 10);
        line[n] = '\0';
        term_print(line);
    } else if (strcmp(cmd, "uptime") == 0) {
        uint32_t s = (uint32_t)timer_uptime_ms() / 1000;
        char line[TERM_COLS + 1];
        int h = (int)(s / 3600), m = (int)((s / 60) % 60), sec = (int)(s % 60);
        int n = 0;
        line[n++] = (char)('0' + (h / 10) % 10);
        line[n++] = (char)('0' + h % 10);
        line[n++] = ':';
        line[n++] = (char)('0' + (m / 10) % 10);
        line[n++] = (char)('0' + m % 10);
        line[n++] = ':';
        line[n++] = (char)('0' + (sec / 10) % 10);
        line[n++] = (char)('0' + sec % 10);
        line[n] = '\0';
        term_print(line);
    } else if (strcmp(cmd, "clear") == 0) {
        for (int i = 0; i < TERM_ROWS; i++)
            memset(term_lines[i], 0, sizeof(term_lines[0]));
    } else if (strcmp(cmd, "exit") == 0) {
        windows[APP_TERMINAL].open = false;
    } else if (cmd[0] != '\0') {
        char line[TERM_COLS + 1];
        line[0] = '?';
        line[1] = ' ';
        strncpy(line + 2, cmd, TERM_COLS - 2);
        line[TERM_COLS] = '\0';
        term_print(line);
    }
}

static void term_feed_key(int key)
{
    if (key == '\n' || key == '\r') {
        term_run_command(term_input);
        term_input_len = 0;
        term_input[0] = '\0';
    } else if (key == '\b' || key == 127) {
        if (term_input_len > 0)
            term_input[--term_input_len] = '\0';
    } else if (key >= 32 && key < 127 && term_input_len < TERM_COLS - 2) {
        term_input[term_input_len++] = (char)key;
        term_input[term_input_len] = '\0';
    }
}

/* --- paint app ----------------------------------------------------------- */

static uint8_t paint_canvas[120][70];   /* w,h of the drawable area */
static bool paint_initialised;

/* --- drawing helpers ------------------------------------------------------ */

static void draw_cursor(int x, int y)
{
    static const char *shape[7] = {
        "X",
        "XX",
        "XXX",
        "XXXX",
        "XXX",
        "X X",
        "   X",
    };
    for (int row = 0; row < 7; row++) {
        const char *line = shape[row];
        for (int col = 0; line[col]; col++)
            if (line[col] == 'X')
                gfx_putpixel(x + col, y + row, GC_CURSOR);
    }
}

static void draw_window(const window_t *w, bool active, int mx, int my, bool mdown)
{
    gfx_fill_rect(w->x + 3, w->y + 3, w->w, w->h, GC_SHADOW);
    gfx_fill_rect(w->x, w->y, w->w, w->h, GC_WIN_BG);
    gfx_draw_rect(w->x, w->y, w->w, w->h, GC_WIN_BORDER);

    uint8_t title_bg = active ? GC_TITLE_ACTIVE : GC_TITLE_INACTIVE;
    gfx_fill_rect(w->x + 1, w->y + 1, w->w - 2, 10, title_bg);
    gfx_draw_text(w->x + 4, w->y + 2, w->title, GC_TITLE_TEXT);

    int cx = w->x + w->w - 9, cy = w->y + 2;
    gfx_fill_rect(cx, cy, 7, 7, GC_CLOSE);
    gfx_draw_line(cx, cy, cx + 6, cy + 6, GC_WHITE);
    gfx_draw_line(cx + 6, cy, cx, cy + 6, GC_WHITE);

    int cxo = w->x, cyo = w->y + 11, cw = w->w, ch = w->h - 12;

    switch (w->kind) {
    case APP_TERMINAL:
        for (int i = 0; i < TERM_ROWS; i++)
            if (term_lines[i][0])
                gfx_draw_text(cxo + 2, cyo + i * 8, term_lines[i], GC_TEXT);
        gfx_draw_text(cxo + 2, cyo + TERM_ROWS * 8, term_input, GC_TITLE_ACTIVE);
        break;
    case APP_INFO: {
        char line[40];
        int row = 0;
        gfx_draw_text(cxo + 3, cyo + 8 * row++, LOS_NAME " " LOS_RELEASE, GC_TEXT);
        gfx_draw_text(cxo + 3, cyo + 8 * row++, "arch " LOS_ARCH, GC_TEXT);

        uint32_t s = (uint32_t)timer_uptime_ms() / 1000;
        int h = (int)(s / 3600), m = (int)((s / 60) % 60), sec = (int)(s % 60);
        line[0] = 'u'; line[1] = 'p'; line[2] = ' ';
        line[3] = (char)('0' + (h / 10) % 10); line[4] = (char)('0' + h % 10);
        line[5] = ':';
        line[6] = (char)('0' + (m / 10) % 10); line[7] = (char)('0' + m % 10);
        line[8] = ':';
        line[9] = (char)('0' + (sec / 10) % 10); line[10] = (char)('0' + sec % 10);
        line[11] = '\0';
        gfx_draw_text(cxo + 3, cyo + 8 * row++, line, GC_TEXT);

        size_t used_kb = mem_heap_used() / 1024, total_kb = mem_heap_size() / 1024;
        int n = 0;
        line[n++] = 'h'; line[n++] = 'e'; line[n++] = 'a'; line[n++] = 'p'; line[n++] = ' ';
        char tmp[12]; int t = 0;
        size_t v = used_kb;
        if (v == 0) tmp[t++] = '0';
        while (v > 0 && t < 10) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
        while (t > 0) line[n++] = tmp[--t];
        line[n++] = '/';
        v = total_kb;
        t = 0;
        if (v == 0) tmp[t++] = '0';
        while (v > 0 && t < 10) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
        while (t > 0) line[n++] = tmp[--t];
        line[n++] = 'K'; line[n] = '\0';
        gfx_draw_text(cxo + 3, cyo + 8 * row++, line, GC_TEXT);
        gfx_draw_text(cxo + 3, cyo + 8 * row++,
                       mouse_present() ? "mouse: present" : "mouse: none", GC_TEXT);
        break;
    }
    case APP_PAINT: {
        if (!paint_initialised) {
            memset(paint_canvas, GC_PAINT_BG, sizeof(paint_canvas));
            paint_initialised = true;
        }
        int pw = cw - 4 < 120 ? cw - 4 : 120;
        int ph = ch - 4 < 70 ? ch - 4 : 70;
        if (pw > 120) pw = 120;
        if (ph > 70) ph = 70;

        if (mdown && mx >= cxo + 2 && mx < cxo + 2 + pw &&
            my >= cyo + 2 && my < cyo + 2 + ph) {
            paint_canvas[mx - cxo - 2][my - cyo - 2] = GC_BLACK;
        }
        for (int py = 0; py < ph; py++)
            for (int px = 0; px < pw; px++)
                gfx_putpixel(cxo + 2 + px, cyo + 2 + py, paint_canvas[px][py]);
        gfx_draw_rect(cxo + 1, cyo + 1, pw + 2, ph + 2, GC_WIN_BORDER);
        break;
    }
    default:
        break;
    }
}

static void bring_to_front(int idx)
{
    int pos = -1;
    for (int i = 0; i < APP_COUNT; i++)
        if (zorder[i] == idx) { pos = i; break; }
    if (pos < 0)
        return;
    for (int i = pos; i < APP_COUNT - 1; i++)
        zorder[i] = zorder[i + 1];
    zorder[APP_COUNT - 1] = idx;
}

static bool point_in(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

void gui_run(void)
{
    gfx_enter_mode13h();
    mouse_set_bounds(SCREEN_W, SCREEN_H);
    mouse_set_position(SCREEN_W / 2, SCREEN_H / 2);

    running = true;
    bool dragging = false;
    int drag_win = -1, drag_dx = 0, drag_dy = 0;
    bool prev_left = false;

    static const struct { const char *label; uint8_t color; int kind; } icons[] = {
        { "Term", GC_ICON_TERM,  APP_TERMINAL },
        { "Info", GC_ICON_INFO,  APP_INFO },
        { "Paint", GC_ICON_PAINT, APP_PAINT },
        { "Off",  GC_ICON_POWER, -1 },
    };
    const int n_icons = (int)(sizeof(icons) / sizeof(icons[0]));

    while (running) {
        int mx, my; bool left, right;
        mouse_get_state(&mx, &my, &left, &right);
        (void)right;

        int key = keyboard_poll();
        if (key == 27) /* Esc */
            running = false;
        else if (key && windows[APP_TERMINAL].open && zorder[APP_COUNT - 1] == APP_TERMINAL)
            term_feed_key(key);

        bool click = left && !prev_left;

        /* desktop icons */
        for (int i = 0; i < n_icons; i++) {
            int ix = 8, iy = 8 + i * 34;
            if (click && point_in(mx, my, ix, iy, 28, 28)) {
                if (icons[i].kind < 0) {
                    /* power off: same ACPI knock the shell's "shutdown" uses */
                    outw(0x604, 0x2000);
                    outw(0xB004, 0x2000);
                    outw(0x4004, 0x3400);
                    cli();
                    for (;;) hlt();
                } else {
                    windows[icons[i].kind].open = true;
                    bring_to_front(icons[i].kind);
                }
            }
        }

        /* window hit-testing, topmost first */
        if (click) {
            for (int i = APP_COUNT - 1; i >= 0; i--) {
                int idx = zorder[i];
                window_t *w = &windows[idx];
                if (!w->open)
                    continue;
                if (point_in(mx, my, w->x + w->w - 9, w->y + 2, 7, 7)) {
                    w->open = false;
                    break;
                }
                if (point_in(mx, my, w->x, w->y, w->w, 11)) {
                    bring_to_front(idx);
                    dragging = true;
                    drag_win = idx;
                    drag_dx = mx - w->x;
                    drag_dy = my - w->y;
                    break;
                }
                if (point_in(mx, my, w->x, w->y, w->w, w->h)) {
                    bring_to_front(idx);
                    break;
                }
            }
        }
        if (!left) {
            dragging = false;
            drag_win = -1;
        }
        if (dragging && drag_win >= 0) {
            window_t *w = &windows[drag_win];
            w->x = mx - drag_dx;
            w->y = my - drag_dy;
            if (w->x < 0) w->x = 0;
            if (w->y < 0) w->y = 0;
            if (w->x + w->w > SCREEN_W) w->x = SCREEN_W - w->w;
            if (w->y + w->h > SCREEN_H - TASKBAR_H) w->y = SCREEN_H - TASKBAR_H - w->h;
        }

        /* taskbar "Shell" button */
        if (click && point_in(mx, my, 0, SCREEN_H - TASKBAR_H, 40, TASKBAR_H))
            running = false;

        prev_left = left;

        /* --- redraw --- */
        gfx_clear(GC_DESKTOP);
        gfx_fill_rect(0, SCREEN_H - 40, SCREEN_W, 40, GC_DESKTOP_DARK);

        for (int i = 0; i < n_icons; i++) {
            int ix = 8, iy = 8 + i * 34;
            gfx_fill_rect(ix, iy, 28, 28, icons[i].color);
            gfx_draw_rect(ix, iy, 28, 28, GC_WIN_BORDER);
            gfx_draw_text(ix + 2, iy + 10, icons[i].label[0] == 'O' ? "PWR" :
                          (icons[i].label[0] == 'T' ? "TRM" :
                          (icons[i].label[0] == 'I' ? "INF" : "PNT")), GC_WHITE);
        }

        for (int i = 0; i < APP_COUNT; i++) {
            int idx = zorder[i];
            if (windows[idx].open)
                draw_window(&windows[idx], i == APP_COUNT - 1, mx, my, left);
        }

        gfx_fill_rect(0, SCREEN_H - TASKBAR_H, SCREEN_W, TASKBAR_H, GC_TASKBAR);
        gfx_fill_rect(1, SCREEN_H - TASKBAR_H + 1, 38, TASKBAR_H - 2, GC_TASKBAR_HI);
        gfx_draw_text(4, SCREEN_H - TASKBAR_H + 2, "Shell", GC_WHITE);

        int bx = 44;
        for (int i = 0; i < APP_COUNT; i++) {
            if (!windows[i].open)
                continue;
            bool front = zorder[APP_COUNT - 1] == i;
            gfx_fill_rect(bx, SCREEN_H - TASKBAR_H + 1, 56, TASKBAR_H - 2,
                          front ? GC_TASKBAR_HI : GC_TASKBAR);
            gfx_draw_text(bx + 2, SCREEN_H - TASKBAR_H + 2, windows[i].title, GC_WHITE);
            bx += 58;
        }

        rtc_time_t t;
        rtc_read(&t);
        char clock_str[9];
        clock_str[0] = (char)('0' + (t.hour / 10) % 10);
        clock_str[1] = (char)('0' + t.hour % 10);
        clock_str[2] = ':';
        clock_str[3] = (char)('0' + (t.minute / 10) % 10);
        clock_str[4] = (char)('0' + t.minute % 10);
        clock_str[5] = ':';
        clock_str[6] = (char)('0' + (t.second / 10) % 10);
        clock_str[7] = (char)('0' + t.second % 10);
        clock_str[8] = '\0';
        gfx_draw_text(SCREEN_W - gfx_text_width(clock_str) - 4,
                      SCREEN_H - TASKBAR_H + 2, clock_str, GC_WHITE);

        draw_cursor(mx, my);
        gfx_blit();
        sleep_ms(16);
    }

    gfx_leave_mode13h();
}
