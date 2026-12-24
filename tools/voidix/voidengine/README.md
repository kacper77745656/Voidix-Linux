# VoidEngine listening tests

Offline [pitch research](../../../VoidEngine.md) for V-Music and V-Media. The two
independent timing choices are Normal and VoidEngine. All other labels here
identify comparison tools or historical controls.
The waveform path searches for similar stereo overlaps and anchors attacks
to the output clock. The spectral path advances phase at peaks, locks
neighbouring bins together and separates attacks from sustained notes.
It adapts the bass window to the stability of the low frequencies. Stereo
direction helps separate voices when they briefly share a spectral peak.
Above 1 kHz it plays the original waveform with phase-matched joins.
Both use one fractional sinc resampler. The offline tools collect up to 15
seconds for measurement and fixed gain. The apps use the same spectral
engine with bounded history and linked peak protection after effects.
The m88 comparator in m88.cpp keeps the previous Signalsmith timing path.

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

The build runs the DSP checks, including `quality` for vibrato, six chord
fundamentals, eight chords, 96 stereo crossings, rapid clicks, noise bursts and
percussion over a chord in both channels. `pulse` checks notes that
follow without a gap, the texture of chords, ringing tones, held notes under
a melody, vibrato and stereo width against a plain resample. The build also
runs six vowel cases and checks for spillover, bypass and stereo routing.
Run `"$out/quality" --full` for 432 crossings. Their number of dips is judged,
since any single one depends on chance phases. For a blind comparison
with the previous refinement, build it separately and substitute its
`compare` for the waveform control. Use `f02ccb5` instead of `9427bc3`
for the original spectral implementation.

```sh
mkdir "$out/original"
git archive 9427bc3 "$lab" desktop/vapps | tar -x -C "$out/original"
sh "$out/original/$lab/build.sh" "$out/control"
python3 "$lab/listen.py" "$out/blind" --build "$out/compare" \
    --control "$out/control/compare" --shifts -1 1 -3 3 --sources voice.raw mix.raw
python3 "$lab/listen.py" "$out/blind"
```

By default each comparison uses the same excerpt in
Normal, m88 High Quality with formants off and both prototypes at +3 or −3
semitones. With `--shifts`, give distinct nonzero signed integers from
−12 to +12. Each round includes one hidden repeat. The samples are shuffled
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
For processed spectral audio `phase` measures 4× intersample peaks after
resampling and applies one stereo-linked attenuation to the entire render
if needed. Neutral playback bypasses the guard. Use `phase-raw` to measure
unprotected output. The raw tap and control outputs can exceed full scale.

```sh
"$out/compare" phase 2 48000 3 1 < voice.raw > "$out/up.raw"
"$out/compare" meter 2 48000 0 1 < "$out/up.raw"
```

Use `protect` with neutral ratios to apply the same gain after additional
offline effects. It reports attenuation in dB on stderr. Keep the entire
excerpt together. Applying independent gains to blocks will introduce jumps.

The historical controls are `wave`, `normal`, `hq` and `formants`. The last one
enables m88 formant compensation. The meter accepts 48 kHz stereo only.

## Keep formants

Append `--keep-formants` to `phase` or `phase-raw` for independent pitch
changes. The default is off. For a current comparison, run

```sh
"$out/vowels" --full
python3 "$lab/listen.py" "$out/formants" --build "$out/compare" --formants --sources voice.raw mix.raw
python3 "$lab/listen.py" "$out/formants"
```

The historical off-path comparison requires the same underlying pitch
algorithm on both sides. To reproduce the detector-only change, run

```sh
mkdir "$out/detector"
git archive 2adbc95 "$lab" desktop/vapps | tar -x -C "$out/detector"
sh "$out/detector/$lab/build.sh" "$out/detector-bin"
mkdir "$out/before"
git archive 6e2a64c "$lab" desktop/vapps | tar -x -C "$out/before"
sh "$out/before/$lab/build.sh" "$out/baseline"
sh "$lab/check-formants.sh" "$out/detector-bin" "$out/baseline" voice.raw mix.raw
```

The full synthetic run covers 54 vowels. Both runs check spillover on
hiss, a plucked string, a stationary chord and three layered vowels.
The song check takes audible
stereo 48 kHz sources and compares the raw and protected float PCM byte
for byte with the control at ±3 semitones and 1×. It checks protected
peaks with the option both off and on. After the filename and shift,
each row gives the three outputs of `score --envelope INPUT OFF ON` on
raw renders. The first two are RMS envelope errors in dB against the
original source. The last is RMS(on − off) / RMS(off), useful for spotting
changes on non-vocal stems. See the [measurement notes](../../../VoidEngine.md#vocal-formant-preservation).
The blind set compares m88 High Quality and VoidEngine with each setting.
For a labelled comparison, run `python3 "$lab/listen.py" "$out/formants" --named`.
In a formant set, A and B play VoidEngine with Keep formants off and on.
C and D do the same for m88 High Quality. Named playback keeps the order
fixed and omits the hidden repeat. The default stays blind.

To compare detector revisions, repeat the song check with `39c3c6c`
as the current build and the same `6e2a64c` control. Compare the second
error on vocals and the relative RMS change on non-vocal stems. A lower
envelope error on an instrument can still mean unwanted coloration.

## Song measurements

Use the stereo 48 kHz fixtures and archive order in the
[protocol](../../../VoidEngine.md#stereo-song-comparison). For each signed
pitch render a linked reference and a 1× candidate from the same input.
The full precision ratio skips stretching in the linked reference.

```sh
st=3
ratio=$(python3 -c 'import math,sys; print(math.exp2(float(sys.argv[1])/12))' "$st")
"$out/compare" phase-raw 2 48000 "$st" "$ratio" < mix.raw > "$out/ref.raw"
"$out/compare" phase 2 48000 "$st" 1 < mix.raw > "$out/candidate.raw"
"$out/score" "$out/candidate.raw" "$out/ref.raw" "$st"
```

The seven columns give the global lag in milliseconds, mean and 95th
percentile distance ×100 for 1,024 then 4,096 samples, the count of samples
above full scale and estimated dBTP. Repeat with `phase-raw` for overshoots
and the frozen executable's `phase` for the control. Scores describe local
spectra. Listen separately for timing, tone and stereo image.

The first private comparison used isolated vocals and mixes from the
[MUSDB18 sample set](https://sigsep.github.io/datasets/musdb.html).
Keep recordings and rendered files outside the repository.
