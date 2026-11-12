# The test window of the laptop round (milestone 7, step 8): a plain coloured window with a white marker at the top left and a
# yellow one at the bottom right. Keys in it: M maximise or restore, F full screen or back, N minimise, Q quit.
# Launch it more than once to get several windows. Test only: not installed with the desktop (tests/apps/install.sh).
name    = Test window
command = /usr/bin/vtestwin win test 480 280 2a5a8a --secs 36000 --app-id testwin --title "Test window"
icon    = vk:app
windows = many
