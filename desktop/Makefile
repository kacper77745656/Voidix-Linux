# Voidix desktop programs (milestone 7): vcomp (compositor), later vshell
# and vkit. Needs libinput, libevdev, mtdev and libudev-zero (and later
# libwayland, FreeType and HarfBuzz) from the Voidix packages.
#   make                      build with the system compiler
#   make DESTDIR=... install
#   make dist                 reproducible source archive for recipes/voidix-desktop
CC      ?= cc
CFLAGS  ?= -O2
DEPS    ?= /usr
# The Spleen font comes from core/lib (in the source archive: ./lib).
CORELIB := $(firstword $(wildcard ../core/lib lib))
CPPFLAGS += -I$(DEPS)/include -I$(CORELIB)
WARN     = -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11

PROGS = vcomp/vcomp

all: $(PROGS)

%.o: %.c $(wildcard vcomp/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

vcomp/spleen.o: $(CORELIB)/font_spleen16x32.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

vcomp/vcomp: vcomp/main.o vcomp/kms.o vcomp/input.o vcomp/draw.o vcomp/spleen.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -linput -lm

install: all
	install -Dm755 vcomp/vcomp $(DESTDIR)/usr/bin/vcomp
	install -Dm644 $(CORELIB)/LICENSE.spleen $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.spleen

clean:
	rm -f $(PROGS) */*.o

VERSION = 0.1
dist:
	tar --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner \
		--exclude='*.o' --exclude=vcomp/vcomp \
		--transform 's,^core/lib,lib,' --transform 's,^,voidix-desktop-$(VERSION)/,' \
		-cf - Makefile vcomp -C .. core/lib/font.h core/lib/font_spleen16x32.c core/lib/LICENSE.spleen \
		| gzip -n9 > ../recipes/voidix-desktop/voidix-desktop-$(VERSION).tar.gz

.PHONY: all install clean dist
