# Database (2026-11-24, maintainer: a lightweight database like Access): tables with typed fields, a form for one record at a
# time, search / filter / sort and saved views; saves .vxb, exports a table as .csv. One of Voidix's own apps, so it is trusted
# (see apps/trusted) and runs as root, like Writer. Each database has a window of its own.
name    = Database
command = /usr/bin/vdatabase
icon    = vk:database
windows = many
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
