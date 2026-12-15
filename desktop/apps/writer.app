# Writer (milestone 9b): the word processor. One of Voidix's own apps, so it is trusted (see apps/trusted) and runs as root, which
# lets it open and save a file wherever the Files app found it. Each document has a window of its own.
name    = Writer
command = /usr/bin/vwriter
icon    = vk:text
windows = many
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
