"""Run with B pointing to a plain build. APP can select a staged vmusic."""
import ctypes as ct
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
    run(root, """400 click 400 70
600 click 400 183
800 click 1415 203
1050 click 90 428
1300 click 720 876
1550 key 57
2150 chord 29 17
2400 quit
""")
    assert library.read_text().splitlines()[3].startswith("S\t5\t0\t")
    assert (root/"pcm").read_bytes() == expected[len(expected)//2:]
    print("Ratings, filter, playlist, persistence and seek passed")
    # Add C to mix. C opens a new ALSA stream at 44.1 kHz after A at 48 kHz.
    run(root, """400 click 90 428
600 click 535 70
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
    levels = list(map(int, Path(str(library)+".eq").read_text().split()))
    assert levels[-3:]==[6,-6,3], levels
    print("Simple EQ bass, mid, treble and preset round trip passed")
    run(root, """400 click 1327 834
480 click 1249 117
550 down 1149 394
670 up
850 click 1363 117
1050 click 1190 370
1230 down 1287 253
1370 move 1259 223
1500 up
1650 wheel -1
1830 click 1215 72
2050 chord 29 17
2250 quit
""")
    levels = list(map(int, Path(str(library)+".eq").read_text().split()))
    assert len(levels)==19 and levels[0]==6 and levels[12]==1, levels
    assert 420<levels[13]<570 and levels[14]==6 and levels[15]!=10, levels
    print("Graphic EQ, parametric drag and wheel Q passed")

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
