# Spreadsheet (2026-11-24, maintainer: a lightweight spreadsheet like Excel): formulas, cell formatting, sort and filter, charts;
# saves .vxs, exports .xlsx. One of Voidix's own apps, so it is trusted (see apps/trusted) and runs as root, like Writer, so it
# opens and saves a file wherever the Files app found it. Each document has a window of its own.
name    = Spreadsheet
command = /usr/bin/vspreadsheet
icon    = vk:sheet
windows = many
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
