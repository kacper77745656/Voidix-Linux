import av, numpy as np
# H.264: 320x240, 60 frames of moving test pattern, High profile with B-frames, written as raw Annex B.
out = av.open('t.h264', 'w', format='h264')
st = out.add_stream('libx264', rate=30)
st.width, st.height, st.pix_fmt = 320, 240, 'yuv420p'
st.options = {'preset': 'fast', 'profile': 'high', 'bf': '2', 'g': '20'}
rng = np.random.default_rng(1)
for i in range(60):
    a = np.zeros((240, 320, 3), np.uint8)
    a[:, :, 0] = (np.arange(320)[None, :] + i * 4) % 256
    a[:, :, 1] = (np.arange(240)[:, None] * 2 + i * 3) % 256
    a[:, :, 2] = rng.integers(0, 40, (240, 320))
    f = av.VideoFrame.from_ndarray(a, format='rgb24').reformat(format='yuv420p')
    f.pts = i
    for p in st.encode(f): out.mux(p)
for p in st.encode(None): out.mux(p)
out.close()
# AAC-LC: 2 seconds of a stereo tone sweep, ADTS.
out = av.open('t.aac', 'w', format='adts')
st = out.add_stream('aac', rate=44100)
st.layout = 'stereo'
t = np.arange(44100 * 2) / 44100.0
sig = (0.4 * np.sin(2 * np.pi * (300 + 400 * t) * t)).astype(np.float32)
sig2 = (0.3 * np.sin(2 * np.pi * 880 * t)).astype(np.float32)
data = np.stack([sig, sig2])
fr = av.AudioFrame.from_ndarray(data, format='fltp', layout='stereo')
fr.sample_rate = 44100
for p in st.encode(fr): out.mux(p)
for p in st.encode(None): out.mux(p)
out.close()
