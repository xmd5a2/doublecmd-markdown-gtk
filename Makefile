CC ?= cc
PKG_CONFIG ?= pkg-config

GTK_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-2.0)
GTK_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-2.0)

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -fPIC -Wall -Wextra -Wno-deprecated-declarations
CPPFLAGS += -Isrc -Ivendor/md4c
LDFLAGS += -shared -Wl,--no-undefined

TARGET := build/markdown-wlx-gtk2.wlx
OBJECTS := build/md4c.o build/entity.o build/markdown.o build/plugin.o

all: $(TARGET)

build:
	mkdir -p build

build/%.o: src/%.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -c $< -o $@

build/%.o: vendor/md4c/%.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(GTK_LIBS)

build/host: tests/host.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ $< $(GTK_LIBS) -ldl

build/zoomtest: tests/zoomtest.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ $< $(GTK_LIBS) -ldl

build/tabletest: tests/tabletest.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ $< $(GTK_LIBS) -ldl

build/listtest: tests/listtest.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ $< $(GTK_LIBS) -ldl

test: $(TARGET) build/host build/zoomtest build/tabletest build/listtest
	rm -f build/zoom.ini
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/tabletest ./$(TARGET) tests/fixtures/demo.md
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/tabletest ./$(TARGET) tests/fixtures/table-html.md "<!-- bench:end -->"
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/listtest ./$(TARGET) tests/fixtures/list-wrap.md
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/zoomtest ./$(TARGET) tests/fixtures/demo.md build/zoom.png build/zoom.ini
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/zoomtest ./$(TARGET) tests/fixtures/demo.md build/zoom.png build/zoom.ini
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/host ./$(TARGET) tests/fixtures/demo.md build/render.png
	xvfb-run -a -s "-screen 0 1000x1250x24" \
		./build/host ./$(TARGET) tests/fixtures/extra.md build/render-extra.png

install: $(TARGET)
	mkdir -p $(HOME)/.local/share/doublecmd/plugins/markdown-gtk
	cp $(TARGET) $(HOME)/.local/share/doublecmd/plugins/markdown-gtk/

uninstall:
	rm -rf $(HOME)/.local/share/doublecmd/plugins/markdown-gtk

clean:
	rm -rf build

.PHONY: all test install uninstall clean
