# Voidix core programs: vunlock (boot file), vinit, vlog, vterm, and the
# network programs (vwifi + the wifi command) and vpower (lid, power button,
# volume and brightness keys, and the sound settings at start-up).
#   make                  build everything with the system compiler
#   make DESTDIR=... install
#   make luks-tool        workspace helper for tests and the image builder
CC      ?= cc
CFLAGS  ?= -O2
DEPS    ?= /usr
CPPFLAGS += -I$(DEPS)/include -Ilib -Iluks
# The clock is never set earlier than this at start-up (net/clock.h).
BUILD_TIME ?= $(shell date +%s)
CPPFLAGS += -DBUILD_TIME=$(BUILD_TIME)LL
WARN     = -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11
CRYPTO   = -L$(DEPS)/lib -l:libargon2.a -l:libtfpsacrypto.a -pthread

LIB      = lib/screen.o lib/kbd.o lib/font_spleen16x32.o
LUKS     = luks/json.o luks/crypto.o luks/luks2.o
NET      = net/netlink.o net/rtnl.o
WIFI     = wifi/wpa_crypto.o wifi/ie.o wifi/eapol.o wifi/nl80211.o wifi/sae.o wifi/chans.o
PSA      = -L$(DEPS)/lib -l:libtfpsacrypto.a -pthread

PROGS = vunlock/vunlock vinit/vinit vapp/vapp vlog/vlog vterm/vterm wifi/vwifi tools/wifi net/vdhcp net/vdns net/vtime power/vpower vdiskpw/vdiskpw vluks/vluks vaudio/vaudio vaudio/libasound_module_pcm_voidix.so vaudio/libasound_module_rate_voidix.so

all: $(PROGS)

%.o: %.c $(wildcard lib/*.h luks/*.h vunlock/*.h vinit/*.h vterm/*.h net/*.h wifi/*.h vaudio/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

# vunlock runs first, from the boot file, where there are no libraries: static.
vunlock/vunlock: vunlock/main.o vunlock/live.o vunlock/dm.o $(LIB) $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -static-pie -o $@ $^ $(CRYPTO) -lm

vinit/vinit: vinit/main.o vinit/service.o vinit/launch.o vinit/stop.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vapp/vapp: vapp/vapp.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vlog/vlog: vlog/main.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vterm/vterm: vterm/main.o vterm/term.o vterm/render.o vterm/lock.o $(LIB) $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -lutil -lm $(CRYPTO)

wifi/vwifi: wifi/vwifi.o $(WIFI) $(NET)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(PSA)

tools/wifi: tools/wifi.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

net/vdhcp: net/vdhcp.o $(NET)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

# TLS (Mbed TLS) for encrypted DNS and secure time.
TLS      = -L$(DEPS)/lib -l:libmbedtls.a -l:libmbedx509.a -l:libtfpsacrypto.a -pthread

net/vdns: net/vdns.o net/netlink.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(TLS)

net/vtime: net/vtime.o net/aes_siv.o $(NET)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(TLS) -lm

power/vpower: power/vpower.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -lm

# The sound mixer, and the ALSA plug-in apps load to talk to it (needs alsa-lib).
vaudio/vaudio: vaudio/vaudio.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -lasound

vaudio/libasound_module_pcm_voidix.so: vaudio/pcm_voidix.c vaudio/proto.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -DPIC -shared $(LDFLAGS) -o $@ $< -lasound

# The sample-rate converter apps load for music that is not 48000 Hz.
vaudio/libasound_module_rate_voidix.so: vaudio/rate_voidix.c vaudio/limit.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -DPIC -shared $(LDFLAGS) -o $@ $< -lasound -lm

# Changes the disk password (runs as root, from the Settings app).
vdiskpw/vdiskpw: vdiskpw/main.o $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(CRYPTO)

# Makes and opens encrypted disks (the installer).
vluks/vluks: vluks/main.o vunlock/dm.o $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(CRYPTO)

luks-tool: tools/luks-tool.o $(LUKS)
	$(CC) $(CFLAGS) $(LDFLAGS) -static -o $@ $^ $(CRYPTO)

wc-tool: tools/wc-tool.o wifi/wpa_crypto.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(PSA)

eapol-tool: tools/eapol-tool.o wifi/eapol.o wifi/ie.o wifi/wpa_crypto.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(PSA)

sae-tool: tools/sae-tool.o wifi/sae.o wifi/wpa_crypto.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(PSA)

siv-tool: tools/siv-tool.o net/aes_siv.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(PSA)

install: all
	install -Dm755 vunlock/vunlock $(DESTDIR)/usr/lib/voidix/vunlock
	install -Dm755 vinit/vinit $(DESTDIR)/usr/bin/vinit
	ln -sf vinit $(DESTDIR)/usr/bin/poweroff
	ln -sf vinit $(DESTDIR)/usr/bin/reboot
	install -Dm755 vapp/vapp $(DESTDIR)/usr/lib/voidix/vapp
	mkdir -p $(DESTDIR)/usr/lib32 $(DESTDIR)/usr/lib
	ln -sfn ../lib32/ld-linux.so.2 $(DESTDIR)/usr/lib/ld-linux.so.2
	install -Dm755 vlog/vlog $(DESTDIR)/usr/bin/vlog
	install -Dm755 vterm/vterm $(DESTDIR)/usr/bin/vterm
	install -Dm755 vterm/vterm-session $(DESTDIR)/usr/bin/vterm-session
	install -Dm644 services/vlog $(DESTDIR)/usr/lib/voidix/services/vlog
	install -Dm644 services/vterm $(DESTDIR)/usr/lib/voidix/services/vterm
	install -Dm755 wifi/vwifi $(DESTDIR)/usr/bin/vwifi
	install -Dm755 tools/wifi $(DESTDIR)/usr/bin/wifi
	install -Dm644 services/vwifi $(DESTDIR)/usr/lib/voidix/services/vwifi
	install -Dm755 net/vdhcp $(DESTDIR)/usr/bin/vdhcp
	install -Dm644 services/vdhcp $(DESTDIR)/usr/lib/voidix/services/vdhcp
	install -Dm755 net/vdns $(DESTDIR)/usr/bin/vdns
	install -Dm644 services/vdns $(DESTDIR)/usr/lib/voidix/services/vdns
	install -Dm755 net/vtime $(DESTDIR)/usr/bin/vtime
	install -Dm644 services/vtime $(DESTDIR)/usr/lib/voidix/services/vtime
	install -Dm755 power/vpower $(DESTDIR)/usr/bin/vpower
	install -Dm644 services/vpower $(DESTDIR)/usr/lib/voidix/services/vpower
	install -Dm755 vdiskpw/vdiskpw $(DESTDIR)/usr/bin/vdiskpw
	install -Dm755 vluks/vluks $(DESTDIR)/usr/lib/voidix/vluks
	install -Dm755 vaudio/vaudio $(DESTDIR)/usr/bin/vaudio
	install -Dm755 vaudio/libasound_module_pcm_voidix.so $(DESTDIR)/usr/lib/alsa-lib/libasound_module_pcm_voidix.so
	install -Dm755 vaudio/libasound_module_rate_voidix.so $(DESTDIR)/usr/lib/alsa-lib/libasound_module_rate_voidix.so
	install -Dm644 vaudio/asound.conf $(DESTDIR)/usr/etc/asound.conf
	install -Dm644 services/vaudio $(DESTDIR)/usr/lib/voidix/services/vaudio
	install -Dm755 update/vupdate $(DESTDIR)/usr/bin/vupdate
	install -Dm644 update/bootentry.py $(DESTDIR)/usr/lib/voidix/update/bootentry.py
	install -Dm644 update/parts.py $(DESTDIR)/usr/lib/voidix/update/parts.py
	install -Dm644 update/update.pub $(DESTDIR)/usr/lib/voidix/update/update.pub
	mkdir -p $(DESTDIR)/usr/share/terminfo
	tic -x -o $(DESTDIR)/usr/share/terminfo vterm/voidix.ti
	install -Dm644 lib/LICENSE.spleen $(DESTDIR)/usr/share/licenses/spleen/LICENSE

clean:
	rm -f $(PROGS) luks-tool wc-tool eapol-tool sae-tool siv-tool */*.o

# Reproducible source archive for recipes/voidix-core (refreshes its sha256).
VERSION = 0.65
dist:
	tar --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner \
		--exclude='*.o' --exclude=vunlock/vunlock --exclude=vinit/vinit --exclude=vapp/vapp --exclude=vlog/vlog --exclude=vterm/vterm --exclude=wifi/vwifi --exclude=tools/wifi --exclude=net/vdhcp --exclude=net/vdns --exclude=net/vtime --exclude=power/vpower --exclude=vdiskpw/vdiskpw --exclude=vluks/vluks --exclude=vaudio/vaudio --exclude='*.so' \
		--transform 's,^,voidix-core-$(VERSION)/,' -cf - Makefile lib luks vunlock vinit vapp vlog vterm services net wifi tools power vdiskpw vluks vaudio update \
		| gzip -n9 > ../recipes/voidix-core/voidix-core-$(VERSION).tar.gz
	sum=$$(sha256sum ../recipes/voidix-core/voidix-core-$(VERSION).tar.gz | cut -d' ' -f1); \
	sed -i "s/^sha256 *=.*/sha256      = $$sum/; s/^version *=.*/version     = $(VERSION)/; s/^source *=.*/source      = voidix-core-$(VERSION).tar.gz/" ../recipes/voidix-core/info

.PHONY: all install clean dist
