# Activity (maintainer, 2026-11-14): the task manager. CPU, memory, disk, network, GPU and temperature for the whole laptop, and CPU,
# memory and disk per app and per Voidix service; ends an app. Started by Ctrl+Shift+Esc (the compositor starts it) or from the
# home menu. One of Voidix's own apps, so it is trusted (see apps/trusted) and runs as root: it reads every process's numbers
# (/proc/PID/smaps_rollup and io need that) and ends apps through their control groups.
name    = Activity
command = /usr/bin/vactivity
icon    = vk:activity
windows = one
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
