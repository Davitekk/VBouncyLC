CC ?= cc
EXTRA_CFLAGS ?=
PLUGINSDIR ?= $(shell pkg-config --variable=pluginsdir vlc-plugin)
DESTPLUGIN = $(DESTDIR)$(PLUGINSDIR)/visualization/libbouncycone_plugin.so
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -fPIC $(EXTRA_CFLAGS)
CHECK_PLUGINSDIR = $(if $(PLUGINSDIR),,$(error PLUGINSDIR is empty: pkg-config cannot find vlc-plugin. Install the VLC plugin development files or pass PLUGINSDIR=/path/to/vlc/plugins))

.PHONY: all test clean install uninstall windows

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

# Windows (64-bit) DLL, cross-compiled with MinGW-w64. Uses this machine's VLC 3
# plugin headers (they are the same on every platform) and an import library
# made from win/libvlccore.def, so no VLC SDK is needed.
WIN_CC ?= x86_64-w64-mingw32-gcc
WIN_DLLTOOL ?= x86_64-w64-mingw32-dlltool
WIN_CFLAGS = -std=gnu11 -O2 -Wall -Wextra -fvisibility=hidden -include win/compat.h \
	$(filter -I%,$(VLC_CFLAGS)) -D__PLUGIN__ -DMODULE_STRING=\"bouncycone\" $(EXTRA_CFLAGS)

windows: build/win/libbouncycone_plugin.dll

build/win/libvlccore.dll.a: win/libvlccore.def
	@mkdir -p build/win
	$(WIN_DLLTOOL) -d $< -l $@ -D libvlccore.dll

build/win/libbouncycone_plugin.dll: $(SRCS) $(wildcard src/*.h) win/compat.h build/win/libvlccore.dll.a
	$(WIN_CC) $(WIN_CFLAGS) -shared -static-libgcc -o $@ $(SRCS) build/win/libvlccore.dll.a -lm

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
