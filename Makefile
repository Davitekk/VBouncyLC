CC ?= cc
EXTRA_CFLAGS ?=
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -fPIC $(EXTRA_CFLAGS)

.PHONY: all test clean

VLC_CFLAGS = $(shell pkg-config --cflags vlc-plugin) -DMODULE_STRING=\"bouncycone\"
VLC_LIBS = $(shell pkg-config --libs vlc-plugin)
SRCS = $(wildcard src/*.c)

all: build/libbouncycone_plugin.so

build/libbouncycone_plugin.so: $(SRCS) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(VLC_CFLAGS) -shared -o $@ $(SRCS) $(VLC_LIBS) -lm

test: build/test_bounce build/test_draw
	./build/test_bounce
	./build/test_draw

build/test_bounce: tests/test_bounce.c src/bounce.c src/bounce.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_bounce.c src/bounce.c -lm

build/test_draw: tests/test_draw.c src/draw.c src/draw.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_draw.c src/draw.c -lm

clean:
	rm -rf build
