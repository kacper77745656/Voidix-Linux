# vx: the Voidix package tool.
#   make                      build with the system compiler
#   make DEPS=/path           look for zstd and Mbed TLS headers/libs under DEPS
#   make DESTDIR=... install
CC      ?= cc
CFLAGS  ?= -O2
DEPS    ?= /usr
CPPFLAGS += -I$(DEPS)/include
WARN     = -Wall -Wextra -Wno-unused-result -std=gnu11
LDLIBS   = -L$(DEPS)/lib -lzstd -ltfpsacrypto

SRC = $(wildcard src/*.c)
OBJ = $(SRC:.c=.o)

vx: $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c src/vx.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

install: vx
	install -Dm755 vx $(DESTDIR)/usr/bin/vx

clean:
	rm -f vx $(OBJ)

.PHONY: install clean

# Reproducible source tarball for the vx recipe (recipes/vx), and refresh
# the recipe's sha256 line to match it.
VERSION = $(shell sed -n 's/^#define VX_VERSION "\(.*\)"/\1/p' src/vx.h)
dist:
	tar --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner \
		--transform 's,^,vx-$(VERSION)/,' -cf - Makefile src/*.c src/*.h | gzip -n9 > ../recipes/vx/vx-$(VERSION).tar.gz
	sum=$$(sha256sum ../recipes/vx/vx-$(VERSION).tar.gz | cut -d' ' -f1); \
	sed -i "s/^sha256 *=.*/sha256      = $$sum/; s/^version *=.*/version     = $(VERSION)/; s/^source *=.*/source      = vx-$(VERSION).tar.gz/" ../recipes/vx/info

.PHONY: dist
