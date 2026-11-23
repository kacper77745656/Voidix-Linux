# Helper scripts from Claude's cloud workspace

Copied from the cloud workspace on 2026-11-23 (maintainer: "Yes, copy them in"). They are NOT yet ported to Voidix: they use paths that exist only in that workspace (`/home/claude/build`, `/tmp/claude-0`, a `host/` folder holding Debian's Wayland/freetype/harfbuzz libraries and `wayland-scanner`). On Voidix those libraries are under `/usr`, so the paths and flags need changing first (ask maintainer before porting).

- `bd.sh asan|plain [targets]`: builds `desktop/` in a copy of the tree (work-asan / work-plain) with the host libraries; `asan` adds AddressSanitizer + UBSan. Default targets: `all test-progs`.
- `bhh.sh asan|plain`: builds the headless test compositor `hh` (`tests/vcomp-headless/`) from the compositor objects `bd.sh` made. Order used: `bd.sh plain`, `bhh.sh plain`, run the tests, then `bd.sh plain` again.
- `rb.sh NAME [SOURCE-TAR]`: trial-builds `recipes/NAME` in the workspace (result into `xstage`, which later builds find as their dependencies).
- `rb-strict.sh NAME [SOURCE-TAR]`: the same with a strict PATH like a real `vx build` root, to catch tools a recipe forgot to list in `build-needs`/`build-tools`.
