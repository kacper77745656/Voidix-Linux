# VoidEngine listening tests

Two offline [pitch experiments](../../../docs/voidengine.md) for V-Music.
The waveform path searches for similar stereo overlaps and anchors attacks
to the output clock. The spectral path advances phase at peaks, locks
neighbouring bins together and moves coherent attacks by their group delay.
Both use one fractional sinc resampler. They use memory proportional to the
length of the excerpt and accept at most 15 seconds.

## Build and run

Use a plain Voidix environment with the m88 FFmpeg, Signalsmith Linear and
Signalsmith Stretch dependencies. For a staged build, set AUDIO_DEPS to the
staged usr directory and include its lib directory in LD_LIBRARY_PATH.
From the repository root, run the following with local test recordings in
stereo interleaved float32 little-endian PCM, 48 kHz, without a WAV header.

```sh
lab=tools/voidix/voidengine
out=$(mktemp -d)
sh "$lab/build.sh" "$out"
python3 "$lab/listen.py" "$out/sets" --build "$out/compare" --sources voice.raw mix.raw
python3 "$lab/listen.py" "$out/sets"
```

The build runs the DSP checks. Each comparison uses the same excerpt in
Normal, m88 High Quality with formants off and both prototypes at +3 or −3
semitones. Each round includes one hidden repeat. The samples are shuffled
again on launch. Start with quiet playback. Use A through E to switch
during a loop, Space to pause and 0 to restart. Pick a favourite or a tie
before pressing R to reveal the names. Press N for the next round or Q
to quit. Results stay in the terminal.

The preparation script estimates the global offset for Normal from the
millisecond energy envelope, trims the common interval and fades both
ends. Local timing differences are retained. Fixed per-render attenuation
targets at most −18 LUFS and reserves at least 1 dB of estimated peak
headroom. It checks the signed 32-bit renders for a spread of at most
0.2 LU and estimates intersample peaks at 4×. It rejects invalid sets.
Playback switches at the current position with a short crossfade. The
player uses aplay and blocks on keyboard input and audio pipe capacity.

For an individual render, the command takes a method, channel count, sample
rate, semitone change and speed. It accepts mono or stereo float32 PCM.
Output is floating point **before gain adjustment** and can exceed full
scale. Measure the result before auditioning it.

```sh
"$out/compare" wave 2 48000 3 1 < voice.raw > "$out/up.raw"
"$out/compare" meter 2 48000 0 1 < "$out/up.raw"
```

The other methods are `phase`, `normal`, `hq` and `formants`. The last one
enables m88 formant compensation. The meter accepts 48 kHz stereo only.

The first private comparison used isolated vocals and mixes from the
[MUSDB18 sample set](https://sigsep.github.io/datasets/musdb.html).
Keep recordings and rendered files outside the repository.
