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


def run(root, script, *args):
    sock = root/"sock"
    sock.mkdir(exist_ok=True)
    config = root/"asound.conf"
    config.write_text('pcm.null { type null }\npcm.!default { type file slave.pcm "null" '
                      f'file "{root}/pcm" format "raw" }}\n')
    (root/"pcm").unlink(missing_ok=True)
    (root/"script").write_text(script)
    env = dict(os.environ, HOME=str(root), XDG_RUNTIME_DIR=str(sock), WAYLAND_DISPLAY="wayland-0",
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
    # Rate two songs. Create a playlist from the first track's menu.
    run(root, """450 click 673 318
650 click 625 372
850 click 705 316
1050 click 334 350
1250 key 50
1350 key 23
1450 key 45
1650 key 28
1900 chord 29 17
2150 quit
""")
    library = root/".vmusic-library"
    lines = library.read_text().splitlines()
    assert lines[1] == "P\tmix"
    assert lines[2].startswith("S\t4\t1\t") and lines[3].startswith("S\t2\t0\t")
    # Reopen. Filter to 2 stars, change the first visible row to 5 and return
    # to All. Open the playlist and seek halfway into the single WAV track.
    run(root, """450 click 450 261
650 click 694 318
850 click 285 261
1050 click 995 160
1250 click 314 320
1450 click 974 634
1650 key 57
2200 chord 29 17
2450 quit
""")
    assert library.read_text().splitlines()[3].startswith("S\t5\t0\t")
    assert (root/"pcm").read_bytes() == expected[len(expected)//2:]
    print("Ratings, filter, playlist, persistence and seek passed")
    # Add C to the playlist through its Add screen. Starting A should
    # automatically play C next, skipping B and stopping before D.
    run(root, """450 click 995 160
650 click 314 320
850 click 538 216
1050 click 310 362
1250 click 695 215
1450 click 340 316
2150 chord 29 17
2400 quit
""")
    assert library.read_text().splitlines()[4].startswith("S\t0\t1\t")
    assert (root/"pcm").read_bytes() == bytes(1152*8*100)
    print("Playlist add and automatic advance passed")
