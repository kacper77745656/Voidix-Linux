"""A scheduling stall must not insert silence into already buffered audio."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

class Spec(C.Structure):
    _fields_ = [("format", C.c_int), ("rate", C.c_uint), ("channels", C.c_uint8)]

lib = C.CDLL(str(Path(sys.argv[1]).resolve()))
for name in ("threaded_mainloop_new", "context_new", "stream_new", "stream_cork"):
    getattr(lib, "pa_" + name).restype = C.c_void_p
lib.pa_stream_writable_size.restype = C.c_size_t
lib.pa_stream_write.argtypes = [C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p, C.c_int64, C.c_int]

with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    os.environ["VAUDIO_SOCKET"] = str(d / "sock")
    mixer = subprocess.Popen(["vaudio", "--listen", d / "sock", "--sink", d / "mix",
                              "--playing", d / "playing", "--recording", d / "recording",
                              "--idle-ms", "300", "--linger-ms", "200"], stdout=subprocess.DEVNULL)
    try:
        for _ in range(100):
            if (d / "sock").exists():
                break
            time.sleep(.01)
        loop = C.c_void_p(lib.pa_threaded_mainloop_new())
        ctx = C.c_void_p(lib.pa_context_new(loop, b"jitter"))
        assert lib.pa_context_connect(ctx, None, 0, None) == 0
        spec = Spec(3, 48000, 2)
        stream = C.c_void_p(lib.pa_stream_new(ctx, b"jitter", C.byref(spec), None))
        assert lib.pa_stream_connect_playback(stream, None, None, 1, None, None) == 0
        frame = b"\x39\x30\xc7\xcf"
        chunk = frame * 960
        sent = 0
        while lib.pa_stream_writable_size(stream):
            assert lib.pa_stream_write(stream, chunk, len(chunk), None, 0, 0) == 0
            sent += 960
        lib.pa_stream_cork(stream, 0, None, None)
        start = time.monotonic()
        stalled = False
        while sent < 96000:
            if not stalled and time.monotonic() - start >= .35:
                stalled = True
                subprocess.run([sys.executable, "-c",
                                "import os, signal, sys, time; p=int(sys.argv[1]); "
                                "os.kill(p, signal.SIGSTOP); time.sleep(.12); os.kill(p, signal.SIGCONT)",
                                str(os.getpid())], check=True)
            if lib.pa_stream_writable_size(stream):
                assert lib.pa_stream_write(stream, chunk, len(chunk), None, 0, 0) == 0
                sent += 960
            else:
                time.sleep(.005)
        time.sleep(.65)
        lib.pa_stream_unref(stream)
        lib.pa_context_unref(ctx)
        lib.pa_threaded_mainloop_free(loop)
        data = (d / "mix").read_bytes()
        first, last = data.find(frame), data.rfind(frame)
        assert first >= 0
        body = data[first:last + 4]
        assert body == frame * sent, f"buffered sound contained {(len(body) // 4) - body.count(frame)} interrupted frames; {sent - body.count(frame)} missing"
        print("PASS: all 96000 frames contiguous through a 120 ms scheduling stall")
    finally:
        mixer.terminate()
        mixer.wait()
