# Video decoding tests

- `run.sh [OUT]`: checks the minimal FFmpeg package (`recipes/ffmpeg`): makes an H.264 (High profile, B-frames, 60 frames) and an AAC-LC
  (2 s stereo) stream with PyAV (`gen.py`), decodes both with the built libavcodec (`dec.c`, run inside the dev root
  because the libraries need Voidix's glibc) and compares a hash of every frame with a reference FFmpeg decoding the same
  stream (`ref.py`). 2 checks, both ok (the output is bit for bit identical).
  Needs `pip install av numpy` and the dev root `/home/claude/build/vroot` (see `tests/sandbox`).
- What cannot be tested in the workspace (needs the laptop's GPU): the Intel driver (`recipes/intel-media-driver`) actually
  decoding, LibreWolf using it, the dma-buf hand-over to the compositor. On the laptop: `vainfo` (package `libva-utils`)
  must list profiles with `VAEntrypointVLD` for H264, VP9 and AV1; in LibreWolf `about:support` (Media and Graphics) shows
  hardware decoding; `MOZ_LOG=PlatformDecoderModule:5` prints which decoder is used.
