"""Formats, ratings and playlists, and the panels for the sound, in two parts that run at the same time. Run with B pointing to a plain
build. APP can select a staged vmusic."""
import ctypes as ct
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import wave

sys.path.insert(0, str(Path(__file__).parent))
from vmusic_player import run_parts, scale

build = Path(os.environ["B"])
app = os.environ.get("APP", build/"desktop/vapps/vmusic")


def fixtures(folder):
    # Synthetic stereo PCM with the low bits set.
    data = bytes(range(256))*2250
    with wave.open(str(folder/"A.wav"), "wb") as out:
        out.setparams((2, 3, 48000, 0, "NONE", ""))
        out.writeframes(data)
    expected = b"".join(b"\0"+data[i:i+3] for i in range(0, len(data), 3))

    # Encode the same samples independently with the installed libFLAC.
    flac = ct.CDLL("libFLAC.so.14")
    flac.FLAC__stream_encoder_new.restype = ct.c_void_p
    enc = ct.c_void_p(flac.FLAC__stream_encoder_new())
    assert flac.FLAC__stream_encoder_set_bits_per_sample(enc, 24)
    assert flac.FLAC__stream_encoder_set_sample_rate(enc, 48000)
    assert not flac.FLAC__stream_encoder_init_file(enc, bytes(folder/"B.flac"), None, None)
    samples = (ct.c_int32*(len(data)//3))(*(int.from_bytes(data[i:i+3], "little", signed=True)
                                          for i in range(0, len(data), 3)))
    assert flac.FLAC__stream_encoder_process_interleaved(enc, samples, len(data)//6)
    assert flac.FLAC__stream_encoder_finish(enc)
    flac.FLAC__stream_encoder_delete(enc)

    # MPEG-1 Layer III silent stereo frames, 128 kbps.
    (folder/"C.mp3").write_bytes((bytes.fromhex("fffb9000")+bytes(413))*100)

    def page(seq, flag, end, packets):
        head = struct.pack("<4sBBQIIIB", b"OggS", 0, flag, end, 1, seq, 0, len(packets))
        buf = bytearray(head+bytes(map(len, packets))+b"".join(packets))
        crc = 0
        for byte in buf:
            crc ^= byte << 24
            for _ in range(8):
                crc = ((crc << 1) ^ (0x04c11db7 if crc >> 31 else 0)) & 0xffffffff
        struct.pack_into("<I", buf, 22, crc)
        return buf

    header = b"OpusHead"+struct.pack("<BBHIhB", 1, 2, 0, 48000, 0, 0)
    (folder/"D.opus").write_bytes(page(0, 2, 0, [header]) +
                                  page(1, 0, 0, [b"OpusTags"+bytes(8)]) +
                                  page(2, 4, 48000, [bytes.fromhex("f8fffe")]*50))
    return expected


def run(root, script, *args, resume=False):
    if not resume:
        (root/".vmusic-library-v2.state").unlink(missing_ok=True)
    sock = root/"sock"
    sock.mkdir(exist_ok=True)
    config = root/"asound.conf"
    config.write_text('pcm.null { type null }\npcm.!default { type file slave.pcm "null" '
                      f'file "{root}/pcm" format "raw" }}\n')
    (root/"pcm").unlink(missing_ok=True)
    (root/"script").write_text(script)
    env = dict(os.environ, HH_OPENMAX="1", HOME=str(root), XDG_RUNTIME_DIR=str(sock), WAYLAND_DISPLAY="wayland-0",
               ALSA_CONFIG_PATH=str(config), VWIN_LOOK_DIR=str(root), HH_LOOK=str(root))
    with subprocess.Popen([build/"hh", sock, "/usr/share/fonts/inter", root/"script",
                           str(1440*scale), str(900*scale)], env=env,
                          stderr=subprocess.DEVNULL) as hh:
        time.sleep(.15)
        subprocess.run([app, *args], env=env, check=True, timeout=7)
        assert hh.wait(timeout=5) == 0


def lists():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        folder = root/"Downloads"
        folder.mkdir()
        expected = fixtures(folder)
        for song, size in [("A.wav", len(expected)), ("B.flac", len(expected)),
                           ("C.mp3", 1152*8*100), ("D.opus", 48000*8)]:
            run(root, "900 chord 29 17\n1150 quit\n", folder/song)
            output = (root/"pcm").read_bytes()
            assert len(output) == size, (song, len(output), size)
            if song[0] in "AB":
                assert output == expected
            print(song, "passed")
        # Rate two tracks, then create a playlist from the first row's menu.
        run(root, """400 click 1398 151
550 click 1364 203
700 rclick 490 151
850 click 548 243
1050 click 533 112
1250 key 50
1350 key 23
1450 key 45
1650 key 28
1900 chord 29 17
2150 quit
""")
        library = root/".vmusic-library-v2"
        lines = library.read_text().splitlines()
        assert lines[1] == "P\tmix", lines[:4]
        assert lines[2].startswith("S\t4\t1\t") and lines[3].startswith("S\t2\t0\t")
        # Filter to rated songs, change B to 5, then seek halfway through A in mix.
        run(root, """400 click 570 70
600 click 590 183
800 click 1415 203
1050 click 90 468
1300 click 720 876
1550 key 57
2150 chord 29 17
2400 quit
""")
        assert library.read_text().splitlines()[3].startswith("S\t5\t0\t")
        # (the first 5 ms after a seek come up softly)
        heard, soft = (root/"pcm").read_bytes(), 240*8
        assert len(heard) == len(expected)//2 and heard[soft:] == expected[len(expected)//2+soft:] and heard[:8] != expected[len(expected)//2:][:8]
        print("Ratings, filter, playlist, persistence and seek passed")
        # Add C to mix. C opens a new ALSA stream at 44.1 kHz after A at 48 kHz.
        run(root, """400 click 90 468
600 click 720 70
800 click 900 208
1000 click 276 24
1250 click 480 151
1360 click 480 151
2150 chord 29 17
2400 quit
""")
        assert library.read_text().splitlines()[4].startswith("S\t0\t1\t")
        assert (root/"pcm").read_bytes() == bytes(1152*8*100)
        print("Playlist membership and automatic advance passed")


# The right panel uses the same geometry at either logical scale.
def panels():
    with tempfile.TemporaryDirectory() as temp:
        import math
        import zlib
        root = Path(temp)
        folder = root/"Downloads"
        folder.mkdir()
        song = folder/"Two Words.wav"
        with wave.open(str(song), "wb") as out:
            out.setparams((2, 2, 48000, 0, "NONE", ""))
            out.writeframes(b"".join(struct.pack("<hh", int(12000*math.sin(i*math.tau*440/48000)), 0)
                                     for i in range(144000)))
        library = root/".vmusic-library-v2"
        library.write_text(f"V-Music 1\nS\t0\t0\t{song}\n")
        run(root, """400 click 1388 834
600 down 1236 188
750 up
900 down 1280 240
1020 up
1180 click 1217 291
1340 click 1215 72
1500 click 1118 72
1680 click 1319 72
1830 key 1
2000 key 57
6200 chord 29 17
6400 quit
""")
        settings = Path(str(library)+".speed")
        assert settings.read_text().split() == "75 -3 0 0 45 0 100 0 1 0".split(), settings.read_text()
        samples = [pair[0] for pair in struct.iter_unpack("<ii", (root/"pcm").read_bytes())]
        assert len(samples) == 192000, len(samples)
        hz = sum(a < 0 <= b for a,b in zip(samples[4800:-4800], samples[4801:-4800]))*48000/182400
        assert abs(hz-370) < 3, hz
        print("Speed, pitch, VoidEngine, save, reset, load and Escape passed")
        run(root, """400 click 1327 834
550 down 1360 201
650 up
760 down 1253 246
870 up
980 down 1333 291
1090 up
1200 click 1215 72
1320 click 1118 72
1450 click 1319 72
1580 click 1215 72
1800 chord 29 17
2000 quit
""")
        def saved():       # preamp, bypass, Simple, ten bands, 16 bands and parametric (Hz, level, Q); levels in tenths of a dB
            head, *numbers = Path(str(library)+".eq").read_text().splitlines()
            v = list(map(int, numbers))
            assert head == "V-Music EQ 2" and len(v) == 32+3*v[31], (head, v)
            return v[0], v[1], v[2:5], v[5:15], v[15:31], [v[i:i+3] for i in range(32, len(v), 3)]
        levels = saved()
        assert levels == (0, 0, [60,-60,30], [0]*10, [0]*16, []), levels
        print("Simple EQ bass, mid, treble and preset round trip passed")
        run(root, """400 click 1327 834
480 click 1206 117
550 down 1149 394
670 up
850 click 1379 117
1050 click 1190 370
1230 down 1287 253
1370 move 1259 223
1500 up
1650 wheel -1
1830 click 1215 72
2050 chord 29 17
2250 quit
""")
        levels = saved()
        assert levels[3] == [60]+[0]*9 and len(levels[5]) == 1, levels
        assert 420<levels[5][0][0]<570 and levels[5][0][1:] == [60,11], levels
        print("Graphic EQ, parametric drag and wheel Q passed")
        # 16 bands: drag 2 kHz up, a step more, two notches of the wheel; 20 Hz down and a step less.
        # Parametric: three bands, delete the first, move the second of the rest by a step in all three values.
        run(root, """400 click 1327 834
500 click 1292 117
600 down 1316 424
700 move 1316 394
800 up
900 click 1396 539
1000 move 1339 539
1100 wheel -1
1150 wheel -1
1250 down 1131 424
1350 move 1131 454
1450 up
1550 click 1282 539
1650 click 1379 117
1750 click 1190 370
1850 down 1288 253
1950 move 1200 253
2050 up
2150 click 1190 370
2250 click 1190 370
2350 click 1404 458
2450 click 1120 492
2550 click 1187 415
2650 click 1218 415
2750 click 1409 415
2850 click 1215 72
2950 click 1118 72
3050 click 1319 72
3150 click 1215 72
3350 chord 29 17
3550 quit
""")
        levels = saved()
        assert levels[4] == [-61]+[0]*9+[63]+[0]*5, levels
        assert levels[5] == [[1000,0,10],[1010,-1,11]], levels
        # A preset from before the 16 bands, in whole dB, is saved in the new form.
        Path(str(library)+".eq").write_text("0 0 0 0 0 0 0 0 0 4 -6 0 2 35 6 8 4284 2 25 1 0 -2".replace(" ", "\n")+"\n")
        run(root, "400 click 1327 834\n550 click 1319 72\n700 click 1215 72\n900 chord 29 17\n1100 quit\n")
        levels = saved()
        assert levels == (-60, 0, [10,0,-20], [0]*9+[40], [0]*16, [[35,60,8],[4284,20,25]]), levels
        print("16 bands, exact steps, choosing and deleting bands and an older preset passed")

        def chunk(name,data):
            return struct.pack(">I",len(data))+name+data+struct.pack(">I",zlib.crc32(name+data))
        colour = bytes([255,145,16])
        png = (b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",48,48,8,2,0,0,0))+
               chunk(b"IDAT",zlib.compress((b"\0"+colour*48)*48))+chunk(b"IEND",b""))
        image = folder/"cover.png"
        image.write_bytes(png)
        assert "Unknown artist\tUnknown album" in library.read_text()
        run(root, """350 rclick 470 151
490 click 540 275
620 click 700 87
700 chord 29 30
780 key 45
900 click 1118 243
1060 click 600 167
1240 click 628 360
1680 chord 29 17
1820 quit
""")
        assert png in song.read_bytes()
        image.unlink()
        library.write_text(f"V-Music 1\nS\t0\t0\t{song}\n")
        run(root, f"450 shot {root}/cover.ppm\n600 key 57\n1150 chord 29 17\n1320 quit\n")
        assert "\tx\tUnknown artist" in library.read_text()
        assert (root/"cover.ppm").read_bytes().count(colour)>4000
        assert len((root/"pcm").read_bytes()) == 144000*8
        print("File tag edit, embedded cover and reimport passed")


run_parts(lists, panels)
