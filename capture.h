/* V4L2 webcam capture. Always hands out YUYV, whatever the camera speaks. */
#ifndef CAPTURE_H
#define CAPTURE_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int fd, w, h, stride, mjpeg;
    struct { uint8_t *p; size_t len; } buf[4];
    int nbuf, held;         /* held: buffer currently lent to the caller, or -1 */
    void *tj;               /* MJPEG decoder state */
    uint8_t *yuyv, *planes;
} Capture;

void cap_list(void);
/* dev NULL = pick automatically. Returns 0 on success, prints errors itself. */
int cap_open(Capture *c, const char *dev, int w, int h);
/* Newest frame, valid until the next call. NULL if none within timeout_ms;
 * *lost is set if the camera has gone away. */
const uint8_t *cap_frame(Capture *c, int timeout_ms, int *lost);
void cap_close(Capture *c);
#endif
