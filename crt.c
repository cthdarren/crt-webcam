/* Two passes, like the real thing:
 *   1. signal: YUV -> RGB line by line, adding noise and horizontal jitter
 *   2. tube:   table lookup for curvature + vignette, then scanlines
 * All trigonometry and floating point happens once, in crt_init(). */
#include "crt.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NOISE_LEN 16384         /* power of two, small enough for a 32K L1 */
#define NOISE_MAX 60            /* luma swing at noise = 1; twice this must fit int8 */

/* Jitter and tear sizes are in pixels of a 640-wide picture, and scan-size in rows
 * of a 480-high one, so settings look the same at any resolution. */
const CrtParam crt_params[P_COUNT] = {
    [P_CURVE]      = { "curve",      "CURVATURE",    "screen curvature",            0,    0.5, 0.01, 0.1  },
    [P_VIGNETTE]   = { "vignette",   "VIGNETTE",     "darkening towards the edges", 0,    1,   0.05, 0.45 },
    [P_CORNERS]    = { "corners",    "CORNERS",      "corner roundness",            0,    0.5, 0.01, 0.1  },
    [P_BRIGHTNESS] = { "brightness", "BRIGHTNESS",   "picture brightness",          0.5,  2,   0.05, 1    },
    [P_NOISE]      = { "noise",      "NOISE",        "noise strength",              0,    1,   0.01, 0.37 },
    [P_SCANLINES]  = { "scanlines",  "SCANLINES",    "scanline darkness",           0,    1,   0.01, 0.47 },
    [P_SCAN_SIZE]  = { "scan-size",  "SCANLINE SIZE","scanline spacing in rows",    2,    12,  1,    2    },
    [P_JITTER]     = { "jitter",     "JITTER",       "line shake in pixels",        0,    10,  1,    1    },
    [P_TEAR_RATE]  = { "tear-rate",  "TEARS/MINUTE", "sync tears per minute",       0,    120, 1,    24   },
    [P_TEAR_SIZE]  = { "tear-size",  "TEAR SIZE",    "largest tear in pixels",      0,    32,  1,    24   },
};

static uint32_t rnd(Crt *c)
{
    uint32_t x = c->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return c->rng = x;
}

/* --- Worker threads: every job is a range of rows, split evenly --- */

typedef struct { Crt *c; int id; } Worker;

static void do_share(Crt *c, int id)
{
    c->job(c, c->rows * id / c->threads, c->rows * (id + 1) / c->threads);
}

static void *worker(void *arg)
{
    Worker w = *(Worker *)arg;
    free(arg);
    for (;;) {
        pthread_barrier_wait(&w.c->gate);       /* wait for a job */
        if (!w.c->job) return NULL;
        do_share(w.c, w.id);
        pthread_barrier_wait(&w.c->gate);       /* report it done */
    }
}

static void run(Crt *c, void (*job)(Crt *, int, int), int rows)
{
    c->job = job;
    c->rows = rows;
    if (c->threads > 1) pthread_barrier_wait(&c->gate);
    do_share(c, 0);
    if (c->threads > 1) pthread_barrier_wait(&c->gate);
}

static void start_threads(Crt *c, int want)
{
    c->threads = 1;
    if (want <= 0) want = sysconf(_SC_NPROCESSORS_ONLN);
    if (want > CRT_MAX_THREADS) want = CRT_MAX_THREADS;
    if (want < 2 || pthread_barrier_init(&c->gate, NULL, want)) return;
    for (int i = 1; i < want; i++) {
        Worker *w = malloc(sizeof *w);
        if (w) *w = (Worker){ c, i };
        if (!w || pthread_create(&c->tid[i], NULL, worker, w)) {
            /* Those already started wait on a gate that never opens; harmless,
             * and we carry on with a single thread. */
            free(w);
            return;
        }
    }
    c->threads = want;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void build_lut(Crt *c, int y0, int y1)
{
    const float curve = c->p[P_CURVE], vignette = c->p[P_VIGNETTE], fade = 0.012f;
    const float corner = c->p[P_CORNERS] > fade ? c->p[P_CORNERS] : fade;
    /* Centre-crop the source to 4:3 so widescreen cameras aren't squashed. */
    float cw = c->sw, ch = c->sh;
    if (cw * 3 > ch * 4) cw = ch * 4 / 3; else ch = cw * 3 / 4;
    float left = (c->sw - cw) / 2, top = (c->sh - ch) / 2;

    for (int y = y0; y < y1; y++) {
        float v = (2 * y + 1) / (float)c->oh - 1;
        float ku = 1 + curve * v * v;
        for (int x = 0; x < c->ow; x++) {
            float u = (2 * x + 1) / (float)c->ow - 1;
            float su = u * ku;
            float sv = v * (1 + curve * 1.3f * u * u);
            float dx = fmaxf(fabsf(su) - (1 - corner), 0);
            float dy = fmaxf(fabsf(sv) - (1 - corner), 0);
            float d = dx > 0 && dy > 0 ? sqrtf(dx * dx + dy * dy) : dx + dy;
            uint32_t e = 0;
            if (d < corner) {
                float edge = fminf((corner - d) / fade, 1);
                float r2 = (su * su + sv * sv) / 2;
                int shade = 255 * edge * fmaxf(1 - vignette * r2 * r2, 0);
                int sx = clampf(left + (su + 1) / 2 * cw, 0, c->sw - 1);
                int sy = clampf(top + (sv + 1) / 2 * ch, 0, c->sh - 1);
                e = (uint32_t)(sy * c->bw + c->margin + sx) << 8 | shade;
            }
            c->lut[y * c->ow + x] = e;
        }
    }
}

void crt_visible(const Crt *c, int *w, int *h)
{
    *w = c->sw; *h = c->sh;
    if (c->sw * 3 > c->sh * 4) *w = c->sh * 4 / 3; else *h = c->sw * 3 / 4;
}

int crt_set_overlay(Crt *c, const uint8_t *rgba, int w, int h, int full_range)
{
    size_t row = c->sw * 2;
    int x0 = (c->sw - w) / 2, y0 = (c->sh - h) / 2;
    if (x0 < 0 || y0 < 0) return -1;
    c->keep = malloc(row * c->sh);
    c->add = calloc(row, c->sh);
    c->span = calloc(c->sh, sizeof *c->span);
    if (!c->keep || !c->add || !c->span) return -1;     /* crt_free() tidies up */
    memset(c->keep, 255, row * c->sh);

    const float ys = full_range ? 1 : 219 / 255.0f, cs = full_range ? 1 : 224 / 255.0f;
    const float yo = full_range ? 0 : 16;
    for (int y = 0; y < h; y++) {
        uint8_t *keep = c->keep + (y0 + y) * row, *add = c->add + (y0 + y) * row;
        int from = row, to = 0;
        /* Chroma is shared by two pixels, so work in camera pixel pairs. */
        for (int px = x0 & ~1; px < x0 + w; px += 2) {
            float alpha = 0, u = 0, v = 0;
            for (int i = 0; i < 2; i++) {
                int x = px + i - x0;
                if (x < 0 || x >= w) continue;
                const uint8_t *s = rgba + ((size_t)y * w + x) * 4;
                float a = s[3] / 255.0f, r = s[0], g = s[1], b = s[2];
                float luma = 0.299f * r + 0.587f * g + 0.114f * b;
                keep[2 * (px + i)] = 255 - s[3];
                add[2 * (px + i)] = lroundf((yo + ys * luma) * a);
                alpha += a / 2;
                u += (128 + cs * 0.564f * (b - luma)) * a / 2;
                v += (128 + cs * 0.713f * (r - luma)) * a / 2;
            }
            if (alpha == 0) continue;
            int left = 255 - lroundf(alpha * 255);
            keep[2 * px + 1] = keep[2 * px + 3] = left;
            add[2 * px + 1] = clampf(u + 0.5f, 0, 255 - left);
            add[2 * px + 3] = clampf(v + 0.5f, 0, 255 - left);
            if (2 * px < from) from = 2 * px;
            to = 2 * px + 4;
        }
        c->span[y0 + y].from = from < to ? from : 0;
        c->span[y0 + y].to = to;
    }
    return 0;
}

static void blend_line(uint8_t *restrict d, const uint8_t *restrict keep,
                       const uint8_t *restrict add, int n)
{
    /* +255 makes keep = 255 leave the picture exactly as it was */
    for (int i = 0; i < n; i++) d[i] = ((d[i] * keep[i] + 255) >> 8) + add[i];
}

static void build_noise(Crt *c)
{
    /* Sum of two uniforms: mostly faint grain with the odd bright speck. */
    int amp = lroundf(c->p[P_NOISE] * NOISE_MAX), span = 2 * amp + 1;
    for (int i = 0; i < NOISE_LEN + c->sw; i++) {
        int a = rnd(c) >> 16, b = rnd(c) >> 16;
        c->noise[i] = a % span + b % span - 2 * amp;
    }
}

int crt_init(Crt *c, int sw, int sh, int ow, int oh, int threads)
{
    memset(c, 0, sizeof *c);
    c->sw = sw & ~1; c->sh = sh; c->ow = ow; c->oh = oh;
    c->margin = c->sw * 48 / 640;       /* largest jitter + tear is 47 */
    c->bw = c->sw + 2 * c->margin;
    if ((int64_t)c->bw * sh >= 1 << 24) return -1;  /* must fit the LUT */
    c->rng = 0x9E3779B9;
    c->sig = calloc((size_t)c->bw * sh, 4);
    c->lut = malloc((size_t)ow * oh * 4);
    c->noise = malloc(NOISE_LEN + c->sw);
    c->line = malloc(sh * sizeof *c->line);
    if (!c->sig || !c->lut || !c->noise || !c->line) { crt_free(c); return -1; }
    for (int i = 0; i < P_COUNT; i++) c->p[i] = crt_params[i].def;
    start_threads(c, threads);
    build_noise(c);
    run(c, build_lut, oh);
    return 0;
}

void crt_set(Crt *c, const float p[P_COUNT])
{
    int lut = p[P_CURVE] != c->p[P_CURVE] || p[P_VIGNETTE] != c->p[P_VIGNETTE] ||
              p[P_CORNERS] != c->p[P_CORNERS];
    int noise = p[P_NOISE] != c->p[P_NOISE];
    memcpy(c->p, p, sizeof c->p);
    if (noise) build_noise(c);
    if (lut) run(c, build_lut, c->oh);
}

void crt_free(Crt *c)
{
    if (c->threads > 1) {
        c->job = NULL;
        pthread_barrier_wait(&c->gate);
        for (int i = 1; i < c->threads; i++) pthread_join(c->tid[i], NULL);
        pthread_barrier_destroy(&c->gate);
    }
    free(c->sig); free(c->lut); free(c->noise); free(c->line);
    free(c->keep); free(c->add); free(c->span);
    memset(c, 0, sizeof *c);
}

static inline uint32_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static inline uint32_t pack(int l, int r, int g, int b)
{
    return clamp8((l + r) >> 8) << 16 | clamp8((l + g) >> 8) << 8 | clamp8((l + b) >> 8);
}

static void decode_line(uint32_t *restrict d, const uint8_t *restrict s,
                        const int8_t *restrict n, int pairs, int full, int bright)
{
    /* BT.601 in 8.8 fixed point */
    const int yo = full ? 0 : 16, ym = (full ? 256 : 298) * bright >> 8;
    const int rv = (full ? 359 : 409) * bright >> 8, gu = (full ? 88 : 100) * bright >> 8;
    const int gv = (full ? 183 : 208) * bright >> 8, bu = (full ? 454 : 516) * bright >> 8;
    for (int i = 0; i < pairs; i++) {
        int u = s[4*i+1] - 128, v = s[4*i+3] - 128;
        int r = rv * v, g = -gu * u - gv * v, b = bu * u;
        d[2*i]   = pack((s[4*i]   - yo + n[2*i])   * ym, r, g, b);
        d[2*i+1] = pack((s[4*i+2] - yo + n[2*i+1]) * ym, r, g, b);
    }
}

/* 640-wide units to source pixels, rounding away from zero */
static int scale(const Crt *c, int units)
{
    return (units * c->sw + (units < 0 ? -639 : 639)) / 640;
}

static int line_shift(Crt *c, int y, int wobble)
{
    int s = wobble, amp = c->p[P_JITTER];
    if (amp && (int)((rnd(c) >> 16) % 100) < 14 + 6 * amp) {
        int d = 1 + (rnd(c) >> 16) % amp;
        s += (rnd(c) >> 16 & 1) ? d : -d;
    }
    if (c->glitch_left) {               /* a band of lines losing sync */
        int half = c->sh / 12, dist = abs(y - c->glitch_y);
        if (dist < half) s += c->glitch_amp * (half - dist) / half;
    }
    s = scale(c, s);
    return s < -c->margin ? -c->margin : s > c->margin ? c->margin : s;
}

static void signal_rows(Crt *c, int y0, int y1)
{
    const int bright = lroundf(c->p[P_BRIGHTNESS] * 256);
    uint8_t mixed[c->sw * 2];
    for (int y = y0; y < y1; y++) {
        uint32_t *line = c->sig + y * c->bw;
        int left = c->line[y].left;
        const uint8_t *src = c->src + y * c->stride;
        if (c->span && c->span[y].to) {
            int from = c->span[y].from, at = y * c->sw * 2 + from;
            memcpy(mixed, src, c->sw * 2);      /* the camera's buffer isn't ours to edit */
            blend_line(mixed + from, c->keep + at, c->add + at, c->span[y].to - from);
            src = mixed;
        }
        memset(line, 0, left * 4);
        decode_line(line + left, src, c->line[y].noise, c->sw / 2,
                    c->full_range, bright);
        memset(line + left + c->sw, 0, (2 * c->margin - left) * 4);
    }
}

static void tube_rows(Crt *c, int y0, int y1)
{
    const int dim = lroundf((1 - c->p[P_SCANLINES]) * 256);
    int scan = (int)c->p[P_SCAN_SIZE] * c->oh / 480;
    if (scan < 2) scan = 2;
    for (int y = y0; y < y1; y++) {
        const uint32_t *restrict lut = c->lut + y * c->ow, *restrict sig = c->sig;
        uint32_t *restrict out = (uint32_t *)((uint8_t *)c->dst + y * c->pitch);
        uint32_t gain = (c->fx & FX_SCANLINES) && y % scan >= (scan + 1) / 2 ? dim : 256;
        for (int x = 0, w = c->ow; x < w; x++) {
            uint32_t e = lut[x], p = sig[e >> 8], s = (e & 255) * gain >> 8;
            out[x] = 0xFF000000u | ((p & 0xFF00FF) * s >> 8 & 0xFF00FF)
                                 | ((p & 0x00FF00) * s >> 8 & 0x00FF00);
        }
    }
}

void crt_render(Crt *c, const uint8_t *yuyv, int stride, int full_range,
                uint32_t *dst, int pitch, unsigned fx)
{
    static const int8_t silence[8192];
    int wobble = 0;

    if (fx & FX_JITTER) {
        if ((rnd(c) >> 16) % 8 == 0) wobble = ((int)c->p[P_JITTER] + 1) / 2;
        if (c->glitch_left) {
            c->glitch_left--;
            c->glitch_y += c->sh / 40;
        } else if ((rnd(c) >> 16) % 1800 < (uint32_t)c->p[P_TEAR_RATE]) {   /* at 30 fps */
            int size = c->p[P_TEAR_SIZE];
            c->glitch_left = 5 + (rnd(c) >> 16) % 12;
            c->glitch_y = (rnd(c) >> 16) % c->sh;
            c->glitch_amp = (int)((rnd(c) >> 16) % (2 * size + 1)) - size;
        }
    }
    /* All randomness is drawn here, so the picture doesn't depend on thread count. */
    for (int y = 0; y < c->sh; y++) {
        c->line[y].left = c->margin + ((fx & FX_JITTER) ? line_shift(c, y, wobble) : 0);
        c->line[y].noise = (fx & FX_NOISE) ? c->noise + (rnd(c) >> 8) % NOISE_LEN : silence;
    }

    c->src = yuyv; c->stride = stride; c->full_range = full_range;
    c->dst = dst; c->pitch = pitch; c->fx = fx;
    run(c, signal_rows, c->sh);
    run(c, tube_rows, c->oh);       /* needs the whole signal, so only after it */
}
