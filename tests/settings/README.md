# Settings app tests (headless)

Settings (`desktop/vapps/settings.c`) runs in the headless compositor `tests/vcomp-headless/hh` with fake
sockets for vpower and vwifi (`fakes.py`, they log every command to `socks/log.txt`). `pages.sh` also has a stand-in for
`vdiskpw`.

- `pages.sh`: Wi-Fi scan, join and forget, the sleep and lock times, power saver, sound switches, the apps' background
  switch and trust question, and the disk-password form (wrong, different, too short, right). It checks what the
  stand-ins received and what was written. Clicks are on a 1036x640 window. About 9 seconds.
- `net-live.sh`: an app's internet switch while the app is open.
- `look-page.sh`: the wallpaper and bar pages together with the real shell.
- The real password change is tested in `tests/vdiskpw` (cryptsetup images, crash at every write).
