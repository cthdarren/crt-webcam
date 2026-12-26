#include "capture.h"
#include "crt.h"
#include "image.h"
#include "ui.h"
#include <SDL.h>
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void usage(FILE *f)
{
    fputs("Usage: crt-webcam [options]\n"
          "  -d DEV    camera device (default: auto-detect)\n"
          "  -l        list cameras and exit\n"
          "  -s WxH    capture size (default 640x480)\n"
          "  -o WxH    render size, scaled to the window (default 640x480)\n"
          "  -x LIST   effects to start switched off: n, s, j (e.g. -x nj)\n"
          "  --rotate N  turn the picture N x 90 degrees clockwise, 0 to 3 (default 0)\n"
          "  --attach-pre-processing-image FILE   PNG laid over the camera picture, before the effects\n"
          "  --attach-post-processing-image FILE  PNG laid over the finished picture\n"
          "  -f        start fullscreen\n"
          "  -v        print frame rate and render time\n"
          "  --demo-mode  tune the picture with sliders; prints the matching command on exit\n"
          "Picture settings:\n", f);
    for (int i = 0; i < P_COUNT; i++) {
        const CrtParam *q = &crt_params[i];
        fprintf(f, "  --%-10s N  %s, %g to %g (default %g)\n", q->flag, q->help, q->min, q->max, q->def);
    }
    fputs("Keys: N noise, S scanlines, J jitter, F fullscreen, Q/Esc quit\n"
          "      Tab shows or hides the sliders in demo mode\n", f);
}

static int parse_size(const char *s, int *w, int *h)
{
    char end;
    return sscanf(s, "%dx%d%c", w, h, &end) == 2 &&
           *w >= 160 && *h >= 120 && *w <= 4096 && *h <= 4096 ? 0 : -1;
}

/* Quoted so that it can be pasted into a shell, whatever is in the file name */
static void print_path(const char *flag, const char *path)
{
    printf(" %s '", flag);
    for (; *path; path++) {
        if (*path == '\'') fputs("'\\''", stdout);
        else putchar(*path);
    }
    putchar('\'');
}

/* The command that reproduces the current picture without the sliders. */
static void print_command(const char *prog, const float *p, unsigned fx, const char *dev,
                          int cw, int ch, int ow, int oh, int rotate,
                          const char *pre, const char *post, int full)
{
    printf("%s", prog);
    if (dev) printf(" -d %s", dev);
    if (cw != 640 || ch != 480) printf(" -s %dx%d", cw, ch);
    if (ow != 640 || oh != 480) printf(" -o %dx%d", ow, oh);
    if (rotate) printf(" --rotate %d", rotate);
    if (pre) print_path("--attach-pre-processing-image", pre);
    if (post) print_path("--attach-post-processing-image", post);
    for (int i = 0; i < P_COUNT; i++)
        if (fabsf(p[i] - crt_params[i].def) > 1e-4f) printf(" --%s %.4g", crt_params[i].flag, p[i]);
    if (fx != (FX_NOISE | FX_SCANLINES | FX_JITTER))
        printf(" -x %s%s%s", fx & FX_NOISE ? "" : "n", fx & FX_SCANLINES ? "" : "s", fx & FX_JITTER ? "" : "j");
    printf("%s\n", full ? " -f" : "");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    const char *dev = NULL, *pre_path = NULL, *post_path = NULL;
    int cw = 640, ch = 480, ow = 640, oh = 480, full = 0, verbose = 0, opt;
    unsigned fx = FX_NOISE | FX_SCANLINES | FX_JITTER;
    int demo = 0, rotate = 0;
    float p[P_COUNT];
    char *end;
    enum { OPT_DEMO = 256, OPT_ROTATE, OPT_PRE, OPT_POST, OPT_PARAM };
    struct option longopts[P_COUNT + 6] = { { "demo-mode", no_argument, NULL, OPT_DEMO },
                                            { "help", no_argument, NULL, 'h' },
                                            { "rotate", required_argument, NULL, OPT_ROTATE },
        { "attach-pre-processing-image", required_argument, NULL, OPT_PRE },
        { "attach-post-processing-image", required_argument, NULL, OPT_POST } };
    for (int i = 0; i < P_COUNT; i++) {
        p[i] = crt_params[i].def;
        longopts[i + 5] = (struct option){ crt_params[i].flag, required_argument, NULL, OPT_PARAM + i };
    }

    while ((opt = getopt_long(argc, argv, "d:ls:o:c:x:fvh", longopts, NULL)) != -1) {
        int bad = 0;
        switch (opt) {
        case 'd': dev = optarg; break;
        case 'l': cap_list(); return 0;
        case 's': bad = parse_size(optarg, &cw, &ch); break;
        case 'o': bad = parse_size(optarg, &ow, &oh); break;
        case 'c': opt = OPT_PARAM + P_CURVE; break;
        case OPT_DEMO: demo = 1; break;
        case OPT_PRE: pre_path = optarg; break;
        case OPT_POST: post_path = optarg; break;
        case OPT_ROTATE:
            if (optarg[0] < '0' || optarg[0] > '3' || optarg[1]) {
                fprintf(stderr, "Bad value for --rotate: %s (0 to 3)\n", optarg);
                return 2;
            }
            rotate = optarg[0] - '0';
            break;
        case 'x':
            for (const char *p = optarg; *p; p++) {
                if (*p == 'n') fx &= ~FX_NOISE;
                else if (*p == 's') fx &= ~FX_SCANLINES;
                else if (*p == 'j') fx &= ~FX_JITTER;
                else bad = 1;
            }
            break;
        case 'f': full = 1; break;
        case 'v': verbose = 1; break;
        case 'h': usage(stdout); return 0;
        case '?': usage(stderr); return 2;
        }
        if (opt >= OPT_PARAM) {
            const CrtParam *q = &crt_params[opt - OPT_PARAM];
            float v = strtof(optarg, &end);
            if (end == optarg || *end || !(v >= q->min && v <= q->max)) {
                fprintf(stderr, "Bad value for --%s: %s (%g to %g)\n", q->flag, optarg, q->min, q->max);
                return 2;
            }
            p[opt - OPT_PARAM] = v;
        }
        if (bad) {
            fprintf(stderr, "Bad value for -%c: %s\n", opt, optarg);
            return 2;
        }
    }
    if (optind < argc) { usage(stderr); return 2; }

    /* Size of the upright picture, then of the space it fills once turned. */
    const int sideways = rotate & 1;
    const int pic_h = sideways ? UI_H * 3 / 4 : UI_H, pic_w = pic_h * 4 / 3;
    const int view_w = sideways ? pic_h : pic_w;

    int rc = 1;
    Capture cap;
    Crt crt = {0};
    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    SDL_Texture *tex = NULL, *panel = NULL, *overlay = NULL;
    Image pre = {0}, post = {0};
    SDL_Rect post_at = {0};     /* relative to the picture */
    Ui ui = {0};

    if ((pre_path && image_load(&pre, pre_path) < 0) || (post_path && image_load(&post, post_path) < 0) ||
        cap_open(&cap, dev, cw, ch) < 0) {
        image_free(&pre);
        image_free(&post);
        return 1;
    }
    if (crt_init(&crt, cap.w, cap.h, ow, oh, 0) < 0) {
        fprintf(stderr, "Not enough memory, or capture size too large\n");
        goto out;
    }

    crt_set(&crt, p);
    if (pre_path) {
        int w, h;
        crt_visible(&crt, &w, &h);
        if (image_fit(&pre, w, h) < 0) goto out;
        if (crt_set_overlay(&crt, pre.px, pre.w, pre.h, cap.mjpeg) < 0) {
            fprintf(stderr, "Not enough memory for overlay\n");
            goto out;
        }
        image_free(&pre);
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    if (SDL_Init(SDL_INIT_VIDEO) < 0) goto sdl_fail;
    win = SDL_CreateWindow("CRT Webcam", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           demo ? VIDEO_W + UI_W : sideways ? oh : ow,
                           demo ? UI_H : sideways ? ow : oh,
                           SDL_WINDOW_RESIZABLE | (full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!win) goto sdl_fail;
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) goto sdl_fail;
    /* Picture tubes are 4:3 (3:4 on their side); letterbox whatever the window shape is. */
    SDL_RenderSetLogicalSize(ren, demo ? VIDEO_W + UI_W : view_w, UI_H);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, ow, oh);
    if (!tex) goto sdl_fail;
    if (post_path) {
        /* The Pi's GPU can't take textures over 2048 pixels. */
        if ((post.w > 1920 || post.h > 1440) && image_fit(&post, 1920, 1440) < 0) goto out;
        overlay = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, post.w, post.h);
        if (!overlay || SDL_UpdateTexture(overlay, NULL, post.px, post.w * 4) < 0 ||
            SDL_SetTextureBlendMode(overlay, SDL_BLENDMODE_BLEND) < 0) goto sdl_fail;
        post_at.w = pic_w;
        post_at.h = (int64_t)post.h * pic_w / post.w;
        if (post_at.h > pic_h) { post_at.h = pic_h; post_at.w = (int64_t)post.w * pic_h / post.h; }
        post_at.x = (pic_w - post_at.w) / 2;
        post_at.y = (pic_h - post_at.h) / 2;
        image_free(&post);
    }
    if (demo) {
        panel = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, UI_W, UI_H);
        if (!panel) goto sdl_fail;
    }
    if (full && !demo) SDL_ShowCursor(SDL_DISABLE);
    if (verbose) {
        SDL_RendererInfo ri;
        if (SDL_GetRendererInfo(ren, &ri) == 0)
            fprintf(stderr, "Display: %s, renderer %s (%s)\n", SDL_GetCurrentVideoDriver(), ri.name,
                    ri.flags & SDL_RENDERER_ACCELERATED ? "GPU" : "software, will be slow");
    }

    Uint64 hz = SDL_GetPerformanceFrequency(), t0 = SDL_GetPerformanceCounter(), busy = 0;
    int frames = 0, running = 1, panel_dirty = demo, show_panel = demo;
    while (running) {
        int lost, redraw = 0, changed = 0;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            if (e.type == SDL_WINDOWEVENT) redraw = 1;
            if (show_panel) changed |= ui_event(&ui, &e, p);
            if (e.type != SDL_KEYDOWN || e.key.repeat) continue;
            switch (e.key.keysym.sym) {
            case SDLK_n: fx ^= FX_NOISE; panel_dirty = demo; break;
            case SDLK_s: fx ^= FX_SCANLINES; panel_dirty = demo; break;
            case SDLK_j: fx ^= FX_JITTER; panel_dirty = demo; break;
            case SDLK_f:
                full = !full;
                SDL_SetWindowFullscreen(win, full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                SDL_ShowCursor(full && !show_panel ? SDL_DISABLE : SDL_ENABLE);
                break;
            case SDLK_TAB:
                if (!demo) break;
                show_panel = !show_panel;
                ui.dragging = 0;
                SDL_RenderSetLogicalSize(ren, show_panel ? VIDEO_W + UI_W : view_w, UI_H);
                SDL_ShowCursor(full && !show_panel ? SDL_DISABLE : SDL_ENABLE);
                redraw = 1;
                break;
            case SDLK_q: case SDLK_ESCAPE: running = 0; break;
            }
        }

        if (changed) { crt_set(&crt, p); panel_dirty = 1; }
        if (panel_dirty) {
            void *px;
            int pitch;
            if (SDL_LockTexture(panel, NULL, &px, &pitch) < 0) goto sdl_fail;
            ui_draw(&ui, px, pitch, p, fx);
            SDL_UnlockTexture(panel);
            panel_dirty = 0;
            redraw = 1;
        }

        const uint8_t *src = cap_frame(&cap, 20, &lost);
        if (lost) { fprintf(stderr, "Camera disconnected\n"); goto out; }
        if (src) {
            void *px;
            int pitch;
            if (SDL_LockTexture(tex, NULL, &px, &pitch) < 0) goto sdl_fail;
            Uint64 a = SDL_GetPerformanceCounter();
            crt_render(&crt, src, cap.stride, cap.mjpeg, px, pitch, fx);
            busy += SDL_GetPerformanceCounter() - a;
            SDL_UnlockTexture(tex);
            frames++;
        }
        if (src || redraw) {
            SDL_RenderClear(ren);
            int area_w = show_panel ? VIDEO_W : view_w;
            SDL_Rect pic = { (area_w - pic_w) / 2, (UI_H - pic_h) / 2, pic_w, pic_h };
            SDL_RenderCopyEx(ren, tex, NULL, &pic, 90.0 * rotate, NULL, SDL_FLIP_NONE);
            if (overlay) {      /* same centre as the picture, so it turns with it */
                SDL_Rect at = { pic.x + post_at.x, pic.y + post_at.y, post_at.w, post_at.h };
                SDL_RenderCopyEx(ren, overlay, NULL, &at, 90.0 * rotate, NULL, SDL_FLIP_NONE);
            }
            if (show_panel) SDL_RenderCopy(ren, panel, NULL, &(SDL_Rect){ VIDEO_W, 0, UI_W, UI_H });
            SDL_RenderPresent(ren);
        }

        Uint64 now = SDL_GetPerformanceCounter();
        if (verbose && now - t0 >= 2 * hz) {
            fprintf(stderr, "%.1f fps, %.2f ms/frame in effects\n", frames * (double)hz / (now - t0),
                    frames ? busy * 1000.0 / hz / frames : 0.0);
            t0 = now; busy = 0; frames = 0;
        }
    }
    rc = 0;
    goto out;

sdl_fail:
    fprintf(stderr, "SDL: %s\n", SDL_GetError());
out:
    if (panel) {
        print_command(argv[0], p, fx, dev, cw, ch, ow, oh, rotate, pre_path, post_path, full);
        SDL_DestroyTexture(panel);
    }
    if (overlay) SDL_DestroyTexture(overlay);
    if (tex) SDL_DestroyTexture(tex);
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
    crt_free(&crt);
    image_free(&pre);
    image_free(&post);
    cap_close(&cap);
    return rc;
}
