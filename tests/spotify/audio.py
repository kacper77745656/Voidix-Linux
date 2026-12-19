"""Exercise the packaged client ABI against an isolated vaudio file sink."""
from ctypes import CDLL, c_int, c_uint, c_uint8, c_uint64, c_size_t, c_void_p, Structure, byref
from pathlib import Path
from subprocess import Popen, check_output
from tempfile import TemporaryDirectory
from time import sleep
import os
import struct
import sys

app = Path(sys.argv[1]).resolve()
# Resolve the same soname and search path as the packaged launcher.
launcher = (app.parents[1] / "bin/spotify").read_text()
assert "export LD_LIBRARY_PATH=/usr/lib/spotify/tray\n" in launcher
path = str(app / "tray")
if os.environ.get("LD_LIBRARY_PATH") != path:
    os.execve(sys.executable, [sys.executable, *sys.argv], dict(os.environ, LD_LIBRARY_PATH=path))
lib = CDLL("libpulse.so.0")
assert str(app / "tray/libpulse.so.0") in Path("/proc/self/maps").read_text()
symbols = check_output(["strings", app / "spotify"]).splitlines()
required = {s.decode() for s in symbols if s.startswith(b"pa_") and s.replace(b"_", b"").isalnum()}
assert len(required) >= 48
for name in required:
    getattr(lib, name)

class Spec(Structure):
    _fields_ = [("format", c_int), ("rate", c_uint), ("channels", c_uint8)]

class Volume(Structure):
    _fields_ = [("channels", c_uint8), ("values", c_uint * 32)]

for name in ("threaded_mainloop_new", "threaded_mainloop_get_api", "context_new",
             "stream_new", "stream_flush", "stream_cork", "context_set_sink_input_volume"):
    getattr(lib, "pa_" + name).restype = c_void_p
lib.pa_stream_writable_size.restype = c_size_t
lib.pa_usec_to_bytes.restype = c_size_t
lib.pa_stream_write.argtypes = [c_void_p, c_void_p, c_size_t, c_void_p, c_uint64, c_int]

def prebuffer():
    # Spotify checks for zero writable bytes, then submits whole decoded
    # blocks while there is room. Reproduce the one-frame gap seen on m71.
    spec = Spec(5, 44100, 2)
    attr = (c_uint * 5)(0xffffffff, 88200, 0, 0, 0)
    stream = c_void_p(lib.pa_stream_new(ctx, b"prebuffer", byref(spec), None))
    assert stream and lib.pa_stream_connect_playback(stream, None, attr, 0x200b, None, None) == 0
    frame = struct.pack("<ff", .75, -.75)
    expected = struct.pack("<hh", 24576, -24576)
    for i in range(2):
        assert lib.pa_stream_writable_size(stream) == 88200
        assert lib.pa_stream_write(stream, frame * 11024, 88192, None, 0, 0) == 0
        assert lib.pa_stream_writable_size(stream) == 8
        assert lib.pa_stream_write(stream, frame * 512, 4096, None, 0, 0) == 0
        assert lib.pa_stream_writable_size(stream) == 0
        assert lib.pa_stream_write(stream, frame, 8, None, 0, 0) < 0
        assert lib.pa_stream_is_corked(stream) and expected not in samples()
        if not i:
            assert lib.pa_stream_flush(stream, None, None)
    assert lib.pa_stream_cork(stream, 0, None, None)
    sleep(.45)
    assert samples().count(expected) > 12000
    assert lib.pa_stream_writable_size(stream) == 88200
    lib.pa_stream_unref(stream)


def playback(spec, frame, expected):
    stream = c_void_p(lib.pa_stream_new(ctx, b"test", byref(spec), None))
    assert stream and lib.pa_stream_connect_playback(stream, None, None, 1, None, None) == 0
    assert lib.pa_stream_get_state(stream) == 2 and lib.pa_stream_is_corked(stream)
    n = lib.pa_usec_to_bytes(c_uint64(100000), byref(spec))
    data = frame * (spec.rate // 10)
    assert n == len(data)
    available = lib.pa_stream_writable_size(stream)
    assert n <= available < 2**32
    assert lib.pa_stream_write(stream, data, n, None, 0, 0) == 0
    assert lib.pa_stream_writable_size(stream) == available - n
    assert lib.pa_stream_write(stream, data, n - 1, None, 0, 0) < 0
    sleep(.08)
    assert expected not in samples()
    assert lib.pa_stream_flush(stream, None, None)
    assert lib.pa_stream_writable_size(stream) == available
    assert lib.pa_stream_write(stream, data, n, None, 0, 0) == 0
    assert lib.pa_stream_cork(stream, 0, None, None)
    sleep(.25)
    assert samples().count(expected) > 4000, samples().count(expected)
    assert lib.pa_stream_cork(stream, 1, None, None)
    volume = Volume()
    lib.pa_cvolume_set(byref(volume), 2, 32768)
    assert lib.pa_context_set_sink_input_volume(ctx, lib.pa_stream_get_index(stream),
                                                byref(volume), None, None)
    half = struct.pack("<hh", *(v // 8 for v in struct.unpack("<hh", expected)))
    assert lib.pa_stream_write(stream, data, n, None, 0, 0) == 0
    sleep(.08)
    assert samples().count(half) < 100
    assert lib.pa_stream_cork(stream, 0, None, None)
    sleep(.25)
    assert samples().count(half) > 4000, samples().count(half)
    # Continue after starvation and wrap the queue several times.
    before = samples().count(half)
    for _ in range(10):
        assert lib.pa_stream_write(stream, data, n, None, 0, 0) == 0
        sleep(.1)
    sleep(.2)
    assert samples().count(half) - before > 46000
    lib.pa_stream_disconnect(stream)
    lib.pa_stream_unref(stream)

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    os.environ["HOME"] = tmp
    os.environ["VAUDIO_SOCKET"] = str(root / "sock")
    sink = root / "mix"
    def samples():
        return sink.read_bytes() if sink.exists() else b""

    mixer = Popen(["vaudio", "--listen", root / "sock", "--sink", sink, "--app", "spotify",
                   "--playing", root / "playing", "--recording", root / "recording"])
    try:
        sleep(.15)
        assert (root / "sock").is_socket()
        loop = c_void_p(lib.pa_threaded_mainloop_new())
        api = c_void_p(lib.pa_threaded_mainloop_get_api(loop))
        ctx = c_void_p(lib.pa_context_new(api, b"test"))
        assert lib.pa_context_connect(ctx, None, 0, None) == 0
        assert lib.pa_context_get_state(ctx) == 4
        prebuffer()
        pcm = struct.pack("<hh", 8192, -8192)
        playback(Spec(3, 48000, 2), pcm, pcm)
        playback(Spec(5, 44100, 2), struct.pack("<ff", .5, -.5), struct.pack("<hh", 16384, -16384))
        lib.pa_context_disconnect(ctx)
        lib.pa_context_unref(ctx)
        lib.pa_threaded_mainloop_free(loop)
    finally:
        mixer.terminate()
        mixer.wait()
print(f"Spotify exports ({len(required)}), PCM, resampling, flush, pause, resume and volume passed")
