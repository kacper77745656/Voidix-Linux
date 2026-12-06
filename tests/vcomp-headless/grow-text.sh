#!/bin/sh
# (2026-12-06) Text being typed that grows as it is typed (desktop review: no fixed-size text): Database's cell editor and form
# fields (vui_field_grow, up to VB_VALUE - 1 = 1023 bytes) and Spreadsheet's cell editor (up to VS_MAX_SRC = 4096 bytes); they
# were fixed buffers of those sizes before. The real apps in the headless compositor (1440x900, scale 1), on files of ours,
# saved with Ctrl+S and read back:
#   Database (window at 120,72): a cell retyped ("alice"), 1170 characters typed into another (1023 kept), saved; then the form
#   view: its two fields retyped ("carol", 1100 characters: 1023 kept), saved again.
#   Spreadsheet: "abc" typed into A1, 4290 characters into A2 (4096 kept), saved.
# The long texts are typed 80 characters at a time, 80 ms apart: hh drops keys when hundreds go out at the same moment.
# Usage: sh tests/vcomp-headless/grow-text.sh   (B = the build folder, after bd.sh and bhh.sh; default ~/vwork/plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VDB=${VDB:-$B/desktop/vapps/vdatabase}; VSS=${VSS:-$B/desktop/vapps/vspreadsheet}
T=$(mktemp -d /tmp/claude-0/grow-text.XXXXXX); mkdir -p $T/sock $T/sock2; chmod 777 $T $T/sock $T/sock2
typen() {   # CHAR COUNT START-MS: script lines typing COUNT of CHAR, 80 at a time, 80 ms apart
	left=$2; t=$3
	while [ $left -gt 0 ]; do n=$((left < 80 ? left : 80)); echo "$t type $(printf "$1%.0s" $(seq 1 $n))"; left=$((left - n)); t=$((t + 80)); done
}

# ---- Database ---------------------------------------------------------------------------------------------------------------
printf 'VXB1\ntable People\nfield text Name\t\nfield text Note\t\nrecord\tbob\tx\n' > $T/d.vxb
{
	echo "1500 click 440 193"                  # the Name cell of the record
	echo "1800 type alice"                     # (the first key starts the typing in place of "bob")
	echo "2100 key 28"
	echo "2400 click 610 193"                  # the Note cell
	typen n 1170 2700                          # (to 3820)
	echo "4100 key 28"
	echo "4400 chord 29 31"                    # Ctrl+S (copied by the script at 5 s)
	echo "5300 click 553 94"                   # Form
	echo "5800 click 790 198"                  # its Name field
	echo "6000 chord 29 30"                    # Ctrl+A
	echo "6200 type carol"
	echo "6500 click 790 270"                  # its Note field
	echo "6700 chord 29 30"
	typen m 1100 6900                          # (to 7940)
	echo "8300 chord 29 31"
	echo "8900 shot $T/db.ppm"
	echo "9200 quit"
} > $T/script1
HH_SCALE=1 $HH $T/sock /usr/share/fonts/inter $T/script1 1440 900 > $T/hh1.log 2>&1 &
HP=$!; T0=$(date +%s%N)
at() { n=$(( ($1 * 1000000 - ($(date +%s%N) - T0)) / 1000000 )); [ $n -gt 0 ] && sleep $(printf '%d.%03d' $((n / 1000)) $((n % 1000))); }
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 VBASE_HOME=$T VBASE_DEBUG=1 $VDB --secs 11 $T/d.vxb > $T/db.log 2>&1 &
DP=$!
at 5000; cp $T/d.vxb $T/d1.vxb
wait $HP; kill $DP 2>/dev/null; wait 2>/dev/null

# ---- Spreadsheet ------------------------------------------------------------------------------------------------------------
printf 'VXS1\n' > $T/s.vxs
{
	echo "1500 type abc"
	echo "1800 key 28"                         # (and down to A2)
	typen x 4290 2100                          # (to 6420)
	echo "6800 key 28"
	echo "7100 chord 29 31"
	echo "7800 quit"
} > $T/script2
HH_SCALE=1 $HH $T/sock2 /usr/share/fonts/inter $T/script2 1440 900 > $T/hh2.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock2/wayland-0 ] && break; sleep 0.1; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock2 WAYLAND_DISPLAY=wayland-0 VSHEET_HOME=$T VSHEET_DEBUG=1 $VSS --secs 9 $T/s.vxs > $T/ss.log 2>&1 &
SP=$!
wait $HP; kill $SP 2>/dev/null; wait 2>/dev/null

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
rec() { grep -a '^record' $1 | head -n 1; }
fieldlen() { rec $1 | cut -f$2 | tr -d '\n' | wc -c; }
[ "$(rec $T/d1.vxb | cut -f2)" = alice ] && ok "Database: a cell retyped (alice)" || bad "first save: $(rec $T/d1.vxb | cut -c1-60)"
[ "$(fieldlen $T/d1.vxb 3)" = 1023 ] && [ -z "$(rec $T/d1.vxb | cut -f3 | tr -d n)" ] && ok "Database: 1170 characters typed into a cell, 1023 kept" || bad "cell: $(fieldlen $T/d1.vxb 3) bytes"
[ "$(rec $T/d.vxb | cut -f2)" = carol ] && ok "Database's form: its Name field retyped (carol)" || bad "second save: $(rec $T/d.vxb | cut -c1-60)"
[ "$(fieldlen $T/d.vxb 3)" = 1023 ] && [ -z "$(rec $T/d.vxb | cut -f3 | tr -d m)" ] && ok "Database's form: 1100 characters typed into a field, 1023 kept" || bad "form field: $(fieldlen $T/d.vxb 3) bytes $(rec $T/d.vxb | cut -f3 | tr -d m | cut -c1-20)"
a1=$(grep -a '^cell A1 ' $T/s.vxs | cut -f2); a2=$(grep -a '^cell A2 ' $T/s.vxs | cut -f2)
[ "$a1" = abc ] && ok "Spreadsheet: abc typed into A1" || bad "A1: '$a1' ($(head -c 200 $T/s.vxs | tr '\n' '|'))"
[ "$(printf %s "$a2" | wc -c)" = 4096 ] && [ -z "$(printf %s "$a2" | tr -d x)" ] && ok "Spreadsheet: 4290 characters typed into A2, 4096 kept" || bad "A2: $(printf %s "$a2" | wc -c) bytes"
! grep -a -q 'runtime error\|ERROR: \|Cannot' $T/db.log $T/ss.log && ok "nothing from a checker or an error message in the apps' logs" || bad "$(grep -a -h 'runtime error\|ERROR: \|Cannot' $T/db.log $T/ss.log | head -n 2)"
echo "grow-text: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
