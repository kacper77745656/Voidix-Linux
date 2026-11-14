# Terminal (maintainer, 2026-11-14): the terminal app on the desktop, with tabs, copy and paste (Ctrl+Shift+C / Ctrl+Shift+V). One of
# Voidix's own apps, so it is trusted (see apps/trusted) and runs as root, like the rescue terminal (kits, vx, mounting). It
# draws its own top row (the tabs and the window buttons) and has the whole processor (cpu = all: a kit build started in it is
# as fast as in the rescue terminal). The kit puts it on /etc/voidix/background, so a command keeps
# running while its window is hidden.
name     = Terminal
command  = /usr/bin/vterminal
icon     = vk:terminal
windows  = one
user     = root
titlebar = app
cpu      = all
