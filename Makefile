# Tune for this machine; override ARCH= to build for another one.
# 32-bit Raspberry Pi OS compilers default to ARMv6 without NEON, and -march=native
# doesn't reliably turn it on, so ask for it on anything newer than a Pi 1 / Zero.
ifneq ($(findstring arm-linux-gnueabihf,$(shell $(CC) -dumpmachine))$(filter armv6l,$(shell uname -m)),arm-linux-gnueabihf)
ARCH ?= -march=native
else
ARCH ?= -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard
endif
CFLAGS ?= -O3 -Wall -Wextra
override CFLAGS += -std=gnu11 -pthread -fno-math-errno $(ARCH)

SDL_CFLAGS := $(shell pkg-config --cflags sdl2)
LIBS := $(shell pkg-config --libs sdl2 libpng)
# MJPEG support is optional: only needed by cameras without raw YUYV.
ifeq ($(shell pkg-config --exists libturbojpeg && echo y),y)
CAP_CFLAGS := -DHAVE_TURBOJPEG $(shell pkg-config --cflags libturbojpeg)
LIBS += $(shell pkg-config --libs libturbojpeg)
endif

crt-webcam: main.o image.o ui.o capture.o crt.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LIBS) -lm
bench: bench.o crt.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -lm

main.o ui.o: CFLAGS += $(SDL_CFLAGS)
capture.o: CFLAGS += $(CAP_CFLAGS)
main.o: capture.h crt.h image.h ui.h
image.o: image.h
image.o: CFLAGS += $(shell pkg-config --cflags libpng)
ui.o: ui.h crt.h
capture.o: capture.h
crt.o bench.o: crt.h

clean:
	rm -f *.o crt-webcam bench
.PHONY: clean
