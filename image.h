/* PNG loading and scaling for overlays. Pixels are RGBA bytes, alpha not premultiplied. */
#ifndef IMAGE_H
#define IMAGE_H
#include <stdint.h>

typedef struct { int w, h; uint8_t *px; } Image;

/* Returns 0 on success, prints errors itself. */
int image_load(Image *im, const char *path);
/* Scale to the largest size that fits max_w x max_h, keeping the shape. */
int image_fit(Image *im, int max_w, int max_h);
void image_free(Image *im);
#endif
