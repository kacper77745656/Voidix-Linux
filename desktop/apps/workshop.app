# Workshop: one manager Claude that runs a team of Claudes. Like Terminal it is trusted (desktop/apps/trusted) and runs as root,
# because its Claudes work on the user's files and build Voidix (kits, vx, mounting), and it has the whole processor. Apps puts it
# on /etc/voidix/background, so the team keeps working while the window is hidden. When the window closes, everybody stops.
name     = Workshop
command  = /usr/bin/vworkshop
icon     = /usr/share/workshop/workshop.png
windows  = one
user     = root
titlebar = app
cpu      = all
