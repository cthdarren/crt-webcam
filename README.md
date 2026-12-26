# crt-webcam

Shows your webcam as if it were on an old CRT television: curved glass, vignette,
and switchable noise, scanlines and jitter. C, V4L2 and SDL2; Linux only.

## Build

    sudo pacman -S --needed base-devel sdl2-compat libpng libjpeg-turbo             # Arch
    sudo apt install build-essential pkg-config libsdl2-dev libpng-dev libturbojpeg0-dev  # Raspberry Pi OS

    make
    ./crt-webcam

## Use

| Key | Action            |
|-----|-------------------|
| N   | noise             |
| S   | scanlines         |
| J   | jitter            |
| F   | fullscreen        |
| Q / Esc | quit          |

`./crt-webcam -h` lists the options. With several cameras it takes the first that works
and lists the rest; choose one with `-d`.

For a camera or screen mounted sideways or upside down, `--rotate 1`, `2` or `3` turns the
whole picture that many quarter turns clockwise.

## Overlays

    ./crt-webcam --attach-pre-processing-image logo.png     # part of the broadcast
    ./crt-webcam --attach-post-processing-image bezel.png   # in front of the TV

The first is bent, scanlined and jittered along with the picture; the second stays crisp.
Transparency is respected, and both can be used together. Images are scaled to fit the 4:3
picture without distortion, so make them 4:3 (e.g. 1440x1080) to cover it completely.

## Finding settings you like

    ./crt-webcam --demo-mode

This adds a panel of sliders beside the live picture. Drag them, or use the arrow keys
(up/down selects, left/right adjusts); `R` resets. `Tab` hides the panel to give
the video the whole window, and brings it back. On quitting it prints the command that
reproduces the picture, for example:

    ./crt-webcam --curve 0.15 --noise 0.2 --scan-size 3

Settings are relative to picture size, so they carry over to another machine or resolution.

## Slow hardware

- `make bench && ./bench` times the effect without a camera or display.
- `./crt-webcam -v` prints live frame rate, render time, and whether the GPU is in use.
- If it is too slow, lower both sizes: `-s 320x240 -o 320x240`.
- If the frame rate drops in a dim room, that is usually the camera lengthening its
  exposure. For a steady but darker picture:
  `v4l2-ctl -d /dev/video0 -c exposure_dynamic_framerate=0`

## How it works

1. **Signal** (`crt.c`): each line is converted from YUV to RGB with noise added and is
   shifted sideways for jitter.
2. **Tube**: a table computed once at startup says which signal pixel each screen pixel
   shows and how bright it is. Scanlines darken alternate rows.

Both passes are split across up to four cores. There is no floating point or trigonometry per frame.
`ui.c` draws the demo-mode panel, only when something on it changes.
`capture.c` handles the camera and always uses the newest frame, so a slow machine drops
frames rather than lagging.
