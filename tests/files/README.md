# Files app tests

The Files app (`desktop/vapps/files.c`, program `vfiles`) is in two parts: the file work (`fops.c`, no window) and the window.

- `run-tests.sh` builds `fops.c` with the address and undefined-behaviour checkers and runs `fops-tests.c`: 107 checks (listing and
  sorting, unique names, copy, move, remove, links, the Trash with restore and its list, search in small steps, the rules about
  paths that may never be moved or removed, cancelling).
  Then `race-tests.c`: a second thread keeps swapping a folder for a link while the tree around it is copied, shared, moved and
  removed. Nothing outside may be touched. Without the sanitizers' libraries (Voidix) the first undefined step stops the program.
- `ui/check.sh` runs the window in the headless compositor (`tests/vcomp-headless/hh`, dev root `/home/claude/build/vroot`, see
  `tests/sandbox`) on a fake home folder made by `ui/setup.sh`, with a fake launch socket (`ui/launcher-fake.py`) that logs what the
  app asked for. The scripts in `ui/scripts` click and type (`hh` script lines: `MS click X Y`, `rclick`, `key CODE`, `chord K1 K2`,
  `type TEXT`, `wheel N`, `shot FILE.ppm`; click coordinates are the window's logical pixels + (220, 110)):
  `fi4` copy, cut, paste, Trash, restore, new folder, rename; `fi6` opening files in each kind of app (root app: in place; trusted
  or sandboxed app: a copy in Downloads), the Open with dialog, an error from the launcher, a link that leads outside the home
  folder, the right-click menus; `fi7` delete for good and empty the Trash (with their confirmations); `fi8` the progress window and
  Cancel (2 GB file); `fi9` keyboard, standard folders cannot be trashed or renamed, hidden files, search; `fi10` a folder with
  20000 files (`MANY=1`). The check script looks at the fake home and the launcher's log afterwards and prints ok / FAIL.
- `drag.sh` (hh, 8 checks): dragging rows onto folder rows, sidebar places, the path and the Trash; Esc cancels. `box.sh` (hh, 9
  checks): box select from a row's blank part or empty space, Ctrl flips, Shift adds, Esc, the list scrolling under a held box,
  a box then a drag. Both take the build folder from `B` (default `~/vwork/plain`).
