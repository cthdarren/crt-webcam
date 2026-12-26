#include "image.h"
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int image_load(Image *im, const char *path)
{
    memset(im, 0, sizeof *im);
    png_image p;
    memset(&p, 0, sizeof p);
    p.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&p, path)) goto fail;
    if ((uint64_t)p.width * p.height > 32u << 20) {
        fprintf(stderr, "%s: image too large (%ux%u)\n", path, p.width, p.height);
        png_image_free(&p);
        return -1;
    }
    p.format = PNG_FORMAT_RGBA;
    im->px = malloc(PNG_IMAGE_SIZE(p));
    if (!im->px) {
        fprintf(stderr, "%s: not enough memory\n", path);
        png_image_free(&p);
        return -1;
    }
    if (!png_image_finish_read(&p, NULL, im->px, 0, NULL)) goto fail;
    im->w = p.width;
    im->h = p.height;
    return 0;
fail:
    fprintf(stderr, "%s: %s\n", path, p.message);
    png_image_free(&p);
    image_free(im);
    return -1;
}

int image_fit(Image *im, int max_w, int max_h)
{
    int w = max_w, h = (int64_t)im->h * max_w / im->w;
    if (h > max_h) { h = max_h; w = (int64_t)im->w * max_h / im->h; }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    uint8_t *out = malloc((size_t)w * h * 4);
    if (!out) { fprintf(stderr, "Not enough memory for overlay\n"); return -1; }

    /* Average every source pixel under each new one, weighted by alpha so the
     * hidden colour of transparent pixels doesn't leak into the edges. */
    for (int y = 0; y < h; y++) {
        int y0 = (int64_t)y * im->h / h, y1 = (int64_t)(y + 1) * im->h / h;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < w; x++) {
            int x0 = (int64_t)x * im->w / w, x1 = (int64_t)(x + 1) * im->w / w;
            if (x1 <= x0) x1 = x0 + 1;
            uint64_t c[3] = {0}, a = 0, n = (uint64_t)(x1 - x0) * (y1 - y0);
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++) {
                    const uint8_t *s = im->px + ((size_t)j * im->w + i) * 4;
                    for (int k = 0; k < 3; k++) c[k] += s[k] * s[3];
                    a += s[3];
                }
            uint8_t *o = out + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 3; k++) o[k] = a ? (c[k] + a / 2) / a : 0;
            o[3] = (a + n / 2) / n;
        }
    }
    free(im->px);
    *im = (Image){ w, h, out };
    return 0;
}

void image_free(Image *im)
{
    free(im->px);
    memset(im, 0, sizeof *im);
}
