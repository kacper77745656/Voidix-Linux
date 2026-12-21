"""Build and audition private, level-matched VoidEngine comparisons."""
import argparse
from array import array
import os
from pathlib import Path
import random
import select
import subprocess
import sys
import termios
import tty

METHODS = {"normal": "Normal", "hq": "m88 High Quality",
           "wave": "Waveform control", "phase": "VoidEngine spectral"}
FORMANTS = {"phase": "VoidEngine off", "keep": "VoidEngine on",
            "hq": "m88 High Quality off", "formants": "m88 High Quality on"}
RATE = 48000
FADE = 480  # 5 ms of interleaved samples


def compare(program, name, pitch, samples):
    cmd = [program, "phase" if name == "keep" else name, "2", str(RATE), str(pitch), "1"]
    if name == "keep":
        cmd.append("--keep-formants")
    return subprocess.check_output(cmd, input=samples.tobytes())


def meter(program, samples):
    return tuple(map(float, compare(program, "meter", 0, samples).split()))


def envelope(x):
    # Millisecond RMS across both channels for coarse alignment.
    return [sum(v*v for v in x[i:i+96])**.5 for i in range(0, len(x)-95, 96)]


def align(reference, x):
    # The atempo baseline can lead by several milliseconds. Correct only
    # the overall offset, retaining any local timing variations.
    levels = envelope(x)
    span = range(60, min(len(reference), len(levels))-60)
    def score(lag):
        a = sum(reference[i]*levels[i+lag] for i in span)
        b = sum(levels[i+lag]**2 for i in span)
        return a / max(1e-12, b**.5) - .0001*abs(lag)
    return 96*max(range(-40, 41), key=score)


def prepare(program, dest, source, pitch, control=None, formants=False):
    with source.open("rb") as stream:
        x = array("f", stream.read(15*RATE*8+1))
    if len(x) < 2*RATE or len(x)%2:
        raise ValueError("Expected 1–15 seconds of stereo float PCM at 48 kHz")
    methods = FORMANTS if formants else METHODS
    takes = {m: array("f", compare(program, m, pitch, x)) for m in methods
             if m != "wave" or control is None}
    if control:
        takes["control"] = array("f", compare(control, "phase", pitch, x))
    offsets = {m: 0 for m in takes}
    if "normal" in takes:
        offsets["normal"] = align(envelope(x), takes["normal"])
    start = 9600
    end = min(len(takes[m])-offsets[m] for m in takes)-9600
    for m, y in takes.items():
        y = y[start+offsets[m]:end+offsets[m]]
        for i in range(FADE):
            f = (i//2)/(FADE//2)
            y[i] *= f
            y[-1-i] *= f
        takes[m] = y
    levels = {m: meter(program, y) for m, y in takes.items()}
    target = min(-18, *(lu-max(0, pk+1.1) for lu, pk in levels.values()))
    folder = dest / f"{source.stem} {pitch:+d}"
    folder.mkdir()
    measured = []
    for m, y in takes.items():
        gain = 10**((target-levels[m][0])/20)
        data = array("i", (round(v*gain*2**31) for v in y))
        # Recheck the quantized output, including the relative loudness gate.
        lu, pk = meter(program, array("f", (v/2**31 for v in data)))
        if pk > -1:
            raise ValueError(f"Peak too high in {folder.name}")
        measured.append(lu)
        with (folder / m).open("xb") as stream:
            data.tofile(stream)
    spread = max(measured)-min(measured)
    if spread > .2:
        raise ValueError(f"Level mismatch in {folder.name}")
    print(f"{folder.name}   {len(data)/(2*RATE):.2f} s   {spread:.3f} LU spread", flush=True)


def play(folder, named=False):
    methods = METHODS.copy()
    if (folder / "keep").is_file():
        methods = FORMANTS
    elif (folder / "control").is_file():
        del methods["wave"]
        methods["control"] = "Frozen spectral control"
    order = list(methods)
    if not named:
        order.append(random.choice(order))
        random.shuffle(order)
    audio = [(folder / m).read_bytes() for m in order]
    if len(set(map(len, audio))) != 1 or len(audio[0]) < 4096 or len(audio[0])%8:
        raise ValueError("Incomplete listening set")
    current = chosen = cursor = 0
    paused = False
    revealed = named
    print(f"\n{folder.name} semitones")
    if named:
        for i, m in enumerate(order):
            print(chr(i+65), methods[m])
        print("A–D switch   Space pause   0 restart   N next   Q quit")
    else:
        print("One sample is repeated")
        print("A–E switch   Space pause   0 restart   N next   R reveal   Q quit")
    print("Playing A", flush=True)
    with subprocess.Popen(["aplay", "-q", "-t", "raw", "-f", "S32_LE", "-r", "48000",
                           "-c", "2", "--buffer-time=80000"], stdin=subprocess.PIPE,
                          bufsize=0) as player:
        pipe = player.stdin.fileno()
        while True:
            # Block on key events and audio backpressure. No periodic wakeups.
            keys, ready, _ = select.select([0], [] if paused else [pipe], [])
            if keys:
                key = os.read(0, 1).upper()
                if not key or key in (b"Q", b"N"):
                    return key == b"N"
                if 65 <= key[0] < 65+len(order):
                    chosen = key[0]-65
                    print("Selected", key.decode(), flush=True)
                elif key == b"0":
                    cursor = 0
                elif key == b" ":
                    paused = not paused
                    print("Paused" if paused else "Playing", flush=True)
                elif key == b"R" and not revealed:
                    for i, m in enumerate(order):
                        print(chr(i+65), methods[m], flush=True)
                    revealed = True
            if ready and not paused:
                end = min(cursor+4096, len(audio[chosen]))
                block = audio[chosen][cursor:end]
                if chosen != current:
                    old = array("i", audio[current][cursor:end])
                    new = array("i", block)
                    n = min(FADE, len(new))
                    for i in range(n):
                        new[i] = round(old[i]+(new[i]-old[i])*(i//2)/(n//2))
                    block = new.tobytes()
                    current = chosen
                if os.write(pipe, block) != len(block):
                    raise OSError("Short audio write")
                cursor = end % len(audio[chosen])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--build", type=Path, help="path to the compare executable")
    parser.add_argument("--named", action="store_true", help="play labelled samples in a fixed order")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--formants", action="store_true", help="compare Keep formants off and on")
    group.add_argument("--control", type=Path, help="frozen compare executable in place of waveform")
    parser.add_argument("--sources", nargs="+", type=Path)
    parser.add_argument("--shifts", nargs="+", type=int, default=[3, -3],
                        help="signed semitones to compare, default 3 -3")
    options = parser.parse_args()
    if options.build:
        if options.named:
            parser.error("--named is a playback option")
        if not options.sources:
            parser.error("Provide --sources with stereo float32 clips")
        if len(set(options.shifts)) != len(options.shifts) or any(
                s == 0 or abs(s) > 12 for s in options.shifts):
            parser.error("Use distinct nonzero shifts between -12 and 12")
        options.folder.mkdir(mode=0o700)
        for source in options.sources:
            for pitch in options.shifts:
                prepare(options.build.resolve(), options.folder, source, pitch, options.control,
                        options.formants)
        return
    if not os.isatty(0):
        parser.error("Run the listening test in a terminal")
    saved = termios.tcgetattr(0)
    try:
        tty.setcbreak(0)
        for folder in sorted(options.folder.iterdir()):
            if folder.is_dir() and not play(folder, options.named):
                break
    finally:
        termios.tcsetattr(0, termios.TCSADRAIN, saved)


if __name__ == "__main__":
    main()
