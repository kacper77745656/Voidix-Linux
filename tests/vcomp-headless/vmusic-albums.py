"""Albums of one's own, the sound a song has in them, and the buttons that play a list. The parts run at the same time.
Run with B pointing to a plain build. APP can select a staged vmusic."""
from pathlib import Path
import struct
import sys
import zlib

sys.path.insert(0, str(Path(__file__).parent))
from vmusic_player import player, run_parts

SONGS = [("One", "A", "X", 1), ("Three", "A", "X", 2), ("Two", "A", "X", 3), ("Zebra", "B", "Y", 1)]


def numbers(speed=100, pitch=0, preamp=0, on=1, bass=0):
    """The sound of a song as the file has it: plain but for these."""
    return " ".join(map(str, [on, speed, pitch, 0, 0, 0, bass, 100, 0, 45, 0, preamp, 0]+[0]*30))


def albums(p, *of):
    text = "V-Music albums 1\n"
    for name, songs in of:
        text += f"A\t\t{name}\n"
        for song, sound in songs:
            text += f"S\t{p.paths[song]}\n"+(f"O\t{sound}\n" if sound else "")
    (p.root/".vmusic-library-v2.albums").write_text(text)


def saved(p):
    """Each album's name and the songs by number, with their sounds."""
    result = []
    for line in (p.root/".vmusic-library-v2.albums").read_text().splitlines()[1:]:
        kind, rest = line.split("\t", 1)
        if kind == "A":
            result.append((rest.split("\t")[1], []))
        elif kind == "S":
            result[-1][1].append([p.paths.index(Path(rest)), None])
        else:
            result[-1][1][-1][1] = rest
    return result


def heard(p):
    data = (p.root/"pcm").read_bytes()
    return [struct.unpack_from("<i", data, at)[0]/65536 for at in range(0, len(data), 8)]


def make():
    """A new album with songs out of the chooser, in the order they were added; one leaves it again."""
    p = player(SONGS)
    p.run("""400 click 100 110
550 click 300 70
700 type mine
1000 key 28
1200 click 829 265
1400 click 1060 255
1550 click 1060 117
1700 click 1060 209
1900 key 1
2100 chord 29 17
2300 quit
""")
    assert saved(p) == [("mine", [[3, None], [0, None], [2, None]])], saved(p)
    p.run("400 click 100 110\n600 click 290 160\n800 click 600 203\n950 key 111\n1200 chord 29 17\n1400 quit\n")
    assert saved(p) == [("mine", [[3, None], [2, None]])], saved(p)
    # Its name, and a name that is taken.
    p.run("400 click 100 110\n600 click 290 160\n800 click 870 70\n1000 type two\n1200 key 28\n1500 chord 29 17\n1700 quit\n")
    assert saved(p)[0][0] == "minetwo", saved(p)
    print("New album, its songs, removal and rename passed")


def more():
    """Add songs above a list that has songs already, in an album and in a playlist (m117 crashed: the songs of the chooser were
    drawn as the album's)."""
    p = player(SONGS, ("Evening",))
    albums(p, ("Mine", [(0, numbers(speed=150)), (3, None)]))
    p.run("400 click 100 110\n600 click 290 160\n900 click 720 70\n1300 click 1060 163\n"
          "1500 key 1\n1800 chord 29 17\n2000 quit\n")
    assert saved(p) == [("Mine", [[0, numbers(speed=150)], [3, None], [1, None]])], saved(p)
    p.run("400 click 100 480\n600 click 829 265\n800 click 1060 117\n1000 key 1\n1300 click 690 70\n1600 click 1060 163\n"
          "1800 key 1\n2000 chord 29 17\n2200 quit\n")
    assert p.lists() == [1, 1, 0, 0], p.lists()
    print("Add songs above a list with songs passed")


def order():
    """The last song is dragged to the top, and Play plays them in that order."""
    p = player(SONGS)
    albums(p, ("Mine", [(0, None), (1, None), (2, None)]))
    p.run("""400 click 100 110
600 click 290 160
800 down 500 255
900 move 500 200
1000 move 500 133
1100 up
1300 click 275 70
2500 chord 29 17
2700 quit
""")
    assert [s for s, _ in saved(p)[0][1]] == [2, 0, 1], saved(p)
    assert p.heard() == [2, 0, 1], p.heard()
    print("Order by dragging and Play passed")


def sounds():
    """Song Two is 6 dB quieter in the album and One twice as fast. Outside of it both are as they were."""
    p = player(SONGS)
    quiet = numbers(preamp=-60)
    albums(p, ("Mine", [(2, quiet), (0, numbers(speed=200)), (3, None)]))
    p.run("400 click 100 110\n600 click 290 160\n800 click 275 70\n2000 chord 29 17\n2200 quit\n")
    level = heard(p)
    half = 3000*10**(-6/20)
    assert abs(level[24000]-half) < 2, (level[24000], half)
    assert abs(len(level)-120000) < 1500, len(level)
    assert abs(level[60000]-1000) < 30 and abs(level[-20000]-4000) < 2, (level[60000], level[-20000])
    # From one song to the next the level goes over without a step of its own.
    p.run("400 click 600 203\n500 key 28\n600 key 28\n1700 chord 29 17\n1900 quit\n")
    assert p.heard() == [1, 2, 3], p.heard()          # (Songs by title: One, Three, Two, Zebra)
    assert saved(p) == [("Mine", [[2, quiet], [0, numbers(speed=200)], [3, None]])], saved(p)
    print("A sound of its own only in the album passed")


def edit():
    """The panel changes the song in the album alone. The switch turns its sound off and on, and Paste gives it to another."""
    p = player(SONGS)
    albums(p, ("Mine", [(0, None), (1, None)]))
    Path(str(p.library)+".eq").write_text("V-Music EQ 2\n-30\n"+"0\n"*31)
    speed = Path(str(p.library)+".speed")
    speed.write_text("150\n0\n1\n0\n45\n0\n100\n0\n0\n0\n")
    p.run("""400 click 100 110
600 click 290 160
800 click 1010 151
1500 click 1319 72
1700 click 1395 121
1900 chord 29 17
2100 quit
""")
    # (a second of sound is over in no time here, so the panel shows the song that came last: Three)
    first, second = saved(p)[0][1]
    assert first == [0, numbers()], first
    assert second[1] and second[1].split()[:4] == ["1", "150", "0", "1"], second
    p.run("""400 click 100 110
600 click 290 160
800 rclick 600 203
1000 click 660 328
1200 rclick 600 151
1400 click 660 310
1700 chord 29 17
1900 quit
""")
    first, second = saved(p)[0][1]
    assert first[1] == second[1] and first[1].split()[1] == "150", (first, second)
    print("Editing a sound, the switch, copy and paste passed")


def library():
    """A song that leaves the library leaves the album; the sounds of the others stay with their songs. Then the album goes."""
    p = player(SONGS)
    albums(p, ("Mine", [(3, numbers(pitch=2)), (0, None), (2, numbers(bass=3))]), ("Other", [(1, None)]))
    p.run("400 rclick 600 151\n600 click 660 353\n1000 chord 29 17\n1200 quit\n")
    assert saved(p) == [("Mine", [[3, numbers(pitch=2)], [2, numbers(bass=3)]]), ("Other", [[1, None]])], saved(p)
    p.run("400 click 100 110\n600 rclick 290 160\n800 click 340 362\n1000 click 600 151\n1300 chord 29 17\n1500 quit\n")
    assert saved(p) == [("Other", [[1, None]])], saved(p)
    assert len(p.lists()) == 3
    print("Songs that leave the library and deleting an album passed")


def broken():
    """A file this version cannot read is left as it is."""
    p = player(SONGS)
    path = p.root/".vmusic-library-v2.albums"
    for text in ("V-Music albums 2\nA\t\tNew\n", "V-Music albums 1\nA\t\tHalf\nS\t"+str(p.paths[0])+"\nO\t1 2 3\n"):
        path.write_text(text)
        p.run("400 click 100 110\n550 click 300 70\n700 type mine\n1000 key 28\n1300 chord 29 17\n1500 quit\n")
        assert path.read_text() == text
    print("A file that cannot be read stays passed")


def cover():
    """The picture is copied beside the library, and is still there when the one in Downloads is gone."""
    p = player(SONGS)
    albums(p, ("Mine", [(0, None)]))
    rows = b"".join(b"\0"+bytes([200, 40, 40])*64 for _ in range(64))
    chunk = lambda name, data: struct.pack(">I", len(data))+name+data+struct.pack(">I", zlib.crc32(name+data))
    picture = p.root/"Downloads"/"Front.png"
    picture.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 64, 8, 2, 0, 0, 0)) +
                        chunk(b"IDAT", zlib.compress(rows))+chunk(b"IEND", b""))
    p.run("400 click 100 110\n600 click 290 160\n800 click 965 70\n1000 click 800 167\n1400 chord 29 17\n1600 quit\n")
    name = (p.root/".vmusic-library-v2.albums").read_text().splitlines()[1].split("\t")[1]
    assert name.startswith(".vmusic-library-v2.cover-") and (p.root/name).read_bytes() == picture.read_bytes(), name
    picture.unlink()
    p.run(f"400 click 100 110\n700 shot {p.root}/albums.ppm\n900 chord 29 17\n1100 quit\n")
    shot = (p.root/"albums.ppm").read_bytes()           # (the window is in it at its plain size, whatever the scale)
    width, height = map(int, shot.split(b"\n", 2)[1].split())
    at = len(shot)-(width*height-180*width-300)*3
    assert tuple(shot[at:at+3]) == (200, 40, 40), tuple(shot[at:at+3])
    print("A cover of its own passed")


def lists():
    """Play and Shuffle of a playlist: from its tools, its menu and a tile of the albums."""
    p = player(SONGS, ["Left", "Right"])
    text = p.library.read_text().replace(f"S\t0\t0\t{p.paths[1]}", f"S\t0\t2\t{p.paths[1]}").replace(f"S\t0\t0\t{p.paths[3]}", f"S\t0\t2\t{p.paths[3]}")
    p.library.write_text(text)
    p.run("400 click 100 508\n600 click 275 70\n1700 chord 29 17\n1900 quit\n")
    assert p.heard() == [1, 3], p.heard()
    p.run("400 rclick 100 508\n600 click 160 531\n1700 chord 29 17\n1900 quit\n")
    assert p.heard() == [1, 3], p.heard()
    p.run("400 rclick 100 508\n600 click 160 565\n1700 chord 29 17\n1900 quit\n")
    assert sorted(p.heard()) == [1, 3], p.heard()
    state = (p.root/".vmusic-library-v2.state").read_text().splitlines()
    assert state[1] == "1", state                       # shuffle is on now
    (p.root/".vmusic-library-v2.state").unlink()
    p.run("400 click 100 110\n600 move 290 170\n800 click 335 212\n1900 chord 29 17\n2100 quit\n")
    assert p.heard() == [0, 1, 2], p.heard()
    print("Play and Shuffle of lists passed")


run_parts(make, more, order, sounds, edit, library, broken, cover, lists)
