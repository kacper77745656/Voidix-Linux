# The test window that stops answering the compositor for 40 seconds after it starts, to try the "(not responding)" mark and
# the close button that ends a stuck app. After 40 seconds it answers again and the mark goes away. Test only (tests/apps/install.sh).
name    = Test window (stuck)
command = /usr/bin/vtestwin win stuck 480 280 7a2a2a --secs 36000 --no-pong 40 --app-id testwin-frozen --title "Stuck test window"
icon    = vk:app
