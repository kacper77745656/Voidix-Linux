"""Check native 32-bit playback and the converter's passband and alias rejection."""
import ctypes as C
import math
import os
from pathlib import Path
import struct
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

def play(rate, fmt, data):
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        os.environ["VAUDIO_SOCKET"] = str(d / "sock")
        proc = subprocess.Popen(["vaudio", "--listen", d / "sock", "--sink32", d / "mix",
                                 "--playing", d / "playing", "--recording", d / "recording"],
                                stdout=subprocess.DEVNULL)
        try:
            for _ in range(100):
                if (d / "sock").exists():
                    break
                time.sleep(.01)
            loop = C.c_void_p(lib.pa_threaded_mainloop_new())
            ctx = C.c_void_p(lib.pa_context_new(loop, b"quality"))
            assert lib.pa_context_connect(ctx, None, 0, None) == 0
            spec = Spec(fmt, rate, 2)
            stream = C.c_void_p(lib.pa_stream_new(ctx, b"quality", C.byref(spec), None))
            assert lib.pa_stream_connect_playback(stream, None, None, 1, None, None) == 0
            block = rate // 50 * 8
            offset = 0
            while offset < len(data):
                if lib.pa_stream_writable_size(stream):
                    chunk = data[offset:offset + block]
                    assert lib.pa_stream_write(stream, chunk, len(chunk), None, 0, 0) == 0
                    offset += len(chunk)
                else:
                    break
            lib.pa_stream_cork(stream, 0, None, None)
            deadline = time.monotonic() + 5
            while offset < len(data):
                assert time.monotonic() < deadline
                if lib.pa_stream_writable_size(stream):
                    chunk = data[offset:offset + block]
                    assert lib.pa_stream_write(stream, chunk, len(chunk), None, 0, 0) == 0
                    offset += len(chunk)
                else:
                    time.sleep(.005)
            time.sleep(.65)
            lib.pa_stream_unref(stream)
            lib.pa_context_unref(ctx)
            lib.pa_threaded_mainloop_free(loop)
            return (d / "mix").read_bytes()
        finally:
            proc.terminate()
            proc.wait()

# Nonzero low bits would disappear in the former S16 transport.
raw = b"".join(struct.pack("<ii", 0x12340000 + i, -0x12340000 - i) for i in range(48000))
result = play(48000, 7, raw)
assert raw in result, "32-bit samples were changed or interrupted"
print("PASS: native 48 kHz S32 stereo is bit-exact")

def tone(rate, hz):
    return b"".join(struct.pack("<ff", x, x) for i in range(rate)
                    for x in [.5 * math.sin(2 * math.pi * hz * i / rate)])

# Ignore the finite filter's onset/ending and the hardware buffer's silence.
def central(data):
    samples = [v[0] / 2**31 for v in struct.iter_unpack("<ii", data)]
    first = next(i for i, x in enumerate(samples) if x)
    return samples[first + 2000:first + 46000]

v = central(play(44100, 5, tone(44100, 18000)))
n = len(v)
assert n == 44000
a = 2 / n * sum(x * math.cos(2 * math.pi * 18000 * i / 48000) for i, x in enumerate(v))
b = 2 / n * sum(x * math.sin(2 * math.pi * 18000 * i / 48000) for i, x in enumerate(v))
amplitude = math.hypot(a, b)
error = math.sqrt(sum((x - a * math.cos(2 * math.pi * 18000 * i / 48000)
                        - b * math.sin(2 * math.pi * 18000 * i / 48000))**2
                      for i, x in enumerate(v)) / n)
assert .48 <= amplitude <= .52 and error < .0003, (amplitude, error)
print(f"PASS: 44.1 to 48 kHz, 18 kHz amplitude {amplitude:.5f}, residual RMS {error:.7f}")

v = central(play(96000, 5, tone(96000, 30000)))
rms = math.sqrt(sum(x*x for x in v) / len(v))
assert rms < .0003, rms
print(f"PASS: 96 to 48 kHz rejects 30 kHz out-of-band signal (RMS {rms:.7f})")
