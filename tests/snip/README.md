# Snipping app tests (headless)

The Snipping app (`desktop/vapps/snip.c`, `vsnip`) and the compositor's capture feature (`desktop/vcomp/capture.c`,
protocol `desktop/protocol/voidix-capture-v1.xml`) run in the headless compositor `tests/vcomp-headless/hh`. In hh the
"GPU read-back" is replaced by a stand-in that draws the scene without the asking client's windows (`hh_grab`), and every
picture it hands out is also written to `/work/grab-N.ppm`, so the tests can compare the saved PNG with exactly the
part of the frozen screen it should be.

- `build-hh.sh`: copies `desktop/` and `tests/vcomp-headless/` into the dev root (`/home/claude/build/vroot`, see `tests/sandbox`)
  and builds `hh` there (needed after every change in `desktop/vcomp`). `vsnip` itself is built in the dev root with
  `dr 'cd /src/desktop && make -s DEPS=/usr CC=cc CFLAGS="-O1 -g" vapps/vsnip'`.
- `run.sh SCRIPT SECS MODE`: starts hh at 2880x1800 (scale 2), a stand-in for vinit's launch socket (`launcher.py`: really starts
  `vsnip` when the compositor sends `launch snipping`) and the script. Modes: `key` (a Writer window as backdrop; the script
  presses Windows + Shift + S), `win` (vsnip started at once, as from the home menu), `deny` (the compositor's real rule:
  only the app "snipping" in its control group may ask; a plain process is refused).
- `scripts/s1..s4.txt`: `MS command` lines (`chord`, `key`, `move`, `down`, `up`, `click`, `shot`, `clipsave`, `quit`). Click and
  move positions are logical pixels (the screen is 1440x900 logical).
- `check.sh [N ...]`: runs the scripts and checks: the saved PNG is exactly the dragged part of the frozen screen (`pngcheck.py`
  decodes the PNG with zlib), the clipboard PNG (`clipsave`) is byte-identical to the file, the app quits by itself after a snip
  started by the keys, Esc saves nothing and the overlay is gone, the file counter (`Screenshot 1.png`, `2.png`), the window's
  Full screen and Area buttons and the 3 s delay, and the refusal of other programs. 17 checks, all ok.
- Not testable here: the real GPU read-back (`gpu_read_picture`, `grab_screen` in `vcomp/main.c`), the real launch through vinit,
  the real control-group rule, how the flash looks, the home-menu entry.
- Careful: `run.sh` ends with `pkill -f /work/vsnip`; do not put that text in the command line of your own shell command.
