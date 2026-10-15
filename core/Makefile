# Voidix core programs: vunlock (boot file), vinit, vlog, vterm.
#   make                  build everything with the system compiler
#   make DESTDIR=... install
#   make luks-tool        workspace helper for tests and the image builder
CC      ?= cc
CFLAGS  ?= -O2
DEPS    ?= /usr
CPPFLAGS += -I$(DEPS)/include -Ilib -Iluks
WARN     = -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11
CRYPTO   = -L$(DEPS)/lib -l:libargon2.a -l:libtfpsacrypto.a -pthread

LIB      = lib/screen.o lib/kbd.o lib/font_spleen16x32.o
LUKS     = luks/json.o luks/crypto.o luks/luks2.o

PROGS = vunlock/vunlock vinit/vinit vlog/vlog vterm/vterm

all: $(PROGS)

%.o: %.c $(wildcard lib/*.h luks/*.h vunlock/*.h vinit/*.h vterm/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

# vunlock runs first, from the boot file, where there are no libraries: static.
vunlock/vunlock: vunlock/main.o vunlock/dm.o $(LIB) $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -static -o $@ $^ $(CRYPTO) -lm

vinit/vinit: vinit/main.o vinit/service.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vlog/vlog: vlog/main.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vterm/vterm: vterm/main.o vterm/term.o vterm/render.o $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -lutil

luks-tool: tools/luks-tool.o $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -static -o $@ $^ $(CRYPTO)

install: all
	install -Dm755 vunlock/vunlock $(DESTDIR)/usr/lib/voidix/vunlock
	install -Dm755 vinit/vinit $(DESTDIR)/usr/bin/vinit
	ln -sf vinit $(DESTDIR)/usr/bin/poweroff
	ln -sf vinit $(DESTDIR)/usr/bin/reboot
	install -Dm755 vlog/vlog $(DESTDIR)/usr/bin/vlog
	install -Dm755 vterm/vterm $(DESTDIR)/usr/bin/vterm
	install -Dm644 services/vlog $(DESTDIR)/usr/lib/voidix/services/vlog
	install -Dm644 services/vterm $(DESTDIR)/usr/lib/voidix/services/vterm
	mkdir -p $(DESTDIR)/usr/share/terminfo
	tic -x -o $(DESTDIR)/usr/share/terminfo vterm/voidix.ti
	install -Dm644 lib/LICENSE.spleen $(DESTDIR)/usr/share/licenses/spleen/LICENSE

clean:
	rm -f $(PROGS) luks-tool */*.o

.PHONY: all install clean
