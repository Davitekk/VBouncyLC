CC ?= cc
EXTRA_CFLAGS ?=
PLUGINSDIR ?= $(shell pkg-config --variable=pluginsdir vlc-plugin)
DESTPLUGIN = $(DESTDIR)$(PLUGINSDIR)/visualization/libbouncycone_plugin.so
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -fPIC $(EXTRA_CFLAGS)
CHECK_PLUGINSDIR = $(if $(PLUGINSDIR),,$(error PLUGINSDIR is empty: pkg-config cannot find vlc-plugin. Install the VLC plugin development files or pass PLUGINSDIR=/path/to/vlc/plugins))

.PHONY: all test clean install uninstall

VLC_CFLAGS = $(shell pkg-config --cflags vlc-plugin) -DMODULE_STRING=\"bouncycone\"
VLC_LIBS = $(shell pkg-config --libs vlc-plugin)
SRCS = $(wildcard src/*.c)

all: build/libbouncycone_plugin.so

build/libbouncycone_plugin.so: $(SRCS) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) -fvisibility=hidden $(VLC_CFLAGS) -shared -o $@ $(SRCS) $(VLC_LIBS) -lm

test: build/test_bounce build/test_draw build/test_tempo build/test_dance
	./build/test_bounce
	./build/test_draw
	./build/test_tempo
	./build/test_dance

build/test_bounce: tests/test_bounce.c src/bounce.c src/bounce.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_bounce.c src/bounce.c -lm

build/test_tempo: tests/test_tempo.c src/tempo.c src/tempo.h src/bounce.c src/bounce.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_tempo.c src/tempo.c src/bounce.c -lm

build/test_draw: tests/test_draw.c src/draw.c src/draw.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_draw.c src/draw.c -lm

build/test_dance: tests/test_dance.c src/dance.c src/dance.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_dance.c src/dance.c -lm

clean:
	rm -rf build

install: all
	$(CHECK_PLUGINSDIR)
	install -Dm644 build/libbouncycone_plugin.so $(DESTPLUGIN)
	$(if $(DESTDIR),,-$(PLUGINSDIR)/../vlc-cache-gen $(PLUGINSDIR))

uninstall:
	$(CHECK_PLUGINSDIR)
	rm -f $(DESTPLUGIN)
	$(if $(DESTDIR),,-$(PLUGINSDIR)/../vlc-cache-gen $(PLUGINSDIR))
