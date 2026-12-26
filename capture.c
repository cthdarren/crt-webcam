#include "capture.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#ifdef HAVE_TURBOJPEG
#include <turbojpeg.h>
#endif

#define MAX_DEV 64
enum { HAS_YUYV = 1, HAS_MJPEG = 2 };

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do r = ioctl(fd, req, arg); while (r < 0 && errno == EINTR);
    return r;
}

/* Which formats we can use from this node; 0 if it isn't a usable colour camera
 * (metadata nodes, IR sensors and the Pi's codec/ISP nodes all land here). */
static int probe(int fd, char *name, size_t len)
{
    struct v4l2_capability cap;
    if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) return 0;
    uint32_t caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
    if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING)) return 0;
    if (!strcmp((char *)cap.driver, "bcm2835-isp")) return 0;
    snprintf(name, len, "%s", (char *)cap.card);

    int have = 0;
    struct v4l2_fmtdesc f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
    for (; xioctl(fd, VIDIOC_ENUM_FMT, &f) == 0; f.index++) {
        if (f.pixelformat == V4L2_PIX_FMT_YUYV) have |= HAS_YUYV;
#ifdef HAVE_TURBOJPEG
        if (f.pixelformat == V4L2_PIX_FMT_MJPEG) have |= HAS_MJPEG;
#endif
    }
    return have;
}

static int find_cameras(char path[][24], char name[][40])
{
    int n = 0;
    for (int i = 0; i < MAX_DEV; i++) {
        snprintf(path[n], 24, "/dev/video%d", i);
        int fd = open(path[n], O_RDWR | O_NONBLOCK);
        if (fd < 0) {
            if (errno == EACCES)
                fprintf(stderr, "%s: permission denied (are you in the 'video' group?)\n", path[n]);
            continue;
        }
        if (probe(fd, name[n], 40)) n++;
        close(fd);
    }
    return n;
}

void cap_list(void)
{
    char path[MAX_DEV + 1][24], name[MAX_DEV + 1][40];
    int n = find_cameras(path, name);
    for (int i = 0; i < n; i++) printf("%s  %s\n", path[i], name[i]);
    if (!n) printf("No usable cameras found.\n");
}

static int set_format(Capture *c, uint32_t pix, int w, int h)
{
    struct v4l2_format f;
    memset(&f, 0, sizeof f);        /* = {0} needn't clear a whole union */
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = w;
    f.fmt.pix.height = h;
    f.fmt.pix.pixelformat = pix;
    f.fmt.pix.field = V4L2_FIELD_ANY;
    if (xioctl(c->fd, VIDIOC_S_FMT, &f) < 0) return -1;
    if (f.fmt.pix.pixelformat != pix) { errno = EINVAL; return -1; }
    c->w = f.fmt.pix.width & ~1u;
    c->h = f.fmt.pix.height;
    c->mjpeg = pix == V4L2_PIX_FMT_MJPEG;
    c->stride = c->mjpeg ? c->w * 2 : (int)f.fmt.pix.bytesperline;
    if (c->stride < c->w * 2) c->stride = c->w * 2;
    return 0;
}

/* Fastest advertised rate at this size; 0 if the driver doesn't say. */
static double max_fps(int fd, uint32_t pix, int w, int h)
{
    double best = 0;
    struct v4l2_frmivalenum f = { .pixel_format = pix, .width = w, .height = h };
    for (; xioctl(fd, VIDIOC_ENUM_FRAMEINTERVALS, &f) == 0; f.index++) {
        struct v4l2_fract t = f.type == V4L2_FRMIVAL_TYPE_DISCRETE ? f.discrete : f.stepwise.min;
        if (t.numerator && (double)t.denominator / t.numerator > best)
            best = (double)t.denominator / t.numerator;
        if (f.type != V4L2_FRMIVAL_TYPE_DISCRETE) break;
    }
    return best;
}

static int start(Capture *c, const char *dev, int w, int h)
{
    char name[40];
    memset(c, 0, sizeof *c);
    c->held = -1;
    c->fd = open(dev, O_RDWR | O_NONBLOCK);
    if (c->fd < 0) goto fail;
    int have = probe(c->fd, name, sizeof name);
    if (!have) {
        fprintf(stderr, "%s: no supported colour format (need YUYV or MJPEG)\n", dev);
        cap_close(c);
        return -1;
    }
    /* YUYV costs no CPU to decode, so prefer it unless USB bandwidth makes it
     * crawl at this size and MJPEG would be faster. */
    double raw = max_fps(c->fd, V4L2_PIX_FMT_YUYV, w, h);
    int slow = (have & HAS_MJPEG) && raw > 0 && raw < 24 &&
               max_fps(c->fd, V4L2_PIX_FMT_MJPEG, w, h) > raw;
    if (!(slow && set_format(c, V4L2_PIX_FMT_MJPEG, w, h) == 0) &&
        !((have & HAS_YUYV) && set_format(c, V4L2_PIX_FMT_YUYV, w, h) == 0) &&
        !((have & HAS_MJPEG) && set_format(c, V4L2_PIX_FMT_MJPEG, w, h) == 0))
        goto fail;

    struct v4l2_streamparm sp;
    memset(&sp, 0, sizeof sp);
    sp.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    sp.parm.capture.timeperframe = (struct v4l2_fract){ 1, 30 };
    xioctl(c->fd, VIDIOC_S_PARM, &sp);      /* best effort */

    struct v4l2_requestbuffers rb = { .count = 4, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                                      .memory = V4L2_MEMORY_MMAP };
    if (xioctl(c->fd, VIDIOC_REQBUFS, &rb) < 0) goto fail;
    for (unsigned i = 0; i < rb.count && i < 4; i++) {
        struct v4l2_buffer b = { .index = i, .type = rb.type, .memory = rb.memory };
        if (xioctl(c->fd, VIDIOC_QUERYBUF, &b) < 0) goto fail;
        void *p = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, b.m.offset);
        if (p == MAP_FAILED) goto fail;
        c->buf[i].p = p;
        c->buf[i].len = b.length;
        c->nbuf++;
        if (xioctl(c->fd, VIDIOC_QBUF, &b) < 0) goto fail;
    }
    int type = rb.type;
    if (xioctl(c->fd, VIDIOC_STREAMON, &type) < 0) goto fail;

#ifdef HAVE_TURBOJPEG
    if (c->mjpeg) {
        c->tj = tjInitDecompress();
        c->yuyv = malloc((size_t)c->stride * c->h);
        c->planes = malloc((size_t)c->w * c->h * 2 + 4096);
        if (!c->tj || !c->yuyv || !c->planes) { errno = ENOMEM; goto fail; }
    }
#endif
    fprintf(stderr, "Using %s (%s) %dx%d %s\n", dev, name, c->w, c->h, c->mjpeg ? "MJPEG" : "YUYV");
    return 0;
fail:
    fprintf(stderr, "%s: %s\n", dev, strerror(errno));
    cap_close(c);
    return -1;
}

int cap_open(Capture *c, const char *dev, int w, int h)
{
    if (dev) return start(c, dev, w, h);
    char path[MAX_DEV + 1][24], name[MAX_DEV + 1][40];
    int n = find_cameras(path, name);
    if (!n) fprintf(stderr, "No usable webcam found.\n");
    if (n > 1) {
        fprintf(stderr, "Several cameras found, taking the first that works (choose with -d):\n");
        for (int i = 0; i < n; i++) fprintf(stderr, "  %s  %s\n", path[i], name[i]);
    }
    for (int i = 0; i < n; i++)
        if (start(c, path[i], w, h) == 0) return 0;
    return -1;
}

static const uint8_t *decode_mjpeg(Capture *c, const uint8_t *data, size_t len)
{
#ifdef HAVE_TURBOJPEG
    int w, h, sub, cs;
    if (tjDecompressHeader3(c->tj, data, len, &w, &h, &sub, &cs) < 0) return NULL;
    if (w != c->w || h != c->h || (sub != TJSAMP_422 && sub != TJSAMP_420)) {
        static int warned;
        if (!warned++) fprintf(stderr, "Camera sends an unsupported JPEG layout\n");
        return NULL;
    }
    unsigned char *pl[3];
    pl[0] = c->planes;
    pl[1] = pl[0] + (size_t)w * h;
    pl[2] = pl[1] + (size_t)(w / 2) * h;
    int strides[3] = { w, w / 2, w / 2 };
    /* A warning (slightly corrupt frame) still leaves a usable picture. */
    if (tjDecompressToYUVPlanes(c->tj, data, len, pl, w, strides, h, TJFLAG_FASTDCT) < 0 &&
        tjGetErrorCode(c->tj) != TJERR_WARNING)
        return NULL;
    int vs = sub == TJSAMP_420;
    for (int y = 0; y < h; y++) {
        const uint8_t *restrict Y = pl[0] + y * w;
        const uint8_t *restrict U = pl[1] + (y >> vs) * (w / 2);
        const uint8_t *restrict V = pl[2] + (y >> vs) * (w / 2);
        uint8_t *restrict o = c->yuyv + y * c->stride;
        for (int x = 0; x < w / 2; x++) {
            o[4*x] = Y[2*x]; o[4*x+1] = U[x]; o[4*x+2] = Y[2*x+1]; o[4*x+3] = V[x];
        }
    }
    return c->yuyv;
#else
    (void)c; (void)data; (void)len;
    return NULL;
#endif
}

static void give_back(Capture *c, int index)
{
    struct v4l2_buffer b = { .index = index, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                             .memory = V4L2_MEMORY_MMAP };
    xioctl(c->fd, VIDIOC_QBUF, &b);
}

const uint8_t *cap_frame(Capture *c, int timeout_ms, int *lost)
{
    *lost = 0;
    if (c->held >= 0) { give_back(c, c->held); c->held = -1; }

    struct pollfd p = { .fd = c->fd, .events = POLLIN };
    if (poll(&p, 1, timeout_ms) <= 0) return NULL;

    /* Drain the queue and keep only the newest, so a slow machine drops
     * frames instead of falling ever further behind. */
    size_t used = 0;
    for (;;) {
        struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
        if (xioctl(c->fd, VIDIOC_DQBUF, &b) < 0) {
            if (errno != EAGAIN && errno != EIO) *lost = 1;
            break;
        }
        if ((b.flags & V4L2_BUF_FLAG_ERROR) || !b.bytesused) { give_back(c, b.index); break; }
        if (c->held >= 0) give_back(c, c->held);
        c->held = b.index;
        used = b.bytesused;
    }
    if (*lost || c->held < 0) return NULL;
    const uint8_t *data = c->buf[c->held].p;
    if (c->mjpeg) return decode_mjpeg(c, data, used);
    return used >= (size_t)c->stride * c->h ? data : NULL;
}

void cap_close(Capture *c)
{
    if (c->fd >= 0) {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(c->fd, VIDIOC_STREAMOFF, &type);
        for (int i = 0; i < c->nbuf; i++) munmap(c->buf[i].p, c->buf[i].len);
        close(c->fd);
    }
#ifdef HAVE_TURBOJPEG
    if (c->tj) tjDestroy(c->tj);
#endif
    free(c->yuyv); free(c->planes);
    memset(c, 0, sizeof *c);
    c->fd = -1;
}
