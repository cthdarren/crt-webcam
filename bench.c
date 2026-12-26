/* Times the effect on a synthetic test card: no camera or display needed.
 *   ./bench            timings for each effect combination
 *   THREADS=1 ./bench  same on a single core
 *   ./bench out.ppm fx save one frame (fx: bitmask, see crt.h) */
#include "crt.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { W = 640, H = 480, N = 300 };
static uint8_t src[W * H * 2];
static uint32_t dst[W * H];

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
    static const uint8_t bars[8][3] = { {235,128,128}, {210,16,146}, {170,166,16}, {145,54,34},
                                        {106,202,222}, {81,90,240}, {41,240,110}, {16,128,128} };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint8_t *b = bars[x * 8 / W];
            int grid = x % 40 == 0 || y % 40 == 0;
            src[(y * W + x) * 2] = grid ? 235 : b[0];
            src[(y * W + x) * 2 + 1] = b[1 + (x & 1)];
        }
    Crt c;
    const char *th = getenv("THREADS");
    if (crt_init(&c, W, H, W, H, th ? atoi(th) : 0)) return 1;
    if (argc > 1) {
        FILE *f = fopen(argv[1], "wb");
        if (!f) { perror(argv[1]); return 1; }
        for (int i = 0; i < (argc > 3 ? atoi(argv[3]) : 1); i++)
            crt_render(&c, src, W * 2, 0, dst, W * 4, argc > 2 ? atoi(argv[2]) : 7);
        fprintf(f, "P6 %d %d 255\n", W, H);
        for (int i = 0; i < W * H; i++) {
            uint8_t p[3] = { dst[i] >> 16, dst[i] >> 8, dst[i] };
            fwrite(p, 3, 1, f);
        }
        return fclose(f) != 0;
    }
    printf("%d thread(s)\n", c.threads);
    for (unsigned fx = 0; fx < 8; fx++) {
        double t = now();
        for (int i = 0; i < N; i++) crt_render(&c, src, W * 2, 0, dst, W * 4, fx);
        t = (now() - t) / N;
        printf("noise %d  scanlines %d  jitter %d : %.3f ms/frame (%.0f fps max)\n",
               fx & 1, fx >> 1 & 1, fx >> 2, t, 1000 / t);
    }
    double t = now();
    float p[P_COUNT];
    for (int i = 0; i < P_COUNT; i++) p[i] = crt_params[i].def;
    for (int i = 0; i < 20; i++) { p[P_CURVE] = 0.01f * i; crt_set(&c, p); }
    printf("moving a shape slider (demo mode)   : %.3f ms extra\n", (now() - t) / 20);
    crt_free(&c);
}
