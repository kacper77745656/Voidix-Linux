"""The listening history, and the sound of V-Music from one song to the next. The parts run at the same time. Run with B pointing
to a plain build. APP can select a staged vmusic."""
import array
import math
from pathlib import Path
import random
import sys
import time
import wave

sys.path.insert(0, str(Path(__file__).parent))
from vmusic_player import player, run_parts

SONGS = [("One", "A", "X", 1), ("Three", "A", "X", 2), ("Two", "B", "Y", 1)]
QUIT = "1700 chord 29 17\n1900 quit\n"


def sound(path, value, seconds):
    """A stereo file of 16 bits; value(i) is between -1 and 1."""
    one = array.array("h", (round(32767*value(i)) for i in range(int(48000*seconds))))
    both = array.array("h", bytes(4*len(one)))
    both[::2] = both[1::2] = one
    with wave.open(str(path), "wb") as out:
        out.setparams((2, 2, 48000, 0, "NONE", ""))
        out.writeframes(both.tobytes())


def state(p, *numbers):
    (p.root/".vmusic-library-v2.state").write_text("".join(f"{n}\n" for n in numbers)+"0\n\n")


def left(p):
    return [v/2**31 for v in array.array("i", (p.root/"pcm").read_bytes())[::2]]


def db(part):
    return 10*math.log10(sum(v*v for v in part)/len(part)+1e-30)


def plays(p):
    lines = [line.split("\t") for line in p.library.read_text().splitlines() if line.startswith("M\t")]
    return {line[6]: (int(line[4]), int(line[3])) for line in lines}


def history():
    """Two songs are played: a line for each, and both count. Settings deletes it all."""
    p = player(SONGS, ["Left"])
    p.library.write_text(p.library.read_text().replace(f"S\t0\t0\t{p.paths[1]}", f"S\t0\t1\t{p.paths[1]}").replace(f"S\t0\t0\t{p.paths[2]}", f"S\t0\t1\t{p.paths[2]}"))
    began = int(time.time())
    p.run("400 click 100 468\n600 click 275 70\n"+QUIT)
    file = p.root/".vmusic-library-v2.history"
    head, *lines = file.read_text().splitlines()
    assert head == "V-Music history 1" and len(lines) == 2, lines
    for line, (path, title, artist) in zip(lines, [(p.paths[1], "Three", "A"), (p.paths[2], "Two", "B")]):
        at, ms, counts, *rest = line.split("\t")
        assert began <= int(at) <= began+6 and ms == "1000" and counts == "1" and rest == [str(path), title, artist], line
    assert file.stat().st_mode & 0o777 == 0o600
    numbers = plays(p)
    assert sorted(v for v, _ in numbers.values()) == [0, 1, 1], numbers
    p.run("400 click 100 390\n700 click 600 407\n1000 click 645 407\n1200 click 750 77\n1400 click 680 77\n"+QUIT)
    assert len(file.read_text().splitlines()) == 3
    p.run("400 click 100 778\n600 click 1092 599\n900 chord 29 17\n1100 quit\n")
    assert file.exists()                               # asked once more first
    p.run("400 click 100 778\n600 click 1092 599\n800 click 1092 599\n1100 chord 29 17\n1300 quit\n")
    assert not file.exists() and all(v == (0, 0) for v in plays(p).values()), plays(p)
    print("Listening history and deleting it passed")


def shutdown():
    """The computer goes off while the window is open: plays and the song's place are kept."""
    p = player(SONGS)
    p.run("400 click 600 151\n500 key 28\n3000 quit\n", end_after=1.6)
    assert sorted(v for v, _ in plays(p).values()) == [1, 1, 1], plays(p)
    lines = (p.root/".vmusic-library-v2.state").read_text().splitlines()
    assert lines[6] in map(str, p.paths), lines
    print("Saving at shutdown passed")


def crossfade():
    """Two different songs stay as loud together in a crossfade as each of them alone."""
    p = player(SONGS[:2])
    for i, path in enumerate(p.paths):
        noise = random.Random(i)
        sound(path, lambda _: noise.uniform(-.4, .4), 4)
    state(p, 100, 0, 0, 2, 0)
    p.run("400 click 600 151\n500 key 28\n2500 chord 29 17\n2700 quit\n")
    out = left(p)
    assert abs(len(out)-6*48000) < 200, len(out)
    levels = [db(out[i:i+4800]) for i in range(4800, 5*48000, 4800)]
    assert max(levels)-min(levels) < .7, [round(v, 2) for v in levels]
    print("Crossfade without a dip passed")


def room():
    """After the last song its room fades away instead of being cut off."""
    p = player(SONGS[:1])
    noise = random.Random(7)
    sound(p.paths[0], lambda _: noise.uniform(-.5, .5), 1)
    zeros = " ".join(["0"]*30)
    (p.root/".vmusic-library-v2.albums").write_text(f"V-Music albums 1\nA\t\tMine\nS\t{p.paths[0]}\nO\t1 100 0 0 0 0 0 100 0 60 50 0 0 {zeros}\n")
    p.run("400 click 100 110\n600 click 290 160\n800 click 275 70\n"+QUIT)
    out = left(p)
    assert 1.5 < len(out)/48000 < 6, len(out)
    after = [db(out[i:i+2400]) for i in range(48000, len(out)-2400, 2400)]
    assert after[0] > -40 and after[-1] < -65 and all(b < a+4 for a, b in zip(after, after[1:])), [round(v) for v in after]
    print("The room after the last song passed")


def even():
    """Even volume measures songs that say nothing about their loudness, once, and then plays them as loud as each other."""
    p = player(SONGS[:2])
    sound(p.paths[0], lambda i: 10**(-10/20)*math.sin(i*math.tau/48), 3)
    sound(p.paths[1], lambda i: 10**(-30/20)*math.sin(i*math.tau/48), 3)
    state(p, 100, 0, 0, 0, 1)
    p.run("1300 chord 29 17\n1500 quit\n")
    gains = [float(line.split("\t")[4]) for line in p.library.read_text().splitlines() if line.startswith("T\t")]
    assert abs(gains[0]+8) < .15 and abs(gains[1]-12) < .15, gains
    p.run("400 click 600 151\n500 key 28\n"+QUIT)
    out = left(p)
    first, second = db(out[48000:96000]), db(out[4*48000:5*48000])
    assert abs(first-second) < .2 and abs(first+17) < .3, (first, second)          # (-14 LUFS: a tone's effective level is 3 dB less)
    state(p, 100, 0, 0, 0, 0)
    p.run("400 click 600 151\n500 key 28\n"+QUIT)
    out = left(p)
    assert abs(db(out[48000:96000])+13) < .1 and abs(db(out[4*48000:5*48000])+33) < .1
    print("Even volume of songs without ReplayGain passed")


run_parts(history, shutdown, crossfade, room, even)
