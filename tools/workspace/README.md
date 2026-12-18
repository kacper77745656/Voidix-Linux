# Legacy workspace scripts

These scripts depend on the original cloud build paths and host libraries. For native development see [Voidix build instructions](../voidix/README.md).

- `bd.sh asan|plain [targets]`: builds `desktop/` in a copy of the tree (work-asan / work-plain) with the host libraries; `asan` adds AddressSanitizer + UBSan. Default targets: `all test-progs`.
- `bhh.sh asan|plain`: builds the headless test compositor `hh` (`tests/vcomp-headless/`) from the compositor objects `bd.sh` made. Order used: `bd.sh plain`, `bhh.sh plain`, run the tests, then `bd.sh plain` again.
- `rb.sh NAME [SOURCE-TAR]`: trial-builds `recipes/NAME` in the workspace (result into `xstage`, which later builds find as their dependencies).
- `rb-strict.sh NAME [SOURCE-TAR]`: the same with a strict PATH like a real `vx build` root, to catch tools a recipe forgot to list in `build-needs`/`build-tools`.
