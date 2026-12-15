# Snipping (milestone 9b): pictures of the screen, an area or all of it, saved in Gallery/Pictures/Screenshots and copied. Started
# by Windows + Shift + S (the compositor starts it) or from the home menu. One of Voidix's own apps, so it is trusted (see
# apps/trusted) and runs as root; the compositor lets only this app take pictures of the screen.
name    = Snipping
command = /usr/bin/vsnip
icon    = vk:snip
windows = one
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
