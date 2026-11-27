#!/bin/sh
# (2026-11-27) Builds and runs bpf-filter-sim.c: vapp's two packet filters on made-up packets (any kernel, no root needed).
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/claude-0/bpfsim.XXXXXX 2>/dev/null || mktemp -d)
cc -O0 -g -w -std=gnu11 -o $T/sim $D/bpf-filter-sim.c && $T/sim
