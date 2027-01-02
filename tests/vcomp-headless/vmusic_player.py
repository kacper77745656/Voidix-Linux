"""What the V-Music tests share: a home with made-up songs, and parts that run at the same time (B: a plain build; APP: another
vmusic; words on the command line: only the parts of these names)."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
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

    def run(self, script, *files, end_after=None, longest=9, size=(1440, 900)):
        """end_after: the computer goes off after so many seconds, which ends the app with SIGTERM. longest: of the script, in seconds."""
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
                               str(size[0]*scale), str(size[1]*scale)], env=env, stderr=subprocess.DEVNULL) as hh:
            time.sleep(.15)
            player = subprocess.Popen([app, *files], env=env)
            if end_after:
                time.sleep(end_after)
                player.terminate()
            assert player.wait(timeout=longest) == 0
            assert hh.wait(timeout=5) == 0

    def heard(self):
        """The songs that played, in their order, by the level of each second."""
        file = self.root/"pcm"
        data = file.read_bytes() if file.exists() else b""
        # (a little into each: after a seek the first 5 ms come up softly)
        return [round(struct.unpack_from("<i", data, at)[0]/65536/1000)-1 for at in range(2400, len(data), SECOND)]

    def lists(self):
        return [int(line.split("\t")[2], 16) for line in self.library.read_text().splitlines() if line.startswith("S\t")]


def player(songs, playlists=()):
    temp = tempfile.TemporaryDirectory()
    result = Player(Path(temp.name), songs, playlists)
    result.temp = temp
    return result


def run_parts(*parts):
    """Four at a time: each has a window and a sound file of its own, and the clicks in it need the computer to keep up."""
    wanted = [part for part in parts if len(sys.argv) < 2 or part.__name__ in sys.argv[1:]]
    failed, turn = [], threading.Semaphore(4)

    def one(part):
        with turn:
            try:
                part()
            except BaseException:
                failed.append(part.__name__)
                traceback.print_exc()
    threads = [threading.Thread(target=one, args=(part,)) for part in wanted]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    sys.exit(f"failed: {failed}" if failed else 0)
