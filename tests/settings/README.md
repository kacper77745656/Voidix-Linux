# Settings app tests (headless)

Settings (`desktop/vapps/settings.c`) runs in the headless compositor `tests/vcomp-headless/hh` with fake
sockets for vpower and vwifi (`fakes.py`, they log every command to `socks/log.txt`) and a fake `vdiskpw`
(`vdiskpw-fake`, writes `old|new` to `socks/diskpw.txt`).

- `run.sh SCRIPT [SECS]` starts everything in the dev root `/home/claude/build/vroot` (see `tests/sandbox`),
  plays `SCRIPT` (a file in `/work`: `MS click X Y`, `type TEXT`, `key CODE`, `wheel N`, `shot FILE.ppm`...)
  and prints what the fakes received. Click coordinates are screenshot pixels; the app is shown at logical
  size (scale 2 is drawn but the screenshot is half size).
- `scripts/set1..9.txt`: Apps toggles and trust card (1-2), Wi-Fi scan/join/forget (3-4), the power page, idle
  chips and the disk-password form (5-9: wrong password, mismatch, success while the fake takes 1.5 s).
- The real password change is tested in `tests/vdiskpw` (cryptsetup images, crash at every write).
