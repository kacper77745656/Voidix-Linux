# Voidix desktop programs (milestone 7): vcomp (the compositor), vshell (the desktop shell; its drawing library is vkit) and
# our own apps (vapps). The test windows vtestwin and vglwin are not part of the package any more: they
# are built from tests/ with `make test-progs`, for the tests in the workspace only.
# Needs libinput, libevdev, mtdev, libudev-zero, libwayland (with
# libffi; wayland-scanner and expat at build time) and Mesa (EGL, OpenGL ES, GBM; milestone 8) from the Voidix packages.
# Text, PNG and zip use our own code (vcomp/ttf.c, vkit/vk_z.c; FreeType, HarfBuzz and zlib until 2026-12-06). The Inter font files are the package inter-font.
#   make                      build with the system compiler
#   make DESTDIR=... install
#   make dist                 reproducible source archive for recipes/voidix-desktop
#   make test-progs           vtestwin and vglwin (only in the repository, not from the source archive)
CC      ?= cc
CFLAGS  ?= -O2
DEPS    ?= /usr
# The Spleen font and the UK key table come from core/lib (in the source archive: ./lib).
CORELIB := $(firstword $(wildcard ../core/lib lib))
# The Terminal app uses the rescue terminal's screen model (core/vterm/term.c; in the source archive: ./lib/term.c).
TERMDIR := $(firstword $(patsubst %/term.c,%,$(wildcard ../core/vterm/term.c lib/term.c)))
# The recorders speak vaudio's protocol (core/vaudio/proto.h) and V-Music shares its peak limiter (limit.h; in the source archive: ./lib/vaudio).
VAUDIODIR := $(firstword $(patsubst %/vaudio/proto.h,%,$(wildcard ../core/vaudio/proto.h lib/vaudio/proto.h)))
SCANNER ?= $(DEPS)/bin/wayland-scanner
CPPFLAGS += -I$(DEPS)/include -I$(CORELIB) -Ivcomp -Ivkit -Ivshell
WARN     = -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11

# SYS_PROGS are the package voidix-desktop. The others are apps like any other since 2026-12-24: Apps installs and removes them, and
# recipes/voidix-apps packs them as its downloads.
SYS_PROGS = vcomp/vcomp vshell/vshell vapps/vsettings vapps/vfiles vapps/vactivity vapps/vterminal vapps/vstore
APP_PROGS = vapps/vwriter vapps/vsnip vapps/vspreadsheet vapps/vdatabase vapps/vimage vapps/vpdf vapps/vmedia vapps/vmusic vapps/vworkshop
PROGS = $(SYS_PROGS) $(APP_PROGS)
TEST_PROGS = vtestwin/vtestwin vglwin/vglwin

all: $(PROGS)
system-progs: $(SYS_PROGS)
app-progs: $(APP_PROGS)
test-progs: $(TEST_PROGS)

%.o: %.c $(wildcard vcomp/*.h vkit/*.h vshell/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

# The xdg-shell protocol file is ours (a copy of the published one); the C code for it is made at build time.
vcomp/xdg-shell-server-protocol.h: protocol/xdg-shell.xml
	$(SCANNER) server-header $< $@
vcomp/xdg-shell-protocol.c: protocol/xdg-shell.xml
	$(SCANNER) private-code $< $@
vcomp/xdg-shell-protocol.o: vcomp/xdg-shell-protocol.c vcomp/xdg-shell-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# The window-decoration protocol (who draws the title bar), also a copy of the published file.
vcomp/xdg-decoration-server-protocol.h: protocol/xdg-decoration-unstable-v1.xml
	$(SCANNER) server-header $< $@
vcomp/xdg-decoration-protocol.c: protocol/xdg-decoration-unstable-v1.xml
	$(SCANNER) private-code $< $@
vcomp/xdg-decoration-protocol.o: vcomp/xdg-decoration-protocol.c vcomp/xdg-decoration-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# Pictures from apps in GPU memory (linux-dmabuf), also a copy of the published file.
vcomp/linux-dmabuf-v1-server-protocol.h: protocol/linux-dmabuf-v1.xml
	$(SCANNER) server-header $< $@
vcomp/linux-dmabuf-v1-protocol.c: protocol/linux-dmabuf-v1.xml
	$(SCANNER) private-code $< $@
vcomp/linux-dmabuf-v1-protocol.o: vcomp/linux-dmabuf-v1-protocol.c vcomp/linux-dmabuf-v1-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# Cropping and scaling of an app's picture (viewporter), also a copy of the published file.
vcomp/viewporter-server-protocol.h: protocol/viewporter.xml
	$(SCANNER) server-header $< $@
vcomp/viewporter-protocol.c: protocol/viewporter.xml
	$(SCANNER) private-code $< $@
vcomp/viewporter-protocol.o: vcomp/viewporter-protocol.c vcomp/viewporter-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# The desktop shell's private protocol (ours), see protocol/voidix-shell-v1.xml.
vcomp/voidix-shell-v1-server-protocol.h: protocol/voidix-shell-v1.xml
	$(SCANNER) server-header $< $@
vcomp/voidix-shell-v1-protocol.c: protocol/voidix-shell-v1.xml
	$(SCANNER) private-code $< $@
vcomp/voidix-shell-v1-protocol.o: vcomp/voidix-shell-v1-protocol.c vcomp/voidix-shell-v1-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# The Snipping app's screen-picture protocol (ours), see protocol/voidix-capture-v1.xml.
vcomp/voidix-capture-v1-server-protocol.h: protocol/voidix-capture-v1.xml
	$(SCANNER) server-header $< $@
vcomp/voidix-capture-v1-protocol.c: protocol/voidix-capture-v1.xml
	$(SCANNER) private-code $< $@
vcomp/voidix-capture-v1-protocol.o: vcomp/voidix-capture-v1-protocol.c vcomp/voidix-capture-v1-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# Opening dropped files (ours), see protocol/voidix-drop-v1.xml.
vcomp/voidix-drop-v1-server-protocol.h: protocol/voidix-drop-v1.xml
	$(SCANNER) server-header $< $@
vcomp/voidix-drop-v1-protocol.c: protocol/voidix-drop-v1.xml
	$(SCANNER) private-code $< $@
vcomp/voidix-drop-v1-protocol.o: vcomp/voidix-drop-v1-protocol.c vcomp/voidix-drop-v1-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# Scrolling on the GPU (ours), see protocol/voidix-scroll-v1.xml.
vcomp/voidix-scroll-v1-server-protocol.h: protocol/voidix-scroll-v1.xml
	$(SCANNER) server-header $< $@
vcomp/voidix-scroll-v1-protocol.c: protocol/voidix-scroll-v1.xml
	$(SCANNER) private-code $< $@
vcomp/voidix-scroll-v1-protocol.o: vcomp/voidix-scroll-v1-protocol.c vcomp/voidix-scroll-v1-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
# Pinching on the touchpad (pointer-gestures), also a copy of the published file.
vcomp/pointer-gestures-unstable-v1-server-protocol.h: protocol/pointer-gestures-unstable-v1.xml
	$(SCANNER) server-header $< $@
vcomp/pointer-gestures-unstable-v1-protocol.c: protocol/pointer-gestures-unstable-v1.xml
	$(SCANNER) private-code $< $@
vcomp/pointer-gestures-unstable-v1-protocol.o: vcomp/pointer-gestures-unstable-v1-protocol.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vcomp/gesture.o: vcomp/pointer-gestures-unstable-v1-server-protocol.h
# The mouse in games (relative-pointer and pointer-constraints), also copies of the published files.
vcomp/%-unstable-v1-server-protocol.h: protocol/%-unstable-v1.xml
	$(SCANNER) server-header $< $@
vcomp/%-unstable-v1-protocol.c: protocol/%-unstable-v1.xml
	$(SCANNER) private-code $< $@
HOLD_PROTO = vcomp/relative-pointer-unstable-v1-protocol vcomp/pointer-constraints-unstable-v1-protocol
$(HOLD_PROTO:=.o): %.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vcomp/hold.o: vcomp/relative-pointer-unstable-v1-server-protocol.h vcomp/pointer-constraints-unstable-v1-server-protocol.h
# Which Wayland surface shows which X11 window (Xwayland), also a copy of the published file.
vcomp/xwayland-shell-v1-server-protocol.h: protocol/xwayland-shell-v1.xml
	$(SCANNER) server-header $< $@
vcomp/xwayland-shell-v1-protocol.c: protocol/xwayland-shell-v1.xml
	$(SCANNER) private-code $< $@
vcomp/xwayland-shell-v1-protocol.o: vcomp/xwayland-shell-v1-protocol.c vcomp/xwayland-shell-v1-server-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vcomp/srv.o vcomp/xdg.o vcomp/seat.o vcomp/wm.o vcomp/anim.o vcomp/panel.o vcomp/sub.o vcomp/dmabuf.o vcomp/viewport.o vcomp/dbg.o vcomp/apps.o vcomp/capture.o vcomp/scroll.o vcomp/gesture.o vcomp/hold.o vcomp/drop.o vcomp/xwayland.o vcomp/main.o: vcomp/viewporter-server-protocol.h vcomp/linux-dmabuf-v1-server-protocol.h vcomp/xdg-shell-server-protocol.h vcomp/xdg-decoration-server-protocol.h vcomp/voidix-shell-v1-server-protocol.h vcomp/voidix-capture-v1-server-protocol.h vcomp/voidix-scroll-v1-server-protocol.h vcomp/voidix-drop-v1-server-protocol.h vcomp/xwayland-shell-v1-server-protocol.h

# The same protocol seen from the client side: vshell.
vshell/voidix-shell-v1-client-protocol.h: protocol/voidix-shell-v1.xml
	$(SCANNER) client-header $< $@
vshell/voidix-shell-v1-protocol.c: protocol/voidix-shell-v1.xml
	$(SCANNER) private-code $< $@
vshell/voidix-shell-v1-protocol.o: vshell/voidix-shell-v1-protocol.c vshell/voidix-shell-v1-client-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
VSHELL_OBJS = vshell/main.o vshell/panel.o vshell/data.o vshell/bar.o vshell/home.o vshell/quick.o vshell/cards.o vshell/ctx.o vshell/preview.o vshell/ask.o
VKIT_OBJS = vkit/vk_gfx.o vkit/vk_icon.o vkit/vk_png.o vkit/vk_jpeg.o vkit/vk_text.o vkit/vk_key.o vkit/vk_z.o vkit/vk_str.o vkit/vk_dmg.o vkit/vk_page.o vkit/vk_scale.o
$(VSHELL_OBJS) $(VKIT_OBJS): vshell/voidix-shell-v1-client-protocol.h

vcomp/spleen.o: $(CORELIB)/font_spleen16x32.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ $<

vcomp/vcomp: vcomp/wp_palette.o vcomp/main.o vcomp/kms.o vcomp/link.o vcomp/input.o vcomp/draw.o vcomp/look.o vcomp/text.o vcomp/ttf.o vcomp/srv.o vcomp/xdg.o vcomp/seat.o vcomp/wm.o vcomp/anim.o vcomp/panel.o \
		vcomp/sub.o vcomp/dmabuf.o vcomp/viewport.o vcomp/dbg.o vcomp/apps.o vcomp/capture.o vcomp/scroll.o vcomp/gesture.o vcomp/hold.o vcomp/drop.o vcomp/xwayland.o vcomp/keymap_gb.o vcomp/keymap_us.o vcomp/gpu.o vcomp/devnode.o vcomp/gpu_text.o vcomp/linux-dmabuf-v1-protocol.o vcomp/viewporter-protocol.o vcomp/xdg-shell-protocol.o vcomp/xdg-decoration-protocol.o vcomp/voidix-shell-v1-protocol.o vcomp/voidix-capture-v1-protocol.o vcomp/voidix-scroll-v1-protocol.o vcomp/voidix-drop-v1-protocol.o vcomp/pointer-gestures-unstable-v1-protocol.o $(HOLD_PROTO:=.o) vcomp/xwayland-shell-v1-protocol.o vcomp/spleen.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-server -linput -lEGL -lGLESv2 -lgbm -lxcb -lxcb-composite -lxcb-xfixes -lxcb-res -lpthread -lm

vshell/vshell: $(VSHELL_OBJS) $(VKIT_OBJS) vshell/voidix-shell-v1-protocol.o vcomp/text.o vcomp/ttf.o vcomp/draw.o vcomp/look.o vcomp/spleen.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm

# vtestwin: the test client of the benches (tests/wl/wltest.c), built like any app from the published protocol files.
VTW_SRC := ../tests/wl/wltest.c
vtestwin/xdg-shell-client-protocol.h: protocol/xdg-shell.xml
	mkdir -p vtestwin && $(SCANNER) client-header $< $@
vtestwin/xdg-shell-protocol.c: protocol/xdg-shell.xml
	mkdir -p vtestwin && $(SCANNER) private-code $< $@
vtestwin/xdg-decoration-unstable-v1-client-protocol.h: protocol/xdg-decoration-unstable-v1.xml
	mkdir -p vtestwin && $(SCANNER) client-header $< $@
vtestwin/xdg-decoration-protocol.c: protocol/xdg-decoration-unstable-v1.xml
	mkdir -p vtestwin && $(SCANNER) private-code $< $@
vtestwin/%.o: vtestwin/%.c vtestwin/xdg-shell-client-protocol.h vtestwin/xdg-decoration-unstable-v1-client-protocol.h
	$(CC) $(CPPFLAGS) -Ivtestwin $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vtestwin/main.o: $(VTW_SRC) vtestwin/xdg-shell-client-protocol.h vtestwin/xdg-decoration-unstable-v1-client-protocol.h
	mkdir -p vtestwin && $(CC) $(CPPFLAGS) -Ivtestwin $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vtestwin/vtestwin: vtestwin/main.o vtestwin/xdg-shell-protocol.o vtestwin/xdg-decoration-protocol.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client

# vglwin: the GL test window (tests/gl/glwin.c: OpenGL ES through Mesa's Wayland support).
vglwin/xdg-shell-client-protocol.h: protocol/xdg-shell.xml
	mkdir -p vglwin && $(SCANNER) client-header $< $@
vglwin/xdg-shell-protocol.c: protocol/xdg-shell.xml
	mkdir -p vglwin && $(SCANNER) private-code $< $@
vglwin/xdg-shell-protocol.o: vglwin/xdg-shell-protocol.c vglwin/xdg-shell-client-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vglwin/main.o: ../tests/gl/glwin.c vglwin/xdg-shell-client-protocol.h
	$(CC) $(CPPFLAGS) -Ivglwin $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vglwin/vglwin: vglwin/main.o vglwin/xdg-shell-protocol.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-egl -lwayland-client -lEGL -lGLESv2 -lm

# vapps: our own apps (milestone 9b): the window and widget code (vwin, vui) shared by Settings and the others, on libwayland
# and vkit. The protocol files are the same published copies as above.
vapps/xdg-shell-client-protocol.h: protocol/xdg-shell.xml
	$(SCANNER) client-header $< $@
vapps/xdg-shell-protocol.c: protocol/xdg-shell.xml
	$(SCANNER) private-code $< $@
vapps/xdg-decoration-unstable-v1-client-protocol.h: protocol/xdg-decoration-unstable-v1.xml
	$(SCANNER) client-header $< $@
vapps/xdg-decoration-protocol.c: protocol/xdg-decoration-unstable-v1.xml
	$(SCANNER) private-code $< $@
vapps/voidix-capture-v1-client-protocol.h: protocol/voidix-capture-v1.xml
	$(SCANNER) client-header $< $@
vapps/voidix-capture-v1-protocol.c: protocol/voidix-capture-v1.xml
	$(SCANNER) private-code $< $@
vapps/voidix-drop-v1-client-protocol.h: protocol/voidix-drop-v1.xml
	$(SCANNER) client-header $< $@
vapps/voidix-drop-v1-protocol.c: protocol/voidix-drop-v1.xml
	$(SCANNER) private-code $< $@
vapps/voidix-scroll-v1-client-protocol.h: protocol/voidix-scroll-v1.xml
	$(SCANNER) client-header $< $@
vapps/voidix-scroll-v1-protocol.c: protocol/voidix-scroll-v1.xml
	$(SCANNER) private-code $< $@
vapps/pointer-gestures-unstable-v1-client-protocol.h: protocol/pointer-gestures-unstable-v1.xml
	$(SCANNER) client-header $< $@
vapps/pointer-gestures-unstable-v1-protocol.c: protocol/pointer-gestures-unstable-v1.xml
	$(SCANNER) private-code $< $@
VAPPS_GEN = vapps/pointer-gestures-unstable-v1-client-protocol.h vapps/xdg-shell-client-protocol.h vapps/xdg-decoration-unstable-v1-client-protocol.h vapps/voidix-capture-v1-client-protocol.h vapps/voidix-scroll-v1-client-protocol.h vapps/voidix-drop-v1-client-protocol.h
vapps/%.o: vapps/%.c $(VAPPS_GEN) vcomp/look.h $(wildcard vapps/*.h vkit/*.h)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) $(WARN) -c -o $@ $<
vapps/xdg-shell-protocol.o: vapps/xdg-shell-protocol.c $(VAPPS_GEN)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vapps/xdg-decoration-protocol.o: vapps/xdg-decoration-protocol.c $(VAPPS_GEN)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vapps/voidix-capture-v1-protocol.o: vapps/voidix-capture-v1-protocol.c $(VAPPS_GEN)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vapps/voidix-drop-v1-protocol.o: vapps/voidix-drop-v1-protocol.c $(VAPPS_GEN)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vapps/voidix-scroll-v1-protocol.o: vapps/voidix-scroll-v1-protocol.c $(VAPPS_GEN)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
vapps/pointer-gestures-unstable-v1-protocol.o: vapps/pointer-gestures-unstable-v1-protocol.c $(VAPPS_GEN)
	$(CC) $(CPPFLAGS) -Ivapps $(CFLAGS) -Wall -std=gnu11 -c -o $@ $<
VWIN_LIB = vcomp/look.o vapps/vwin.o vapps/xdg-shell-protocol.o vapps/xdg-decoration-protocol.o vapps/voidix-scroll-v1-protocol.o vapps/voidix-drop-v1-protocol.o vapps/pointer-gestures-unstable-v1-protocol.o
VAPPS_LIB = $(VWIN_LIB) vapps/vui.o $(VKIT_OBJS) vcomp/text.o vcomp/ttf.o vcomp/draw.o vcomp/spleen.o
$(VKIT_OBJS): vshell/voidix-shell-v1-client-protocol.h
vapps/vsettings: vapps/settings.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
vapps/vfiles: vapps/files.o vapps/fops.o vapps/media.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lblkid -lm
vapps/vwriter: vapps/writer.o vapps/wdoc.o vapps/wdocx.o vapps/steps.o vapps/vzip.o vapps/fops.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
vapps/vsformula.o: vapps/vsformula.def
vapps/vspreadsheet: vapps/spreadsheet.o vapps/vsheet.o vapps/vsformula.o vapps/vdocapp.o vapps/steps.o vapps/vzip.o vapps/fops.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
vapps/vdatabase: vapps/database.o vapps/vbase.o vapps/vdocapp.o vapps/steps.o vapps/vzip.o vapps/fops.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
# Screen Recorder: the GPU's H.264 encoder through VA-API (libva); headers, MP4 and FLAC are our own (vapps/rec_*.c).
REC_OBJS = vapps/rec_video.o vapps/rec_h264.o vapps/rec_mp4.o vapps/rec_flac.o vapps/rec_sound.o
vapps/rec_flac.o vapps/rec_video.o vapps/studio_io.o: vapps/rec_flac.h
vapps/vmedia.o vapps/studio_io.o: vapps/studio_io.h
vapps/arrange.o: vapps/studio_dsp.h
ifeq ($(VMEDIA_SYSTEM),1)
vapps/vmedia.o: CPPFLAGS += -DVMEDIA_SYSTEM -DVMEDIA_PRINT -DVMEDIA_LAME -I/usr/include/lame
vapps/music_project.o: CPPFLAGS += -DVMEDIA_SYSTEM
vapps/vmedia: /usr/lib/libmp3lame.a
else
ifneq ($(wildcard ../audio/vmedia-print),)
vapps/vmedia.o: CPPFLAGS += -DVMEDIA_PRINT
vapps/vmedia.o: ../audio/vmedia-print
endif
ifneq ($(wildcard ../audio/libmp3lame.a),)
vapps/vmedia.o: CPPFLAGS += -DVMEDIA_LAME -I../audio
vapps/vmedia.o: ../audio/lame.h
vapps/vmedia: ../audio/libmp3lame.a
endif
endif
vapps/vmedia.o: vapps/guitar_pick.h vapps/studio_undo.h vapps/studio_wave.h vapps/guitar_live.h vapps/guitar_panel.h vapps/guitar.h vapps/studio_mp3.h vapps/studio_loops.h vapps/studio_bank.h
vapps/vmedia.o vapps/music_project.o: vapps/studio_patches.h
vapps/snip.o: vapps/rec_sound.h vapps/rec_video.h vapps/rec_mp4.h vapps/rec_flac.h
vapps/rec_sound.o: vapps/rec_sound.c vapps/rec_sound.h $(VAUDIODIR)/vaudio/proto.h
	$(CC) $(CPPFLAGS) -I$(VAUDIODIR) $(CFLAGS) $(WARN) -c -o $@ $<
vapps/vsnip: vapps/snip.o vapps/voidix-capture-v1-protocol.o $(REC_OBJS) $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lva -lva-drm -lm
AUDIO_DEPS ?= $(DEPS)
vapps/stretch.o vapps/file_tags.o: vapps/%.o: vapps/%.cpp
	$(CXX) -I$(AUDIO_DEPS)/include $(CFLAGS) -std=c++17 -Wall -c -o $@ $<
vapps/stretch.o: vapps/voidengine.h vapps/void_formants.h vapps/void_fft.h
vapps/stretch.o vapps/music.o vapps/mediafx.o: vapps/stretch.h
vapps/vmedia.o vapps/mediafx.o vapps/music_project.o: vapps/mediafx.h
vapps/music.o: vapps/music_room.h vapps/music_loudness.h vapps/music_albums.h vapps/music_history.h vapps/music_listening.h vapps/music_text.h vapps/music_vinyl.h vapps/music_views.h vapps/music_tags.h vapps/music_glow.h vapps/music_library.h vapps/music_folders.h vapps/music_tools.h vapps/music_engine.h vapps/music_timing.h vapps/music_lyrics.h
vapps/mediafx.o: vapps/music_timing.h
vapps/music_library.o: vapps/music_library.h
vapps/music.o vapps/music_audio.o: CPPFLAGS += $(MUSIC_CFLAGS)
vapps/music.o: CPPFLAGS += -I$(VAUDIODIR)
vapps/music.o: $(VAUDIODIR)/vaudio/limit.h
# V-Media's songs play in V-Music through V-Media's own mixing.
vapps/music.o vapps/music_project.o: vapps/music_project.h
vapps/music_project.o: CPPFLAGS += $(MUSIC_CFLAGS)
vapps/vmusic: vapps/file_tags.o vapps/stretch.o vapps/music.o vapps/music_audio.o vapps/music_library.o vapps/music_project.o vapps/mediafx.o vapps/arrange.o vapps/project.o vapps/editwav.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib $(MUSIC_LDFLAGS) -L$(AUDIO_DEPS)/lib -ltag -lwayland-client -lasound -lavfilter -lavformat -lavcodec -lswresample -lavutil -pthread -lstdc++ -lm
vapps/studio_io.o: $(VAUDIODIR)/vaudio/proto.h
vapps/studio_io.o: CPPFLAGS += -I$(VAUDIODIR)
vapps/vmedia.o vapps/arrange.o vapps/project.o vapps/studio_io.o vapps/music_project.o: vapps/arrange.h
vapps/music.o vapps/music_audio.o vapps/music_project.o vapps/vmedia.o: vapps/music_audio.h
vapps/vmedia: vapps/stretch.o vapps/vmedia.o vapps/studio_io.o vapps/music_audio.o vapps/rec_flac.o vapps/mediafx.o vapps/arrange.o vapps/project.o vapps/editwav.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lasound -lavfilter -lavformat -lavcodec -lswresample -lavutil -pthread -lstdc++ -lm
vapps/store.o vapps/store_core.o vapps/store_job.o: vapps/store_core.h vkit/vk_grow.h
# Workshop (2026-12-28). Its tests: tests/workshop.
vapps/vworkshop: vapps/workshop.o vapps/workshop_text.o vapps/workshop_team.o vapps/workshop_json.o vapps/workshop_mcp.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
vapps/workshop.o: vapps/para.h vapps/workshop_text.h
vapps/workshop.o vapps/workshop_team.o vapps/workshop_mcp.o: vapps/workshop.h vapps/workshop_json.h
vapps/vstore: vapps/store.o vapps/store_core.o vapps/store_job.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
vapps/vactivity: vapps/activity.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm

# Only for the live system on the USB stick (apps-live/): not part of `all`, `install` or a kit.
vapps/installer.o vkit/vk_key.o vcomp/seat.o: $(wildcard ../core/lib/uk_keys.h ../core/lib/keyboard.h lib/uk_keys.h lib/keyboard.h)
vapps/vinstaller: vapps/installer.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
live-progs: vapps/vinstaller
install-live: live-progs
	install -Dm755 vapps/vinstaller $(DESTDIR)/usr/bin/vinstaller
	install -Dm644 apps-live/installer.app $(DESTDIR)/usr/share/apps/installer.app
	install -Dm644 apps-live/trusted $(DESTDIR)/usr/share/voidix/trusted.d/installer

CAIRO_CFLAGS ?= -I$(DEPS)/include/cairo
JPEG_CFLAGS ?=
JPEG_LIBS ?= -ljpeg
VIEWER_LCMS ?= 1
ifeq ($(VIEWER_LCMS),1)
vapps/viewimage.o: CPPFLAGS += -DVIEWER_LCMS
IMAGE_COLOR_LIB = -llcms2
endif
vapps/viewer.o vapps/viewpdf.o vapps/viewimage.o: vapps/viewer.h
vapps/viewpdf.o: CPPFLAGS += $(CAIRO_CFLAGS)
vapps/viewimage.o: CPPFLAGS += $(JPEG_CFLAGS)
VIEWER_LIB = vapps/viewer.o $(VWIN_LIB) vkit/vk_gfx.o vkit/vk_icon.o vkit/vk_text.o vkit/vk_key.o vkit/vk_dmg.o vkit/vk_page.o vkit/vk_scale.o vcomp/text.o vcomp/ttf.o
vapps/vimage: vapps/viewimage.o $(VIEWER_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lpng $(JPEG_LIBS) -lwebpdemux -lwebp $(IMAGE_COLOR_LIB) -lm
vapps/vpdf: vapps/viewpdf.o $(VIEWER_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lcairo -ldl -lm
vapps/terminal.o: vapps/terminal.c $(VAPPS_GEN) vcomp/look.h $(wildcard vapps/*.h vkit/*.h) $(TERMDIR)/term.h
	$(CC) $(CPPFLAGS) -Ivapps -I$(TERMDIR) $(CFLAGS) $(WARN) -c -o $@ $<
vapps/term.o: $(TERMDIR)/term.c $(TERMDIR)/term.h
	$(CC) $(CPPFLAGS) -I$(TERMDIR) $(CFLAGS) $(WARN) -c -o $@ $<
vapps/vterminal: vapps/terminal.o vapps/term.o $(VAPPS_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm

pack-wallpapers: wallpapers/pack.o vcomp/look.o vkit/vk_png.o vkit/vk_z.o vkit/vk_gfx.o vkit/vk_page.o vkit/vk_scale.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -lm

install: system-progs pack-wallpapers
	install -d $(DESTDIR)/usr/share/voidix/wallpapers
	./pack-wallpapers $(DESTDIR)/usr/share/voidix/wallpapers
	install -Dm755 vshell/vshell $(DESTDIR)/usr/bin/vshell
	install -Dm755 vcomp/vcomp $(DESTDIR)/usr/bin/vcomp
	install -Dm755 vapps/vsettings $(DESTDIR)/usr/bin/vsettings
	install -Dm644 apps/settings.app $(DESTDIR)/usr/share/apps/settings.app
	install -Dm755 vapps/vfiles $(DESTDIR)/usr/bin/vfiles
	install -Dm644 apps/files.app $(DESTDIR)/usr/share/apps/files.app
	install -Dm755 vapps/vstore $(DESTDIR)/usr/bin/vstore
	install -Dm644 apps/apps.app $(DESTDIR)/usr/share/apps/apps.app
	install -Dm755 vapps/vactivity $(DESTDIR)/usr/bin/vactivity
	install -Dm644 apps/activity.app $(DESTDIR)/usr/share/apps/activity.app
	install -Dm755 vapps/vterminal $(DESTDIR)/usr/bin/vterminal
	install -Dm644 apps/terminal.app $(DESTDIR)/usr/share/apps/terminal.app
	install -Dm644 services/vcomp $(DESTDIR)/usr/lib/voidix/services/vcomp
	install -Dm644 services/vshell $(DESTDIR)/usr/lib/voidix/services/vshell
	install -Dm644 services/xwayland $(DESTDIR)/usr/lib/voidix/services/xwayland
	install -Dm644 $(CORELIB)/LICENSE.spleen $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.spleen
	install -Dm644 protocol/LICENSE.xdg-shell $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.xdg-shell
	install -Dm644 protocol/LICENSE.xdg-decoration $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.xdg-decoration
	install -Dm644 protocol/LICENSE.linux-dmabuf $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.linux-dmabuf
	install -Dm644 protocol/LICENSE.viewporter $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.viewporter
	install -Dm644 protocol/LICENSE.pointer-gestures $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.pointer-gestures
	install -Dm644 protocol/LICENSE.relative-pointer $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.relative-pointer
	install -Dm644 protocol/LICENSE.pointer-constraints $(DESTDIR)/usr/share/licenses/voidix-desktop/LICENSE.pointer-constraints
	install -Dm644 apps/trusted $(DESTDIR)/usr/share/voidix/trusted.d/voidix-desktop

clean:
	rm -f pack-wallpapers $(PROGS) $(TEST_PROGS) vapps/vinstaller */*.o */pointer-gestures-*-protocol.[ch] vcomp/relative-pointer-*-protocol.[ch] vcomp/pointer-constraints-*-protocol.[ch] vapps/xdg-*-protocol.c vapps/xdg-*-client-protocol.h vtestwin/xdg-*-protocol.c vtestwin/xdg-*-client-protocol.h vglwin/xdg-*-protocol.c vglwin/xdg-*-client-protocol.h vcomp/xdg-*-protocol.c vcomp/xdg-*-server-protocol.h vcomp/linux-dmabuf-v1-protocol.c vcomp/linux-dmabuf-v1-server-protocol.h vcomp/viewporter-protocol.c vcomp/viewporter-server-protocol.h vcomp/voidix-shell-v1-protocol.c vcomp/voidix-shell-v1-server-protocol.h vshell/voidix-shell-v1-protocol.c vshell/voidix-shell-v1-client-protocol.h vcomp/voidix-capture-v1-protocol.c vcomp/voidix-capture-v1-server-protocol.h vapps/voidix-capture-v1-protocol.c vapps/voidix-capture-v1-client-protocol.h vcomp/voidix-scroll-v1-protocol.c vcomp/voidix-drop-v1-protocol.c vcomp/voidix-scroll-v1-server-protocol.h vcomp/voidix-drop-v1-server-protocol.h vapps/voidix-scroll-v1-protocol.c vapps/voidix-drop-v1-protocol.c vapps/voidix-scroll-v1-client-protocol.h vapps/voidix-drop-v1-client-protocol.h vcomp/xwayland-shell-v1-protocol.c vcomp/xwayland-shell-v1-server-protocol.h

VERSION = 0.137
dist:
	tar --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner \
		--exclude='*.o' --exclude=vcomp/vcomp --exclude='vcomp/xdg-shell-*' --exclude='vcomp/xdg-decoration-*' --exclude='vcomp/pointer-gestures-*' --exclude='vcomp/relative-pointer-*' --exclude='vcomp/pointer-constraints-*' --exclude='vapps/pointer-gestures-*' --exclude='vcomp/linux-dmabuf-*' --exclude='vcomp/viewporter-*' --exclude='vcomp/xwayland-shell-v1-*' --exclude=vshell/vshell --exclude='vshell/voidix-shell-v1-*' --exclude='vapps/xdg-*' --exclude=vapps/vsettings --exclude=vapps/vfiles --exclude=vapps/vwriter --exclude=vapps/vspreadsheet --exclude=vapps/vdatabase --exclude=vapps/vsnip --exclude=vapps/vactivity --exclude=vapps/vterminal --exclude='vcomp/voidix-shell-v1-*' --exclude='vcomp/voidix-capture-v1-*' --exclude='vapps/voidix-capture-v1-*' --exclude='vcomp/voidix-scroll-v1-*' --exclude='vcomp/voidix-drop-v1-*' --exclude='vapps/voidix-scroll-v1-*' --exclude='vapps/voidix-drop-v1-*' \
		--exclude=vapps/vimage --exclude=vapps/vpdf --exclude=vapps/vmedia --exclude=vapps/vmusic --exclude=vapps/vstore --exclude=vapps/vinstaller \
		--transform 's,^core/lib,lib,' --transform 's,^core/vterm,lib,' --transform 's,^core/vaudio,lib/vaudio,' --transform 's,^,voidix-desktop-$(VERSION)/,' \
		-cf - Makefile wallpapers vcomp vkit vshell vapps protocol services apps apps-live -C .. core/lib/font.h core/lib/font_spleen16x32.c core/lib/uk_keys.h core/lib/keyboard.h core/lib/LICENSE.spleen core/vterm/term.c core/vterm/term.h core/vaudio/proto.h core/vaudio/limit.h \
		| gzip -n9 > ../recipes/voidix-desktop/voidix-desktop-$(VERSION).tar.gz

.PHONY: all test-progs live-progs install install-live clean dist
