# Settings (milestone 9b): apps' internet and background, Wi-Fi, brightness and sound, power and the disk password. One of Voidix's
# own apps, so it is trusted (see apps/trusted) and runs as root: it changes the files in /etc/voidix and talks to the system's programs.
name    = Settings
command = /usr/bin/vsettings
icon    = vk:settings
windows = one
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
