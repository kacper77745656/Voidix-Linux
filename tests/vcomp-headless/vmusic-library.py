"""The library and the queue by mouse and keys, in parts that run at the same time. Run with B pointing to a plain build. APP can
select a staged vmusic."""
import os
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).parent))
from vmedia_song import vmedia_song
from vmusic_player import SECOND, player, run_parts

nothing = "800 chord 29 17\n1000 quit\n"


def keyboard():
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
    assert abs(struct.unpack_from("<i", data, 240*8)[0]/65536-900) < 1, struct.unpack_from("<i", data, 240*8)     # (5 ms after the start)
    print("Volume wheel and resume passed")


def several():
    # Three songs chosen with Shift are carried to the second playlist. Delete takes one out of it again.
    p = player([("One", "A", "X", 3), ("Three", "A", "X", 1), ("Two", "A", "X", 2), ("Zebra", "B", "Y", 1)], ["Left", "Right"])
    p.run("""400 click 600 151
550 keydown 42
600 click 600 255
650 keyup 42
800 down 600 203
900 move 400 300
1000 move 100 500
1100 move 100 508
1200 up
1500 chord 29 17
1700 quit
""")
    assert p.lists() == [2, 2, 2, 0], p.lists()
    p.run("400 click 100 508\n600 click 600 203\n800 key 111\n1100 chord 29 17\n1300 quit\n")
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


def search():
    # Accents do not matter in the search, and each word counts by itself.
    p = player([("Halo", "Beyonc\u00e9", "X", 1), ("Halo", "Someone", "X", 2)])
    p.run("400 chord 29 33\n600 type halo beyonce\n900 key 28\n1050 key 28\n1700 chord 29 17\n1900 quit\n")
    assert p.heard() == [0], p.heard()
    print("Search passed")


def lost():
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


def removed():
    # again. Opening it, or a new file of its name, adds it.
    p = player([("One", "A", "X", 1), ("Three", "A", "X", 2), ("Two", "A", "X", 3)])
    p.library.write_text(p.library.read_text().replace("V-Music 2\n", f"V-Music 2\nD\t{p.root}/Downloads\n"))
    note = p.root/".vmusic-library-v2.removed"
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


def projects():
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


run_parts(keyboard, several, search, lost, removed, projects)
