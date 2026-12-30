"""The library and the queue by mouse and keys. Run with B pointing to a plain build. APP can select a staged vmusic."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import wave

build = Path(os.environ["B"])
app = os.environ.get("APP", build/"desktop/vapps/vmusic")
scale = int(os.getenv("HH_SCALE", "1"))
SECOND = 48000*8


class Player:
    """A home with songs of one second, each with a level of its own, so the sound tells which of them played."""
    def __init__(self, root, songs, playlists=()):
        self.root = root
        self.library = root/".vmusic-library-v2"
        (root/"Downloads").mkdir()
        self.paths = []
        lines = ["V-Music 2"]+["P\t"+name for name in playlists]
        more = []
        for i, (title, artist, album, track) in enumerate(songs):
            path = root/"Downloads"/f"{i}.wav"
            with wave.open(str(path), "wb") as out:
                out.setparams((2, 2, 48000, 0, "NONE", ""))
                out.writeframes(struct.pack("<hh", 1000*(i+1), 0)*48000)
            self.paths.append(path)
            lines.append(f"S\t0\t0\t{path}")
            more += [f"M\t{i}\t{1000+i}\t0\t0\t0\t{title}\t{artist}\t{album}\t",
                     f"T\t{i}\t{path.stat().st_mtime_ns}\t1000000\t0\t2000\t{track}\tPop"]
        self.library.write_text("\n".join(lines+more)+"\n")

    def run(self, script, *files):
        sock = self.root/"sock"
        sock.mkdir(exist_ok=True)
        config = self.root/"asound.conf"
        config.write_text('pcm.null { type null }\npcm.!default { type file slave.pcm "null" '
                          f'file "{self.root}/pcm" format "raw" }}\n')
        (self.root/"pcm").unlink(missing_ok=True)
        (self.root/"script").write_text(script)
        env = dict(os.environ, HH_OPENMAX="1", HOME=str(self.root), XDG_RUNTIME_DIR=str(sock),
                   WAYLAND_DISPLAY="wayland-0", ALSA_CONFIG_PATH=str(config), VWIN_LOOK_DIR=str(self.root),
                   HH_LOOK=str(self.root))
        with subprocess.Popen([build/"hh", sock, "/usr/share/fonts/inter", self.root/"script",
                               str(1440*scale), str(900*scale)], env=env, stderr=subprocess.DEVNULL) as hh:
            time.sleep(.15)
            subprocess.run([app, *files], env=env, check=True, timeout=9)
            assert hh.wait(timeout=5) == 0

    def heard(self):
        """The songs that played, in their order, by the level of each second."""
        file = self.root/"pcm"
        data = file.read_bytes() if file.exists() else b""
        return [round(struct.unpack_from("<i", data, at)[0]/65536/1000)-1 for at in range(0, len(data), SECOND)]

    def lists(self):
        return [int(line.split("\t")[2], 16) for line in self.library.read_text().splitlines() if line.startswith("S\t")]


def vmedia_song(path, level, seconds):
    """A song of V-Media, in its first format: one recording of a constant level in one clip."""
    frames = seconds*48000
    effects = [100, *[0]*10, 1000, 0, 60, 250, 0, -18, 1, 10, 120]
    numbers = [1, 1, 120, 0, 0, 4, 2, 1, 3, *effects, *[0]*(4*16+8), *[0]*(9*(5+16)), 0, 0, 0, frames, 0, 0, 0, 0, frames]
    recording = [4, b"Loop", 2, 48000, 16, frames]
    path.write_bytes(b"VMP1"+b"".join(n if isinstance(n, bytes) else struct.pack("<q", n) for n in numbers+recording)
                     + struct.pack("<hh", level, level)*frames)


def player(songs, playlists=()):
    temp = tempfile.TemporaryDirectory()
    result = Player(Path(temp.name), songs, playlists)
    result.temp = temp
    return result


# Down and Enter play the first song. 2 comes before 10, and its lost file does not stop the rest.
p = player([("Song 10", "A", "X", 0), ("Song 1", "A", "X", 0), ("Song 2", "A", "X", 0)])
p.paths[2].unlink()
p.run("500 key 108\n650 key 28\n1500 chord 29 17\n1700 quit\n")
assert p.heard() == [1, 0], p.heard()
print("Keyboard, number order and a lost file passed")

# The volume by the wheel, and a place in a song, are there again the next time.
p.run("""400 click 600 255
550 key 28
700 key 57
1100 click 720 876
1300 move 1370 874
1400 wheel 1
1500 wheel 1
1800 chord 29 17
2000 quit
""")
state = (p.root/".vmusic-library-v2.state").read_text().splitlines()
assert state[:5] == ["90", "0", "0", "0", "0"] and state[6] == str(p.paths[0]), state
assert abs(int(state[5])-500000) < 2000, state
p.run("500 key 57\n1300 chord 29 17\n1500 quit\n")
data = (p.root/"pcm").read_bytes()
assert abs(len(data)-SECOND/2) < 2000, len(data)
assert abs(struct.unpack_from("<i", data)[0]/65536-900) < 1, struct.unpack_from("<i", data)
print("Volume wheel and resume passed")

# Three songs chosen with Shift are carried to the second playlist. Delete takes one out of it again.
p = player([("One", "A", "X", 3), ("Three", "A", "X", 1), ("Two", "A", "X", 2), ("Zebra", "B", "Y", 1)], ["Left", "Right"])
p.run("""400 click 600 151
550 keydown 42
600 click 600 255
650 keyup 42
800 down 600 203
900 move 400 300
1000 move 100 460
1100 move 100 468
1200 up
1500 chord 29 17
1700 quit
""")
assert p.lists() == [2, 2, 2, 0], p.lists()
p.run("400 click 100 468\n600 click 600 203\n800 key 111\n1100 chord 29 17\n1300 quit\n")
assert p.lists() == [2, 0, 2, 0], p.lists()
print("Several songs, a carried selection and removal from a playlist passed")

# An album plays by its track numbers. Its menu puts all of it in the queue.
p.run("400 click 100 110\n600 click 330 200\n800 key 108\n900 key 28\n1900 chord 29 17\n2100 quit\n")
assert p.heard() == [1, 2, 0], p.heard()
p.run("400 click 100 110\n600 rclick 330 200\n800 click 380 223\n1900 chord 29 17\n2100 quit\n")
assert p.heard() == [1, 2, 0], p.heard()
print("Album order and album menu passed")

# Queue Zebra, take Three out of what follows One and click Zebra: Zebra, Two and Zebra are heard.
p.run("""400 click 600 151
700 rclick 600 307
850 click 660 364
1000 click 1257 834
1200 click 1403 177
1400 click 1200 133
2300 chord 29 17
2500 quit
""")
assert p.heard() == [3, 2, 3], p.heard()
print("Queue click and removal passed")

# Accents do not matter in the search, and each word counts by itself.
p = player([("Halo", "Beyonc\u00e9", "X", 1), ("Halo", "Someone", "X", 2)])
p.run("400 chord 29 33\n600 type halo beyonce\n900 key 28\n1050 key 28\n1700 chord 29 17\n1900 quit\n")
assert p.heard() == [0], p.heard()
print("Search passed")

# Settings counts the songs without a file first and then takes them out. The queue and the rest stay.
p = player([("One", "A", "X", 1), ("Three", "A", "X", 2), ("Two", "A", "X", 3)])
p.paths[1].unlink()
p.run("400 click 100 778\n600 click 1092 481\n1000 chord 29 17\n1200 quit\n")
assert len(p.lists()) == 3
p.run("400 click 100 778\n600 click 1092 481\n800 click 1092 481\n1100 chord 29 17\n1300 quit\n")
text = p.library.read_text()
assert len(p.lists()) == 2 and str(p.paths[1]) not in text and "\tOne\t" in text and "\tTwo\t" in text, text
print("Lost files passed")

# A song that was taken out stays out, although its folder is watched: at the next start, and when its file is moved there
# again. Opening it, or a new file of its name, adds it.
p = player([("One", "A", "X", 1), ("Three", "A", "X", 2), ("Two", "A", "X", 3)])
p.library.write_text(p.library.read_text().replace("V-Music 2\n", f"V-Music 2\nD\t{p.root}/Downloads\n"))
note = p.root/".vmusic-library-v2.removed"
nothing = "800 chord 29 17\n1000 quit\n"
p.run(nothing)
assert len(p.lists()) == 3 and not note.exists()
def there():
    return f"\t{p.paths[0]}\n" in p.library.read_text()
def take_out():
    p.run("400 rclick 600 151\n600 click 660 353\n1000 chord 29 17\n1200 quit\n")
    assert len(p.lists()) == 2 and not there(), p.library.read_text()
    assert note.read_text() == f"{p.paths[0].stat().st_mtime_ns}\t{p.paths[0]}\n", note.read_text()
    assert p.paths[0].exists()
take_out()
p.run(nothing)
assert len(p.lists()) == 2 and not there(), p.library.read_text()
away = p.root/"away.wav"
with subprocess.Popen(["sh", "-c", 'sleep .6; mv "$1" "$2"; mv "$2" "$1"', "sh", p.paths[0], away]):
    p.run("1300 chord 29 17\n1500 quit\n")
assert len(p.lists()) == 2 and not there(), p.library.read_text()
p.run(nothing, p.paths[0])
assert len(p.lists()) == 3 and there() and note.read_text() == "", p.library.read_text()
# The opened song is the last one of the file now, but the list is still sorted by title.
take_out()
os.utime(p.paths[0])
p.run(nothing)
assert len(p.lists()) == 3 and there() and note.read_text() == "", p.library.read_text()
print("Songs that stay removed passed")

# A song of V-Media in a watched folder is found, and played by itself, from its start and from the middle. A new artist stays
# in V-Music, also when V-Media saved the song again: the file is only read.
p = player([("One", "A", "X", 1)])
p.library.write_text(p.library.read_text().replace("V-Music 2\n", f"V-Music 2\nD\t{p.root}/Downloads\n"))
song = p.root/"Downloads"/"Own Beat.vmedia"
vmedia_song(song, 5000, 2)
p.run(nothing)
text = p.library.read_text()
assert len(p.lists()) == 2 and "\tOwn Beat\tUnknown artist\t" in text and "\t2000000\t" in text, text
p.run("1700 chord 29 17\n1900 quit\n", song)
assert p.heard() == [4, 4], p.heard()
p.run("400 click 600 203\n550 key 28\n700 key 57\n900 click 720 876\n1100 key 57\n1700 chord 29 17\n1900 quit\n")
assert p.heard() == [4] and abs((p.root/"pcm").stat().st_size-SECOND) < 4000, (p.heard(), (p.root/"pcm").stat().st_size)
before = song.read_bytes()
p.run("400 rclick 600 203\n600 click 660 328\n800 click 870 139\n900 type me\n1100 click 628 361\n1400 chord 29 17\n1600 quit\n")
assert "\tOwn Beat\tme\tUnknown album\t" in p.library.read_text() and song.read_bytes() == before, p.library.read_text()
vmedia_song(song, 6000, 3)
p.run(nothing)
text = p.library.read_text()
assert "\tOwn Beat\tme\tUnknown album\t" in text and "\t3000000\t" in text, text
print("V-Media songs passed")
