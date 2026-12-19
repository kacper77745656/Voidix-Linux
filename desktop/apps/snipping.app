# Screen Recorder (Snipping until 2026-12-19; the id stays "snipping"): pictures of the screen (Gallery/Pictures/Screenshots,
# also copied), videos of the whole screen (Gallery/Videos/Recordings) and recordings of the sound playing (Gallery/Audio/
# Recordings). Started by Windows + Shift + S (the compositor starts it) or from the home menu. One of Voidix's own apps, so it
# is trusted (see apps/trusted) and runs as root; the compositor lets only this app take pictures of the screen or record it,
# and vaudio lets root listen to the mix.
name = Screen Recorder
command = /usr/bin/vsnip
icon    = vk:snip
windows = one
user    = root
# it draws its own top row with the window buttons (the look redesign, 2026-12-15: no title strip)
titlebar = app
