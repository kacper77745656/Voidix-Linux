"""Writes songs of V-Media for the tests."""
import struct

def vmedia_song(path, level, seconds):
    """A song of V-Media, in its first format: one recording of a constant level in one clip."""
    frames = seconds*48000
    effects = [100, *[0]*10, 1000, 0, 60, 250, 0, -18, 1, 10, 120]
    numbers = [1, 1, 120, 0, 0, 4, 2, 1, 3, *effects, *[0]*(4*16+8), *[0]*(9*(5+16)), 0, 0, 0, frames, 0, 0, 0, 0, frames]
    recording = [4, b"Loop", 2, 48000, 16, frames]
    path.write_bytes(b"VMP1"+b"".join(n if isinstance(n, bytes) else struct.pack("<q", n) for n in numbers+recording)
                     + struct.pack("<hh", level, level)*frames)
