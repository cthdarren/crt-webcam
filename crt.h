/* CRT effect: YUYV frame in, warped XRGB8888 image out. Integer-only per frame. */
#ifndef CRT_H
#define CRT_H
#include <pthread.h>
#include <stdint.h>

#define CRT_MAX_THREADS 4

enum { FX_NOISE = 1, FX_SCANLINES = 2, FX_JITTER = 4 };

/* Everything adjustable. Ranges and defaults are in crt_params[]. */
enum { P_CURVE, P_VIGNETTE, P_CORNERS, P_BRIGHTNESS, P_NOISE, P_SCANLINES,
       P_SCAN_SIZE, P_JITTER, P_TEAR_RATE, P_TEAR_SIZE, P_COUNT };

typedef struct {
    const char *flag, *label, *help;
    float min, max, step, def;
} CrtParam;
extern const CrtParam crt_params[P_COUNT];

typedef struct Crt Crt;
struct Crt {
    float p[P_COUNT];
    int sw, sh;             /* source size */
    int ow, oh;             /* output size */
    int margin;             /* black pixels each side of a line, room for jitter */
    int bw;                 /* line width of sig, including both margins */
    int scan;               /* output rows per scanline */
    uint32_t *sig;          /* decoded picture, before the tube bends it */
    uint32_t *lut;          /* per output pixel: sig index << 8 | brightness */
    int8_t *noise;
    uint32_t rng;
    int glitch_left, glitch_y, glitch_amp;
    struct { int left; const int8_t *noise; } *line;    /* this frame's per-line randomness */

    /* Optional overlay in YUYV layout: out = in * keep / 256 + add */
    uint8_t *keep, *add;
    struct { int from, to; } *span;     /* bytes of each row it touches */

    /* The frame being drawn, for the worker threads */
    const uint8_t *src;
    uint32_t *dst;
    int stride, pitch, full_range;
    unsigned fx;

    int threads;            /* including the caller's */
    pthread_t tid[CRT_MAX_THREADS];
    pthread_barrier_t gate;
    void (*job)(Crt *c, int y0, int y1);
    int rows;
};

/* Starts with default parameters. threads 0 = one per core, up to CRT_MAX_THREADS.
 * The Crt must not be moved afterwards. Returns 0 on success. */
int crt_init(Crt *c, int sw, int sh, int ow, int oh, int threads);
/* Change parameters at any time; only recomputes the tables that need it. */
void crt_set(Crt *c, const float p[P_COUNT]);
/* full_range: 1 for JPEG-style 0-255 luma, 0 for ordinary 16-235 video. */
void crt_render(Crt *c, const uint8_t *yuyv, int stride, int full_range,
                uint32_t *dst, int pitch, unsigned fx);
/* The centred 4:3 part of the source that ends up on screen. */
void crt_visible(const Crt *c, int *w, int *h);
/* Blend an RGBA image, centred, into every frame before the effects. It must fit in
 * the visible part. full_range as for crt_render(). Returns 0 on success. */
int crt_set_overlay(Crt *c, const uint8_t *rgba, int w, int h, int full_range);
void crt_free(Crt *c);
#endif
