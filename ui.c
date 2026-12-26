#include "ui.h"
#include "crt.h"
#include <math.h>
#include <stdio.h>

enum { TOP = 52, ROW = 54, X0 = 20, TRACK = UI_W - 2 * X0 };
#define BG     0xFF16181Cu
#define TEXT   0xFFD8DCE2u
#define DIM    0xFF7C838Eu
#define GROOVE 0xFF343A44u
#define ACCENT 0xFF4FD08Au

/* 5x7 pixel font, ' ' to 'Z'. One byte per column, lowest bit at the top. */
static const uint8_t font[][5] = {
    {0,0,0,0,0},{0,0,0x5F,0,0},{0,7,0,7,0},{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},
    {0x23,0x13,8,0x64,0x62},{0x36,0x49,0x56,0x20,0x50},{0,8,7,3,0},{0,0x1C,0x22,0x41,0},
    {0,0x41,0x22,0x1C,0},{0x2A,0x1C,0x7F,0x1C,0x2A},{8,8,0x3E,8,8},{0,0x80,0x70,0x30,0},
    {8,8,8,8,8},{0,0,0x60,0x60,0},{0x20,0x10,8,4,2},
    {0x3E,0x51,0x49,0x45,0x3E},{0,0x42,0x7F,0x40,0},{0x72,0x49,0x49,0x49,0x46},
    {0x21,0x41,0x49,0x4D,0x33},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x31},{0x41,0x21,0x11,9,7},{0x36,0x49,0x49,0x49,0x36},
    {0x46,0x49,0x49,0x29,0x1E},{0,0,0x14,0,0},{0,0x40,0x34,0,0},{0,8,0x14,0x22,0x41},
    {0x14,0x14,0x14,0x14,0x14},{0,0x41,0x22,0x14,8},{2,1,0x59,9,6},{0x3E,0x41,0x5D,0x59,0x4E},
    {0x7C,0x12,0x11,0x12,0x7C},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x41,0x3E},{0x7F,0x49,0x49,0x49,0x41},{0x7F,9,9,9,1},
    {0x3E,0x41,0x41,0x51,0x73},{0x7F,8,8,8,0x7F},{0,0x41,0x7F,0x41,0},{0x20,0x40,0x41,0x3F,1},
    {0x7F,8,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},{0x7F,2,0x1C,2,0x7F},
    {0x7F,4,8,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},{0x7F,9,9,9,6},{0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,9,0x19,0x29,0x46},{0x26,0x49,0x49,0x49,0x32},{3,1,0x7F,1,3},
    {0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,8,0x14,0x63},{3,4,0x78,4,3},{0x61,0x59,0x49,0x4D,0x43},
};

typedef struct { uint32_t *px; int pitch; } Canvas;

static void rect(Canvas c, int x, int y, int w, int h, uint32_t col)
{
    for (int j = y; j < y + h; j++) {
        uint32_t *row = (uint32_t *)((uint8_t *)c.px + j * c.pitch);
        for (int i = x; i < x + w; i++) row[i] = col;
    }
}

/* Double size, 12 units per character */
static void text(Canvas c, int x, int y, const char *s, uint32_t col)
{
    for (; *s; s++, x += 12) {
        if (*s < ' ' || *s > 'Z') continue;
        for (int i = 0; i < 5; i++)
            for (int j = 0; j < 8; j++)
                if (font[*s - ' '][i] >> j & 1) rect(c, x + 2 * i, y + 2 * j, 2, 2, col);
    }
}

static void set_value(float *p, int i, float v)
{
    const CrtParam *q = &crt_params[i];
    v = q->min + roundf((v - q->min) / q->step) * q->step;
    p[i] = v < q->min ? q->min : v > q->max ? q->max : v;
}

static void drag_to(const Ui *ui, float *p, int mx)
{
    const CrtParam *q = &crt_params[ui->sel];
    set_value(p, ui->sel, q->min + (mx - VIDEO_W - X0) / (float)TRACK * (q->max - q->min));
}

int ui_event(Ui *ui, const SDL_Event *e, float *p)
{
    switch (e->type) {
    case SDL_MOUSEBUTTONDOWN: {
        int y = e->button.y - TOP;
        if (e->button.button != SDL_BUTTON_LEFT || e->button.x < VIDEO_W || y < 0 || y >= P_COUNT * ROW)
            return 0;
        ui->sel = y / ROW;
        ui->dragging = 1;
        drag_to(ui, p, e->button.x);
        return 1;
    }
    case SDL_MOUSEBUTTONUP:
        if (e->button.button == SDL_BUTTON_LEFT) ui->dragging = 0;
        return 0;
    case SDL_MOUSEMOTION:
        if (!ui->dragging) return 0;
        drag_to(ui, p, e->motion.x);
        return 1;
    case SDL_KEYDOWN:
        switch (e->key.keysym.sym) {
        case SDLK_UP:    ui->sel = (ui->sel + P_COUNT - 1) % P_COUNT; return 1;
        case SDLK_DOWN:  ui->sel = (ui->sel + 1) % P_COUNT; return 1;
        case SDLK_LEFT:  set_value(p, ui->sel, p[ui->sel] - crt_params[ui->sel].step); return 1;
        case SDLK_RIGHT: set_value(p, ui->sel, p[ui->sel] + crt_params[ui->sel].step); return 1;
        case SDLK_r:
            for (int i = 0; i < P_COUNT; i++) p[i] = crt_params[i].def;
            return 1;
        }
    }
    return 0;
}

void ui_draw(const Ui *ui, uint32_t *px, int pitch, const float *p, unsigned fx)
{
    static const unsigned group[P_COUNT] = {
        [P_NOISE] = FX_NOISE, [P_SCANLINES] = FX_SCANLINES, [P_SCAN_SIZE] = FX_SCANLINES,
        [P_JITTER] = FX_JITTER, [P_TEAR_RATE] = FX_JITTER, [P_TEAR_SIZE] = FX_JITTER,
    };
    Canvas c = { px, pitch };
    rect(c, 0, 0, UI_W, UI_H, BG);
    text(c, X0, 18, "CRT DEMO MODE", ACCENT);
    for (int i = 0; i < P_COUNT; i++) {
        const CrtParam *q = &crt_params[i];
        int y = TOP + i * ROW, off = group[i] && !(fx & group[i]);
        int len = lroundf((p[i] - q->min) / (q->max - q->min) * TRACK);
        uint32_t col = off ? DIM : i == ui->sel ? ACCENT : TEXT;
        char val[16];
        int n = off ? snprintf(val, sizeof val, "OFF") : snprintf(val, sizeof val, "%.4g", p[i]);
        text(c, X0, y + 8, q->label, col);
        text(c, UI_W - X0 - 12 * n + 2, y + 8, val, col);
        rect(c, X0, y + 34, TRACK, 4, GROOVE);
        rect(c, X0, y + 34, len, 4, off ? DIM : ACCENT);
        rect(c, X0 + len - 4, y + 28, 8, 16, col);
    }
    static const char *const help[] = {
        "MOUSE OR ARROW KEYS", "TAB: HIDE/SHOW PANEL", "N/S/J: EFFECT ON/OFF", "R: RESET  F: FULL", "Q: QUIT + GET COMMAND" };
    for (int i = 0; i < 5; i++) text(c, X0, TOP + P_COUNT * ROW + 12 + i * 22, help[i], DIM);
}
