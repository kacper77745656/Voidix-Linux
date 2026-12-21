#!/bin/sh
# Compare the default spectral output with a separate pre-formant build.
# Use 48 kHz stereo float PCM. Keep all intermediate audio private.
set -eu
if [ "$#" -lt 3 ]; then
    echo "Usage: sh check-formants.sh CURRENT_DIR CONTROL_DIR SOURCE.raw ..." >&2
    exit 1
fi
current=$1
control=$2
shift 2
if [ "$current/compare" -ef "$control/compare" ]; then
    echo "Build the pre-formant control separately" >&2
    exit 1
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for input do
    for st in -3 3; do
        for method in phase-raw phase; do
            "$control/compare" "$method" 2 48000 "$st" 1 < "$input" > "$work/control"
            "$current/compare" "$method" 2 48000 "$st" 1 < "$input" > "$work/off"
            if ! cmp -s "$work/control" "$work/off"; then
                echo "Off output changed for $input ($method $st)" >&2
                exit 1
            fi
            "$current/compare" "$method" 2 48000 "$st" 1 --keep-formants < "$input" > "$work/on"
            if [ "$method" = phase-raw ]; then
                scores=$("$current/score" --envelope "$input" "$work/off" "$work/on")
            else
                for mode in off on; do
                    "$current/compare" meter 2 48000 0 1 < "$work/$mode" > "$work/meter"
                    if ! awk 'NF == 2 && $2 <= -1 {ok=1} END {exit !ok}' "$work/meter"; then
                        echo "Peak exceeded -1 dBTP for $input ($st $mode)" >&2
                        exit 1
                    fi
                done
            fi
        done
        printf '%s %+d %s\n' "$input" "$st" "$scores"
    done
done
