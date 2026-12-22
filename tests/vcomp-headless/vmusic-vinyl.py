"""Exercise the record's frame callbacks with an isolated paced audio stream."""
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time
import wave

build = Path(os.environ["B"])
app = os.environ.get("APP", build / "desktop/vapps/vmusic")
scale = int(os.getenv("HH_SCALE", "1"))
rate = int(os.getenv("TEST_FRAME_RATE", "60"))

with tempfile.TemporaryDirectory(prefix="vmusic-vinyl.") as name:
    root = Path(name)
    for directory in ("sock", "Downloads", "trusted.d"):
        (root / directory).mkdir()
    song = root / "Downloads/Song.wav"
    with wave.open(str(song), "wb") as out:
        out.setparams((2, 2, 48000, 0, "NONE", ""))
        out.writeframes(b"".join(struct.pack("<hh", v, v) for v in
                        (int(500*math.sin(i*2*math.pi*220/48000)) for i in range(480000))))
    plugin = os.getenv("VA_PLUGIN", "/usr/lib/alsa-lib/libasound_module_pcm_voidix.so")
    (root / "alsa").write_text(f'pcm_type.voidix {{ lib "{plugin}" }}\n' +
                             Path("core/vaudio/asound.conf").read_text())
    (root / "script").write_text(f"""350 click 46 850
1500 shot {root}/playing.ppm
2600 key 57
3000 shot {root}/pause1.ppm
3400 shot {root}/pause2.ppm
3500 key 57
3800 shot {root}/resume.ppm
4200 chord 29 17
4350 quit
""")
    env = dict(os.environ, HOME=name, XDG_RUNTIME_DIR=str(root / "sock"),
               WAYLAND_DISPLAY="wayland-0", HH_LOOK=name, VWIN_LOOK_DIR=name,
               ALSA_CONFIG_PATH=str(root / "alsa"), VAUDIO_SOCKET=str(root / "va"),
               HH_SCALE=str(scale), HH_OPENMAX="1")
    with open(root / "mixer.log", "w") as mixer_log, open(root / "trace", "w") as trace:
        mixer = subprocess.Popen([os.getenv("VA", "/usr/bin/vaudio"), "--listen", root / "va",
                                  "--sink32", root / "out", "--app", "vmusic",
                                  "--playing", root / "playing", "--recording", root / "recording",
                                  "--trusted-dir", root / "trusted.d", "--trusted-file", root / "trusted",
                                  "--idle-ms", "600", "--linger-ms", "300"],
                                 stdout=mixer_log, stderr=mixer_log)
        try:
            with subprocess.Popen([build / "hh", root / "sock", "/usr/share/fonts/inter",
                                   root / "script", str(1440*scale), str(900*scale)],
                                  env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as hh:
                time.sleep(.15)
                subprocess.run([app, song], env=dict(env, WAYLAND_DEBUG="1"),
                               stdout=trace, stderr=trace, timeout=8, check=True)
                assert hh.wait(timeout=5) == 0
        finally:
            mixer.terminate()
            mixer.wait(timeout=3)
    paused = (root / "pause1.ppm").read_bytes()
    assert paused == (root / "pause2.ppm").read_bytes()
    assert paused != (root / "resume.ppm").read_bytes()
    assert paused != (root / "playing.ppm").read_bytes()
    # Ignore startup sync callbacks. Require a sustained frame rate while playing.
    frames = [int(match[1]) for line in (root / "trace").read_text().splitlines()
              if (match := re.search(r"wl_callback#\d+\.done\((\d+)\)", line))
              and 500 <= int(match[1]) <= 2500]
    assert len(frames) >= rate*1.5, len(frames)
    print(f"V-Music vinyl at {scale}x: {len(frames)/2:.1f} callbacks/s, pause and resume passed")
