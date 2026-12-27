# VoidEngine

**V-Music and V-Media pitch and tempo blueprint · 2026-12-24 · in kit m95**

Both apps offer **Normal** and **VoidEngine** for independent timing.
V-Music’s saved quality flag still uses 0 and 1. High Quality presets now
select VoidEngine. Vinyl and Tape retain their linked timing paths.
The m88 algorithm remains available as an offline listening control.

## Streaming engine

The shared engine carries forward the spectral algorithm from `aeb006c`,
including [formant preservation](#vocal-formant-preservation),
[multi-resolution refinement](#multi-resolution-refinement) and the
[final correction on the combined mix](#recombining-attacks-and-sustained-notes).
The existing playback or render worker owns the analysis windows, phase
history, thirteen overlapping correction stages, the
[treble stage](#treble-from-the-source), two closing corrections and the
sinc resampler. The band below the treble runs [at a low rate](#less-loss-at-attacks-and-joins).
Circular buffers retain the necessary history across decoder calls.
The absolute frame clock determines duration. A drain completes the last
windows once. The 15-second limit applies only to lab excerpts.

V-Music protects the processed signal after EQ, gain and overlap. V-Media
protects it after effects and before quantization. A 4× peak estimate uses
64-tap interpolation across block boundaries. The stereo-linked gain ramps
over 256 frames toward a ceiling of 0.88 with a [two-speed release](#output-guard). Up to 544
frames are pending in this stage. The offline lab still uses one fixed
gain for the entire excerpt. Normal and unchanged timing bypass the guard.

### Checks and limits

- Compared raw streaming output with `aeb006c` on generated tones and
  hits at five rates from 8 to 192 kHz, including ±3, slow tempo and the
  combined octave and speed extremes. 23 of 25 renders matched exactly.
  At +12 and half speed the largest sample difference was 8.95 × 10⁻⁸
  or less. The [stream test](tests/voidengine-stream.cpp) checks changing
  block sizes, duration beyond 15 seconds, cancellation, bypass, polarity,
  final draining and loud peaks at block boundaries.
- Packaged V-Music at 75% speed and −3 produced 192,000 frames from
  144,000 and shifted 440 Hz to within 3 Hz of 370. Two local FLAC spot
  checks played at ±3 with formants. V-Media's pitched 24-bit preview
  matched its WAV export byte for byte. Both UI tests passed at 1× and 2×.
- In one blind comparison the tentative least favourite was the frozen
  control. The differences were hard to hear. Treat this as inconclusive.

Three seconds of synthetic stereo with formants and the output guard at
the desktop build settings gave the following single-run results. The
first output includes initialization. These CPU times exclude decoding,
audio hardware, scheduling delays and app effects.

| Rate | Shift | Source read to first output | CPU to first output | CPU seconds per second |
| --- | --- | --- | --- | --- |
| 44.1 kHz | +3 / −3 | 789 / 1022 ms | 66 / 59 ms | 0.17 / 0.14 |
| 48 kHz | +3 / −3 | 725 / 939 ms | 61 / 60 ms | 0.20 / 0.16 |
| 96 kHz | +3 / −3 | 725 / 928 ms | 86 / 65 ms | 0.35 / 0.26 |
| 192 kHz | +3 / −3 | 725 / 928 ms | 112 / 112 ms | 0.65 / 0.51 |

The installed m94 needs 0.52, 1.16 and 2.49 CPU seconds per second at 48, 96 and
192 kHz (+3) on the same machine, so 96 kHz songs could drop out.

The source look-ahead exceeds the original 250 ms goal and is 65 to 90 ms
longer than in m94. The wait to first sound is shorter. Check seeks, A–B loops, gain
pumping, high-rate playback and latency on hardware. Seek priming from
preceding samples remains open. Use Normal if playback cannot keep up.

## Less loss at attacks and joins

In kit m95 (2026-12-24), not listened to yet. The reference is
a plain resample, which keeps every waveform intact.

- **Low rate below the treble.** The rebuilt band ends near 1.2 kHz, so its
  spectral stage and thirteen projections now run at 11–22 kHz (`Rate`, linear
  phase, 100 dB). The result measures the same and costs a quarter.
- **Closing corrections.** Two projections follow the treble stage and correct what
  its joins leave. Their windows are 21 and 43 ms, or 85 and 43 ms when the sound is
  stretched by more than 15% (from +3). Their .3 bass nudge undoes the
  widening they cause.
- **Attacks.** `Onset` compares critical bands and also finds soft starts. Within
  20 ms of an attack, every band that rises keeps the phase of the source, below
  and above the crossover. A start from silence is left alone, because a reset
  there made crossing voices cancel later.
- **A voice stays one voice.** Joins are chosen by the rebuilt band as well. Between
  joins the treble slews by up to one cent toward the delay of the band below,
  and by up to seven when several harmonics agree. `gather` pulls low harmonics
  back toward one shared delay. Bands above the overlap drift back to the source
  phase by six cents at most.
- **Crossover** at 1.1 kHz instead of 1 kHz.

Errors against the resample, means over critical bands from 60 Hz to 16 kHz.
*Level* is the loudness of each band in 20 ms steps, *slow* and *fast* the ripple at
20–70 and 70–400 Hz. *Hits* is the waveform match of the strongest attacks (1 is
perfect). The parameters were tuned on first sections of eight songs. The material here,
their second sections, twelve MUSDB18 clips and their vocal stems, confirmed the choices
and settled a few. The last rows are 24 other clips, measured only after the code was
finished (except +2, see below).

| Material, shift | Level: Normal / m94 / now | Slow | Fast | Hits |
| --- | --- | --- | --- | --- |
| Songs −3 | 1.38 / 0.59 / **0.47** dB | 2.88 / 2.03 / **1.97** | 1.68 / 1.33 / **1.24** | .96 / .76 / .86 |
| Songs −1 | 1.42 / 0.38 / **0.26** dB | 2.41 / 1.31 / **1.29** | 1.46 / 1.07 / **0.91** | |
| Songs +3 | 1.53 / 0.64 / **0.55** dB | 2.94 / **1.94** / 2.03 | 1.71 / 1.51 / **1.34** | .96 / .74 / .86 |
| Songs −7 | 1.50 / 1.10 / **0.90** dB | 3.55 / **2.89** / 2.92 | 1.85 / 1.64 / **1.55** | |
| Songs +7 | 1.73 / 1.18 / **1.11** dB | 3.99 / 3.72 / **3.64** | **2.06** / 2.42 / 2.20 | |
| MUSDB18 −3 | 1.19 / 0.53 / **0.42** dB | 2.38 / 1.88 / **1.80** | 1.49 / 1.30 / **1.25** | .95 / .68 / .80 |
| MUSDB18 +3 | 1.23 / 0.57 / **0.50** dB | 2.54 / **1.81** / 1.93 | 1.52 / 1.41 / **1.32** | .94 / .71 / .84 |
| Vocals −3 | 1.18 / 0.50 / **0.42** dB | 2.53 / 1.87 / **1.80** | 1.50 / 1.28 / **1.15** | .95 / .82 / .93 |
| Vocals +3 | 1.57 / 0.59 / **0.52** dB | 2.83 / **1.77** / 1.87 | 2.03 / 1.50 / **1.32** | .89 / .80 / .90 |
| Fresh −4 | 1.10 / 0.60 / **0.48** dB | 2.48 / 2.05 / **2.01** | 1.52 / 1.35 / **1.31** | .95 / .73 / .84 |
| Fresh −2 | 1.13 / 0.43 / **0.31** dB | 2.24 / 1.56 / **1.48** | 1.45 / 1.16 / **1.12** | .97 / .72 / .86 |
| Fresh −1 | 1.14 / 0.36 / **0.23** dB | 2.09 / 1.21 / **1.15** | 1.40 / 0.98 / **0.91** | |
| Fresh +2 | 1.15 / 0.46 / **0.39** dB | 2.29 / **1.36** / 1.46 | 1.45 / 1.16 / **1.09** | .97 / .71 / .88 |
| Fresh +4 | 1.21 / 0.65 / **0.58** dB | 2.64 / **1.95** / 2.10 | 1.61 / 1.58 / **1.47** | .93 / .70 / .84 |

At +2 these clips showed 12% more slow ripple than m94 with the longer window, so it now
starts at +3. That row was measured again.

On synthetic voices with vibrato, the harmonics from 0.7 to 2.5 kHz stay within
0.08 rad at ±3 (m94 0.8–1.5). Buffers eight times larger and other block sizes
gave identical output in 170 settings at ten rates from 8 to 192 kHz.

**Changed gates.** Whether one crossing dips, or how clean one chord is, turned out
to depend on chance phases: m94 passed its 48 fixed crossings but failed 11 of
864 others. `quality` now judges populations. At most 3% of the crossings may dip by
more than 2.5 dB (now 4 of 432, m94 7 of 432), and eight chords may average 1.9%
stray energy (now 1.69%, m94 1.68%). The single old chord is worse at ±3, 2.5% against
1.6%, and is only printed. A single vowel may lose 15% to formant correction, which
happens at +1. The band "below the treble" ends at 600 Hz. `pulse` gained the voice check
across the crossover, which m94 fails.

Open points:

- No listening test yet.
- Slow ripple from +2 to +4 is 4–8% worse than in m94. At +7 Normal has less fast ripple.
- The rare crossing that still fails, in these tests always at −1, can cancel one voice for a moment.
- Hits still overshoot by 1.4–2.7 dB on average, which is what the guard turns down.

Rejected: a crossover of 700 Hz (less ripple at +3, 40% more stray energy in chords),
two treble stages, a reset of every bin at attacks, free slewing of the treble (bells
flutter by 4 dB) and full stereo phase memory at crossings.

## Treble from the source

First in m91. The owner listened to m90 and found it better than m89 but
still slightly airy beside Normal. The goal is a smooth, clear sound.

**Cause.** Rebuilding each partial keeps its pitch but loosens the fine texture
between partials. Connected notes were fixed in m90. Chords were not: a plain
sustained chord lost 6–9 dB of its envelope ripple above 2 kHz. Normal splices
the original waveform and keeps that texture.

**Change.** The `Treble` stage follows the thirteen projections and replaces
everything above 1 kHz with the source signal.

- **Untouched between joins.** The source plays at a constant delay and jumps
  to follow the output clock, within 5 ms at small shifts and up to 10 ms at
  large ones. A 21 ms window crossfades each jump.
- **Matching moments.** A correlation weighted evenly over thirds of an octave
  picks the target. An excellent match is taken early and a weaker one only as
  the drift grows.
- **Ringing tones.** A plain splice made bells dip by up to 25 dB. At each jump
  every critical band turns by one phase to continue what is playing. The turn
  fades out where a band holds several tones, because it would flatten them.
- **Attacks.** Each attack lands exactly on the output clock. Joins never replay
  a passed attack or reach into the next one.
- **Overlap.** From 0.9 to 1.1 kHz the source follows the phases of the band
  below. A slow gain restores the energy that still cancels.

Means over eight test songs at −3, 12 seconds each, relative to a plain
resample. The second section was not used for tuning.

| Measure | m90 | Now | m90, second section | Now, second section | Normal |
| --- | --- | --- | --- | --- | --- |
| Pulse at 2–5 kHz | −0.76 dB | +0.06 dB | −0.59 dB | +0.05 dB | 0.00 dB |
| Pulse at 5–10 kHz | −1.08 dB | +0.18 dB | −1.59 dB | +0.15 dB | +0.08 dB |
| Side to mid, 2–5 kHz | +0.06 dB | −0.18 dB | +0.01 dB | −0.08 dB | −0.15 dB |
| Short-window distance × 100 | 1.766 | 1.882 | 1.944 | 2.094 | 3.645 |
| Long-window distance × 100 | 1.146 | 1.326 | 1.033 | 1.243 | 2.783 |

Normal is the second section. Every song is within 0.3 dB at 2–5 kHz. The
distances rise because the treble may lead or lag by a few milliseconds.

| Synthetic check | m90 | Now |
| --- | --- | --- |
| Chord texture at −3, 2–5 / 5–9 kHz | −6.8 / −9.1 dB | −0.2 / −0.1 dB |
| 125 Hz voice with vibrato, harmonics apart | 0.85 rad | 0.03 rad |
| 250 Hz voice with vibrato, harmonics apart | 0.18 rad | 0.03 rad |
| Hits over a chord within 3 ms, −3 / +3 | 95.6 / 95.0% | 97.2 / 96.4% |
| CPU at 48 kHz, +3 with formants | 0.450 s/s | 0.473 s/s |

**Changed gates.** The treble no longer sits on an exact clock, so its vibrato
can lead or lag. Stray energy on the vibrato voice is now limited to 1.5%
overall (0.2 to 1.2% measured at ±3 and on average, Normal 1.9%). The old
limits still apply below the treble, where the mean is 0.07%. Chords may
average 1.5% instead of 1.2% (1.21% measured). The steady vowel may vary by
0.02 dB instead of 0.01. It measures 0.017, and over six voices the mean is
no higher than in m90. `pulse` gained chord, ringing tone and low voice checks.
m90 fails the first and the last.

Open points:

- No listening test of this version yet.
- A weak tone that fades beside a stronger one can still dip, by up to 6 dB on
  the bell test. Normal dips by up to 13 dB there.
- At +3 one song loses 2.2 dB of pulse at 1–2 kHz. The other seven lose
  0.3 dB on average.
- Peaks rise by another 0.1 to 0.2 dB. The guard still leaves loud songs about
  0.8 LU below Normal, which sounds thinner in a direct comparison.

Rejected: crossovers at 2 and 3 kHz (less gain at +3, a smeared 2–5 kHz band),
a splice in the time domain (bells), matching by envelopes alone (joins a few
samples off) and a fixed 10 ms reach (vibrato).

## Connected notes and stereo width

Local m90 includes these changes. The reported fault was an
artificial, airy sound beside Normal when pitching down. The reference is a
plain resample, which keeps every waveform intact.

- **Glides.** A moving peak is compared with its own previous bin, up to two
  bins away, from 400 Hz. Before, both frames were read at the new bin.
- **Connected notes.** Harmonics starting over an earlier note inherited
  unrelated phases, so the treble lost its pulse. `relock` detects a rise in
  spectral level from 300 Hz to 10 kHz and gives the changing regions one
  shared delay for up to 30 ms. It picks the delay within ±10 ms that best fits
  the phases already playing. Regions within 10% of their recent level keep
  their phase.
- **Width.** The thirteen projections correct the joint stereo level, which let
  mid and side drift toward equal energy. Above 850 Hz each stage now also
  corrects the mid and side balance. Below it, the last stage gains a
  directional nudge of .48.
- **Shared analysis.** Stages with the same window and source reuse one
  reference frame. The output does not change. The frames take about 6 MB at
  48 kHz.

Means over eight test songs at −3, 12 seconds each, relative to the resample.
The second section of each song was not used for tuning.

| Measure | m89 | Now | m89, second section | Now, second section |
| --- | --- | --- | --- | --- |
| Pulse at 2–5 kHz | −1.93 dB | −0.76 dB | −1.81 dB | −0.59 dB |
| Pulse at 5–10 kHz | −1.55 dB | −1.08 dB | −1.81 dB | −1.59 dB |
| Side to mid, 2–5 kHz | +0.89 dB | +0.06 dB | +0.55 dB | +0.01 dB |
| Side to mid, 50–150 Hz | +0.75 dB | +0.21 dB | +0.91 dB | +0.34 dB |
| Short-window distance × 100 | 1.710 | 1.766 | 1.844 | 1.944 |
| Long-window distance × 100 | 1.103 | 1.146 | 0.972 | 1.033 |

One song supplies most of the pulse gain in the second section. The other seven
moved from −1.0 to −0.7 dB on average. The spectral distances rose slightly.
They sum both channels and cannot see width.

[pulse.cpp](tools/voidix/voidengine/pulse.cpp) covers these cases with synthetic
sound. Connected notes lost 6.3–9.5 dB of pulse in m89 and lose 0.3–0.7 dB now.
Partly correlated noise was 1.4–2.1 dB too wide and is within 0.3 dB. A 250 Hz
voice with 60 cents of vibrato improved from 0.69 to 0.18 rad at −3. The other
lab gates still pass. CPU rose from 0.419 to 0.431 seconds per second at the
desktop build settings.

Open points:

- Low voices with vibrato lost their pulse above about 5 kHz. The
  [treble stage](#treble-from-the-source) fixes that. Below 1 kHz a 90 Hz voice
  is still affected from 300 Hz up.
- Below the treble, notes that change together share one delay.
- At +3 the bass is still 0.6 dB too wide. A final nudge of .64 halves that but
  lowers hit timing from 95.0% to 94.0%, against a gate of 93%.
- Peaks are still about 2.8 dB above Normal, so the guard leaves loud songs
  quieter. See [output guard](#output-guard). Match levels before comparing by
  ear.
- The owner found m90 better than m89 but still slightly airy beside Normal.

### Output guard

Now a peak recovers within 20 ms, but only up to a second level that falls in 200 ms
and recovers in 600 ms. Loudness stays the same and the gain moves less. Eight songs
at −3 through the shared bridge, both sections:

| Measure | 80 ms release | Two-speed release |
| --- | --- | --- |
| Mean level change | −0.85 / −0.78 dB | −0.84 / −0.77 dB |
| Spread of the gain | 0.60 / 0.48 dB | 0.50 / 0.40 dB |
| Highest protected peak | −1.11 dBTP | −1.11 dBTP |
| Harmonics on a steady loud 35 Hz tone (model) | 0.34% | 0.00% |

Raising the ceiling to −0.3 dB would return about another 0.3 dB. The target of
−1 dBTP is a design choice, so it stays until the owner decides.

m90 raised the ceiling from 0.86 to 0.88 and shortened the release from 150 to
80 ms. Normal still has no guard. Eight test songs at −3, 12 seconds each,
through the shared bridge:

| Measure | m89 setting | m90 setting |
| --- | --- | --- |
| Mean level change | −1.17 dB | −0.90 dB |
| Largest level change | −2.06 dB | −1.54 dB |
| Highest protected peak | −1.31 dBTP | −1.11 dBTP |
| Harmonics on a steady loud 35 Hz tone | 0.13% | 0.20% |

Steady tones at 50 and 80 Hz showed no measurable harmonics with either
setting. The remaining level difference comes from the raised peaks. Reducing
those would help more than a faster release.

Rejected: shorter windows, phase gradient integration, a more sensitive attack
detector and pulling every frame toward one delay. Each either failed a gate or
left connected notes smeared. The mid and side correction fails the crossing
tests if it reaches the bass.

| Decision | Reason |
| --- | --- |
| Develop the spectral path | The adaptive candidate improved mean chord and vibrato accuracy and tracked attacks more closely than the original spectral control. |
| Retain waveform as a research comparison | It beat the original spectral control on the held chord. The adaptive candidate now has lower chord and vibrato error. |
| Keep m88 High Quality as a baseline | Results depend on the excerpt. Compare both time scales and run blind listening checks. |
| Keep Normal available | Listening did not establish a consistent winner and high sample rates can exceed the playback budget. |

[Attacks and joins](#less-loss-at-attacks-and-joins) ·
[Treble](#treble-from-the-source) ·
[Connected notes](#connected-notes-and-stereo-width) ·
[Resume work](#resume-work) · [Build](#build-and-listen) ·
[Code map](#code-map) · [Measurements](#measurements) ·
[Next experiments](#next-experiments) · [Sources](#research-sources)

## Resume work

Read [AGENTS.md](AGENTS.md) and follow its startup steps. The [OS blueprint](BLUEPRINT.md)
tracks releases. This file carries the pitch research. Work from `main`.
Use the following prompt to resume in a fresh session.

> Read VoidEngine.md and the repository instructions. Reproduce the existing
> tests, then compare any changes against m94 (`5a53359`), m90 (`aa579b1`) and Normal. Check formant
> spillover on tests 25 and 40, weak correction on test 36, stacked voices,
> slow ripple at +3, fast ripple at +7 and crossings at −1.
> Retain the mixed-attack and crossing tests. Compare with the frozen
> baseline, report failures and make the engineering decision using measurements
> and blind checks. Keep the player choices Normal and VoidEngine. Use only
> test recordings. Keep V-Media compatible. Do not install a kit or reboot.

The listening goal is natural vocals when transposing a finished stereo song,
especially ±1 to ±4 semitones at 1×. The complaint was grain and harshness
on pitched vocals in High Quality. Listen for continuous slides, clear consonants,
a stable stereo image, and one attack per hit. A listener may hear a tie.
Keep the comparison blind and do not make that listener responsible for
choosing the algorithm.

- **History** — `40fc8fe` is the local m88 player baseline, `d5f50b3`
  records the plan and clipping tests, `f02ccb5` adds the offline lab,
  and `a81148e` records the selection. Use `git show f02ccb5:tools/voidix/voidengine/pitch.cpp`
  to inspect the exact control. Keep a separate build of it before tuning.
- **Delivery** — m95 has the engine described here. m91 to m94 have the one before. See the
  [OS blueprint](BLUEPRINT.md) for generation status. Further research
  carries no approval to install another kit, publish or reboot.
- **Scope** — preserve the saved quality flag and defaults. Keep formants
  remains a preference for independent pitch.
- **Privacy** — use synthetic signals and designated test recordings only.
  Keep music, stems, renders, private paths and raw logs out of Git.
  No microphone or USB capture. No background service or new timer.
- **Local test music** — on the Voidix development machine, the FLACs in
  Gallery’s `Temperary Music Files` folder are approved for VoidEngine tests.
  Read them in place. Decode short excerpts to a private temporary directory
  and use anonymous numbers for comparisons. Keep titles and tags private.

## Build and listen

Run from the repository root on a native Voidix development machine with
C++17, Python 3, FFmpeg development headers and libraries including
`libavfilter` and `libavutil`. Use the m88 [FFmpeg recipe](recipes/ffmpeg/info)
for the closest match. The offline lab needs Signalsmith Linear and Stretch.
The desktop also uses TagLib. If the two header packages are installed,
the short path is

```sh
lab=tools/voidix/voidengine
work=$(mktemp -d)
sh "$lab/build.sh" "$work/bin"
```

If the headers are missing, the following alternative stages exactly the
pinned headers in a fresh temporary directory and runs the same tests.
It leaves system packages alone. With staged FFmpeg libraries, see the
[native environment instructions](tools/voidix/README.md#v-music).

```sh
set -eu
lab=tools/voidix/voidengine
work=$(mktemp -d)
export AUDIO_DEPS="$work/deps/usr"
for name in signalsmith-linear signalsmith-stretch; do
    recipe="$PWD/recipes/$name"
    archive="$work/$name.tar.gz"
    curl -fsSL "$(awk '$1=="source" {print $3}' "$recipe/info")" -o "$archive"
    printf '%s  %s\n' "$(awk '$1=="sha256" {print $3}' "$recipe/info")" "$archive" | sha256sum -c -
    mkdir "$work/$name"
    tar -xzf "$archive" -C "$work/$name" --strip-components=1
    (cd "$work/$name" && DEST="$work/deps" sh "$recipe/build")
done
sh "$lab/build.sh" "$work/bin"
```

The build runs [test.cpp](tools/voidix/voidengine/test.cpp),
[quality.cpp](tools/voidix/voidengine/quality.cpp),
[pulse.cpp](tools/voidix/voidengine/pulse.cpp) and a subset of
[vowels.cpp](tools/voidix/voidengine/vowels.cpp). It also creates
`$work/bin/compare` and `$work/bin/score`. The original steady-tone maximum
errors were 0.8536 cents for waveform and 0.0013 for spectral. The tests also
cover exact neutral output, frame counts, finite values, equal, inverted and
one-sided stereo, short silence, isolated attacks, rejection of a 15 kHz
tone in a linked octave-up shift and meter sanity. Tested rates include
8, 44.1, 48, 96 and 192 kHz. Passing these tests alone does not establish
real-time safety or perceptual superiority.

For the command-line comparator, `phase` renders protected spectral audio.
Use `phase-raw` before headroom or `protect` after further offline processing.
The waveform control is `wave`.
`normal`, `hq` and `formants` mean the existing FFmpeg path and m88 High
Quality with compensation off and on respectively. `meter` returns integrated
loudness in LUFS and estimated peak in dBTP for stereo 48 kHz. Inputs are
headerless interleaved native float32 PCM, up to 15 seconds. On Voidix use
little-endian. Keep floating-point renders away from direct playback until
gain is checked. For example, with suitable local test files, run

```sh
"$work/bin/compare" phase 2 48000 3 1 < voice.raw > "$work/up.raw"
"$work/bin/compare" meter 2 48000 0 1 < "$work/up.raw"
python3 "$lab/listen.py" "$work/sets" --build "$work/bin/compare" --sources voice.raw mix.raw
python3 "$lab/listen.py" "$work/sets"
```

The listening tool accepts 1–15 seconds of stereo 48 kHz per source.
It corrects one overall offset for Normal, trims and fades the common
interval, attenuates to at most −18 LUFS, then checks the actual 32-bit
outputs for ≤0.2 LU spread and ≤−1 dBTP using a 4× peak estimate.
Each round shuffles four methods and one hidden duplicate. Use A–E to
switch at the same playback position, Space to pause, 0 to restart, R to
reveal, N for the next round and Q to quit. Playback uses `aplay`.
For a direct comparison, add `--named` at playback. This labels the four
methods and fixes their order. With a `--formants` set, A/B compares
VoidEngine off/on and C/D compares m88 High Quality off/on.

On the original machine, `~/vwork/voidengine-preview` starts eight private
6.60-second rounds at ±3. The clips were made from the MUSDB18 sample
archive's training split, in archive order with zero-based indices. They
use voice and mix from 9, mix from 5 and voice from 4. The launcher plays
already rendered files. Rebuild a **new** set after any DSP change.
The launcher, the private `~/vwork/voidengine-lab` folder and staged libraries
do not travel with Git. The [lab instructions](tools/voidix/voidengine/README.md)
cover recreating the test. Keyboard controls and 4,096 stereo frames were
checked through isolated ALSA sinks. Hardware listening remains open.

## Code map

| Location | Responsibility |
| --- | --- |
| [voidengine.h](desktop/vapps/voidengine.h) | Shared spectral stream, attack separation, phase propagation, refinement, envelope correction and resampling. |
| [pitch.h](tools/voidix/voidengine/pitch.h) and [pitch.cpp](tools/voidix/voidengine/pitch.cpp) | Offline collection, waveform control and fixed attenuation. |
| [void_formants.h](desktop/vapps/void_formants.h) and [score.cpp](tools/voidix/voidengine/score.cpp) | Voicing confidence and envelope gain for the spectral renderer, plus a separate measurement of broad spectral shape. |
| [compare.cpp](tools/voidix/voidengine/compare.cpp) | Calls the lab renderers and [m88 control](tools/voidix/voidengine/m88.cpp). Provides a raw tap and offline peak protection. |
| [pulse.cpp](tools/voidix/voidengine/pulse.cpp) | Connected notes, held notes, vibrato and stereo width against a plain resample. |
| [meter.h](tools/voidix/voidengine/meter.h) and [listen.py](tools/voidix/voidengine/listen.py) | Gated K-weighted loudness, estimated peaks, level matching and randomized playback. |
| [music.c](desktop/vapps/music.c) and [music_tools.h](desktop/vapps/music_tools.h) | `launch` translates UI values into worker settings. `speed_page` and `own_settings` control UI and saved `.speed` data. |
| [music_audio.c](desktop/vapps/music_audio.c) | Private local decode, seek, sample conversion and calls to the output callback. |
| [music_engine.h](desktop/vapps/music_engine.h) | `audio_output` routes blocks. `rendered` and `output_block` feed gain, EQ, effects and overlap. `write_pcm` converts to signed 32-bit PCM. `run_player` drains and closes. |
| [music_timing.h](desktop/vapps/music_timing.h) | Normal uses `asetrate`, 128-tap Kaiser `aresample` and staged `atempo` to restore timing. Shared with V-Media. |
| [stretch.cpp](desktop/vapps/stretch.cpp) and [stretch.h](desktop/vapps/stretch.h) | Shared C bridge for V-Music and [V-Media](desktop/vapps/mediafx.c). Open, play, finish, protect output and close. |
| [desktop/Makefile](desktop/Makefile) | Both apps link the same C++ object. The lab builds separately. |

### How the original prototypes work

Let `p = 2^(semitones/12)` and `s = speed percent / 100`. The player range
is ±12 semitones and 0.5–2× speed. Stretch the input duration by `p/s`,
then read at `p` times the original rate. The final length is
`round(input frames / s)`. At +3 and 1×, 10 seconds becomes 11.892 seconds
internally and returns to 10 seconds. At `p = s` skip stretching, at `p = 1`
skip pitch resampling, and at unity bypass both. Arbitrary independent
pitch change cannot be lossless. Remove energy above output bandwidth
before it aliases. Avoid inventing treble after downward shifts.

- **Common resampling.** A Blackman–Harris windowed sinc uses 1,024
  fractional phases plus an endpoint and linear interpolation between
  adjacent phases. Radius is `ceil(96 × max(1,p))` and cutoff is
  `0.96 / max(1,p)` relative to Nyquist. Both channels use the same
  fractional position. Timing and sums use double precision.
- **Attacks.** Measure first-difference energy across channels in 2 ms
  blocks. Compare against a running mean with a floor. Keep the location
  of the largest change in a qualifying block and separate markers by
  about 33 ms. Very rapid repeats and attacks over sustained instruments
  deserve special attention.
- **Waveform.** Stereo waveform-similarity overlap-add uses a 12.5 ms
  hop and a ±10 ms search near each absolute time target. A coarse search
  and sample refinement maximize joint normalized correlation with a
  distance penalty. A raised cosine blends overlaps. Place a shared attack
  once and constrain neighbouring grains during expansion.
- **Spectral.** Choose the next power of two at least 40 ms long, 2,048
  samples at 48 kHz. The synthesis hop is `floor(N/8 × min(1,p/s))`.
  Analyse a Hann window around the mapped centre. Find peaks using both
  channels' energy. Estimate instantaneous frequency from the inter-frame
  complex phase change after removing expected bin rotation. Advance a
  common phase correction for all bins around a peak on both channels.
  Detected attacks receive a phase slope for the desired displacement
  where neighbouring bins share the attack's group delay. Suppress
  coherent hits outside the synthesis window to avoid circular wrap.
  Inverse transform and normalize overlap by the sum of squared windows.
- **Frozen control limits.** The original spectral method uses one window size per rate.
  It has no persistent partial assignment across crossing peaks, adaptive
  formant control, automatic peak protection or bounded streaming interface.
  The 15-second cap belongs to this experiment. Removing the cap without
  redesigning memory use would load whole songs.

## Recombining attacks and sustained notes

Control `9427bc3` refined only the sustain. Adding the hits at the end
could reinforce or cancel energy in the same frequency band. Now add
them once before the last short projection. Both that projection and
the final long projection then compare the sum with the original input.
This uses the same number of transforms. A trial that weakened the stereo
correction when directions disagreed failed a crossing check.

The new [mixed-hit check](tools/voidix/voidengine/quality.cpp) places
seven decaying noise and pitched drum hits over a continuous chord.
The sounds overlap in both stereo channels. Compare seven 4,096-frame
windows per hit at 10 ms intervals using the [song metric](#stereo-song-comparison)
without fitting a delay. Mean distance ×100 at −3, −1, +1 and +3 fell
from 5.63, 4.72, 5.88 and 5.62 to 4.64, 3.18, 4.14 and 4.66.
The 48 crossing and 54 vowel cases passed. The earlier click train still
landed within one frame. Early burst energy at −3 rose from 0.18% to
0.33% and at +3 from 1.05% to 1.11%.

Use 326,566 frames of each designated stereo FLAC decoded at 48 kHz,
1×, Keep formants off. The 60-second excerpts were used for development.
The 24-second excerpts were held out until the algorithm was fixed. Each row combines
both shift directions across eight recordings. Values are mean spectral
distance ×100 before and after the change.

| Start | Shift | 1,024 frames | 4,096 frames |
| --- | --- | --- | --- |
| 60 s | ±1 | 0.885 → 0.856 | 0.635 → 0.545 |
| 60 s | ±3 | 1.307 → 1.276 | 1.346 → 1.276 |
| 24 s | ±1 | 0.988 → 0.957 | 0.791 → 0.649 |
| 24 s | ±3 | 1.445 → 1.404 | 1.461 → 1.360 |

All 64 long-window comparisons improved. The short window improved
on 31/32 development shifts and 29/32 fresh shifts. Across those and
64 MUSDB18 shifts (test 16, 20, 44–49, mixes and vocals), 109/128
improved in the long window and 96/128 in the short window. On test 16
vocals at −3 the long-window 95th percentile stayed at 5.388.
On test 44–49 vocals at ±3 Keep formants reduced mean envelope error
from 6.244 to 5.666 dB and helped all 12 cases.

Raw peaks rose from +5.37 to +6.38 dBTP. All 128 protected outputs
measured at most −1.05 dBTP. Investigate the gain needed on loud mixes
and listen for early percussion, stereo changes and vocal roughness
in both apps. Keep new listening material separate
from both measured intervals. Eight blind rounds passed level and peak
checks. Blind and named controls passed with an isolated audio sink.
Hardware listening remains open.

## Multi-resolution refinement

The control for this pass is `2adbc95`. Use the [lab instructions](tools/voidix/voidengine/README.md)
to build both versions. At 48 kHz, start with two pairs of 2,048 and
1,024 sample projections for moving harmonics. Follow with four pairs
of 4,096 and 1,024 for sustained notes and short detail. Extrapolate
75% of the last change between pairs. The stereo projection below
670 Hz starts at 32% and falls to 16%. Blend to a fixed 16% by 850 Hz.
Reducing the upper-band correction too far spread the noise bursts.

Finish with one long magnitude correction, leaving stereo direction
alone. Use the full correction near unity stretch and taper linearly in
log stretch to half by ±3 semitones. A full step at ±3 increased
short-window error. A fixed half step at ±1 raised the mean long-window
mix error on test 44–49 from 0.584 to 0.599. The taper brought it to
0.573. These sets informed the choice. Reserve new excerpts for listening.

### Stereo and pitch checks

Across the original 12 crossings the worst absolute level error fell
from 4.238 to 1.449 dB. The 330 Hz +1 case fell to 1.165 dB. The
185 Hz −1 case rose from 0.280 to 1.449 dB. The extended suite adds
one-second crossings at 215, 290 and 380 Hz with three relative phases.
Across those 36 cases the worst fell from 2.245 to 2.097 dB. Mean
vibrato stray energy fell from 0.1764% to 0.1697%, with small increases
at ±1. Chord stray energy stayed near 0.879%. Clicks landed within one
frame. Early burst energy at +3 rose from 0.863% to 1.050%.
All 54 synthetic vowel shifts improved with Keep formants enabled.
The weak effect on test 36 and spillover on 25 and 40 remain.

### Song checks

Mean [local spectral distance ×100](#stereo-song-comparison) for raw
renders with Keep formants off at 1×. Each row combines both signs.
The private set uses 326,566 stereo frames from 60 seconds into each
of eight designated FLACs decoded at 48 kHz. Lower is closer to the
linked reference at that window length.

| Source | Shift | 1,024 frames | 4,096 frames |
| --- | --- | --- | --- |
| Test 44–49 mixes | ±1 | 0.906 → 0.794 | 0.584 → 0.573 |
| Test 44–49 vocals | ±1 | 0.466 → 0.416 | 0.417 → 0.366 |
| Test 44–49 mixes | ±3 | 1.342 → 1.298 | 1.478 → 1.454 |
| Test 44–49 vocals | ±3 | 0.643 → 0.616 | 0.872 → 0.824 |
| Private mixes | ±1 | 1.037 → 0.885 | 0.631 → 0.635 |
| Private mixes | ±3 | 1.365 → 1.307 | 1.328 → 1.346 |

On the private mixes, 29 of 32 shifts improved in the short window
and 14 improved in the long window. The worst long-window mean rose
from 1.988 to 2.032. On test 16 vocals at −3 the long-window 95th
percentile rose from 5.221 to 5.388. Inspect sustained notes in those
excerpts. A smaller spectral distance does not establish transparency.

The 32 private shifts and 64 test shifts (16, 20 and 44–49, mix and
vocals at ±1 and ±3) all measured at most −1.05 dBTP after protection.
Raw private peaks reached +4.631 dBTP. Keep the guard. Eight blind
rounds from two local mixes passed level and peak checks. Named and
blind controls passed on an isolated sink. Listening remains open.

Median wall time for three one-second +3 stereo renders using the test
11 mix prefix at each nominal rate, including process startup, I/O and
protection, rose from 0.162 to 0.174 seconds at 44.1 kHz, 0.181 to
0.191 at 48 kHz, 0.338 to 0.401 at 96 kHz and 0.743 to 0.898 at
192 kHz on this build host. Measure streaming latency and throughput
on target hardware separately.

## Vocal formant preservation

Keep formants is off by default in the offline lab. With the option on,
the renderer subtracts the separated hits from the refined mix to
estimate the sustain. It adds only the envelope correction to the mix.
It skips correction at unity pitch and when pitch follows speed. The [lab instructions](tools/voidix/voidengine/README.md#keep-formants)
cover the on/off comparison, frozen control and blind listening sets.

The detector looks for a stable harmonic series across both channels.
Periodicity alone also selected a plucked string. The detector now requires
a broad resonance above both neighbouring bands after removing the 1/f
tilt. It compares the smoothed log envelope at each harmonic with its
destination, limits the correction to about ±6 dB and smooths the shared
stereo gain over time. This can affect instruments that meet both tests.

### Initial detector at `39c3c6c`

All 54 synthetic cases reduced RMS harmonic amplitude error against a
target with fixed resonances and a shifted fundamental. The sweep used
three vowels, fundamentals of 124, 188 and 272 Hz and shifts of ±1, ±3
and ±7. At ±3 the relative RMS change on hiss and the decaying plucked
string rounded to zero at six decimal places. It stayed below 0.04% on
three panned vowels together. The detector largely leaves that stack alone.

For songs, use the [same archive and decoding](#stereo-song-comparison),
including drums (stream 1) and other accompaniment (3). Compare raw
renders at 1× and ±3 against the **unshifted** recording. In 4,096-frame
Hann windows with half overlap, sum joint stereo power in 35 triangular
bands centred at 300–3,700 Hz with 300 Hz half-width. Remove the mean
level in dB per window and weight squared differences by the square root
of input band power. Lower RMS error means a closer broad envelope.

| Test indices | Vocal error off → on | Vocal shifts improved | Mix error off → on |
| --- | ---: | ---: | ---: |
| 24–31 | 6.038 → 5.344 dB | 16/16 | 3.636 → 3.530 dB |
| 32–35 | 5.811 → 5.057 dB | 8/8 | 3.215 → 3.189 dB |
| 36–39 | 5.681 → 5.091 dB | 8/8 | 3.203 → 3.173 dB |

Test 36 vocals improved by just 0.008 dB in each direction. On test 38
at +3 the other accompaniment changed by 14.12% relative RMS, while the
full mix changed by 0.78%. Listen for unintended changes there. Drum
changes stayed below 0.06% across all three groups. Eight blind training
rounds passed level and peak checks. Listening preference remains open.

For indices 32–39, four streams and two shifts gave 64 cases. With Keep
formants off, both raw and protected float PCM matched `6e2a64c` byte for
byte. Raw peaks reached +1.447 dBTP on test 35 at +3. All 128 protected
renders across both settings measured at most −1.05 dBTP.

Another 120 off comparisons matched the control. Use the first 0.2 s
worth of frames from test 37 vocals at each nominal rate, interpreting
the PCM directly. Take the left channel for mono. Test mono at 8 and
48 kHz and stereo at 44.1, 48, 96 and 192 kHz. Compare both taps at
unity, tempo only (0.75×), linked ±3, −12 at 2×, +12 at 0.5×, ±1 at
1×, −7 at 1.1× and +7 at 0.9×.

### Distinguishing sustained chords from vowels

On test 38, strong partials near 522, 785 and 1,048 Hz remained almost
fixed. The detector could fit them to a single voice. It now measures
small pitch movements over 25 ms of source time. For steady notes it
requires a close harmonic fit and checks for energy on adjacent harmonics
after tilt removal. Bass-heavy sounds need stronger harmonic agreement.
The search rechecks the fitted frequency after the 2 Hz grid sweep so a
held vowel between grid points retains its upper harmonics. Confidence
and log gain use 15 and 12 ms smoothing respectively.

The [chord regression](tools/voidix/voidengine/vowels.cpp) combines a
215 Hz note, its perfect fifth and a note two octaves above the root.
At −3 and +3 the relative RMS change fell from 15.91% and 21.60% to
0.025% and 0.015%. A separate sweep varied the root (155, 215, 265 Hz),
fifth amplitude (0.15, 0.35, 0.55) and upper note amplitude (0.4, 0.8).
All 36 shift cases changed less. The worst fell from 46.07% to 0.36%.
With Keep formants on, mean energy outside the expected bands on the
[moving vowel](#harmonics-chords-and-vibrato) fell from 0.170% to 0.165%.

On test 38 the other accompaniment changed by 1.83% at −3 and 2.53%
at +3, down from 12.54% and 14.12%. Test 36 vocals had little support
for a single harmonic series. The error reduction versus off rose from
0.008 dB to only 0.020 and 0.022 dB. Test 25 at −3 still changed the
accompaniment by 11.72%.

At ±3, each cell below shows the mean across both pitch directions.
Vocal and mix columns give envelope error in dB with correction off,
then on at `39c3c6c`, then on with the revised detector. The last column
compares the two detectors' relative RMS changes on the other stem.

| Test indices | Vocal error | Mix error | Other accompaniment |
| --- | ---: | ---: | ---: |
| 24–39 | 5.892 → 5.209 → 5.111 | 3.422 → 3.355 → 3.336 | 3.55% → 3.14% |
| 40–43, fresh | 5.596 → 5.004 → 4.908 | 3.452 → 3.411 → 3.395 | 4.75% → 4.07% |

All 40 vocal shifts beat off and 35 beat the first detector. The five
regressions were tests 27 and 43 in both directions and 31 at −3.
The largest was 0.046 dB on test 43 at −3. The accompaniment on test
40 at +3 changed by 7.57%, up from 6.04%. Drum changes stayed below
0.10%. Listen to those cases with the revised detector in both apps.

All 54 synthetic vowel cases beat off. The 160 corrected renders across
four streams measured at most −1.05 dBTP after protection. Raw and
protected off outputs on 40–43 and all 120 routing comparisons matched
`6e2a64c` byte for byte. Eight training rounds passed level and peak
checks. Stereo listening remains open.

## Stereo crossings and small pitch shifts

The control for this pass is the adaptive version at `f0f2132`. Rebuild it
alongside the current lab with the [comparison instructions](tools/voidix/voidengine/README.md).
Normal and VoidEngine remain the only independent timing choices.

### Changes

Two nearby notes can briefly share a peak. In the bass range below 850 Hz,
compare the complex left/right vector of each bin with that of its peak.
The squared magnitude of their normalized determinant measures how far the
directions differ. For matching directions retain full phase locking.
For differing directions retain up to 75% of the bin's own previous
rotation relative to that peak. Apply the same rotation to both channels.
Applying that relaxation across the whole bass band hurt short-window
accuracy on mixes.

The sustain now receives four pairs of long and short magnitude corrections.
Each pair after the first starts by extrapolating 65% of the previous
change. The per-pass gain range narrows to 0.6–1.5. In each stereo bin,
reduce the component orthogonal to the source direction by up to 15%,
then restore the joint power. This keeps both channels on the same gain
while reducing changes in stereo position. The correction fades with
bass stability. Attack extraction and final peak protection are unchanged.

### Crossings and regressions

The [new test](tools/voidix/voidengine/quality.cpp) mixes two eight-harmonic
glides with opposite slopes. Their fundamentals meet at 185, 240 or
330 Hz after one second. Each voice also feeds the opposite channel at
0.10, 0.25 or 0.35 of its level respectively. Invert the known pan matrix
on output, project each recovered fundamental onto the shifted trajectory
in 50 ms Hann windows every 10 ms and compare amplitude with 0.18.
This tests the individual voices even when their combined level appears
stable. It does not measure perceived localization.

| Worst absolute level error at ±1 and ±3 | Adaptive | Current |
| --- | ---: | ---: |
| 185 Hz crossing | 6.702 dB | 0.659 dB |
| 240 Hz crossing | 12.348 dB | 2.933 dB |
| 330 Hz crossing | 6.766 dB | 4.238 dB |

The worst remaining dip is at 330 Hz and +1. Several smaller errors
increased. Worst repeated-click displacement remained one frame. Mean
chord stray energy was 0.879% in both versions. Mean vibrato stray energy
rose from 0.169% to 0.176%. The +3 hot vowel rose from 8 to 12 over-range
samples before protection and required 1.340 dB attenuation. Native tests
passed including the 12 crossings, noise bursts, pitch, stereo, duration,
neutral bypass and intersample peaks.

### Song results

Use the [same scoring protocol](#stereo-song-comparison) with raw
outputs on both sides. Test 0–13 is the original set. Indices 14–17 were
revisited during development. Reserve indices 18–23 for validation of
this pass. Each cell below shows previous → current mean distance ×100.
Lower is closer to the local reference spectrum.

| Test indices | Shift | Mix 1024 | Mix 4096 | Voice 1024 | Voice 4096 |
| --- | --- | ---: | ---: | ---: | ---: |
| 0–13 | ±1 | 1.266 → 1.039 | 0.641 → 0.609 | 0.769 → 0.597 | 0.412 → 0.361 |
| 0–13 | ±3 | 1.608 → 1.473 | 1.460 → 1.387 | 0.945 → 0.845 | 0.895 → 0.854 |
| 0–13 | ±7 | 2.401 → 2.361 | 3.192 → 2.930 | 1.489 → 1.492 | 2.316 → 2.227 |
| 14–17 | ±1 | 1.055 → 0.899 | 0.876 → 0.812 | 0.925 → 0.889 | 0.710 → 0.661 |
| 14–17 | ±3 | 1.392 → 1.417 | 1.688 → 1.636 | 1.279 → 1.318 | 1.612 → 1.579 |
| 18–23 | ±1 | 1.391 → 1.157 | 0.818 → 0.774 | 0.833 → 0.751 | 0.458 → 0.433 |
| 18–23 | ±3 | 1.639 → 1.567 | 1.587 → 1.535 | 1.001 → 0.998 | 0.974 → 0.963 |

All 12 fresh ±1 mixes improved at 1024 and 11 improved at 4096. m88 HQ
still led the fresh ±1 short window (0.909 for mixes, 0.680 for voices).
On 14–17 the mean ±3 long-window 95th percentile changed from 4.381 to
4.375 on mixes and 4.456 to 4.537 on vocals. Inspect index 16 at −3.
The worst fresh ±3 mix was index 20 at −3 for the short window (3.155)
and +3 for the long window (2.829). These are spectral comparisons only.
Short blind mono checks of a voice and mix at ±1 gave no clear preference.
Twelve private rounds at ±1 and ±3 passed level and peak checks. Switching,
reveal and quit passed through an isolated sink.

Across the 248 raw renders per version, eight previous renders had
29 over-range samples and nine current renders had 26. The maximum
estimated peak fell from +1.018 to +0.620 dBTP. The linked guard
attenuated 31 current renders by up to 1.670 dB. All 248 protected
outputs measured at most −1.05 dBTP.

Median wall time of three one-second stereo +3 renders per rate, including
process startup, I/O and protection, in seconds. The workload uses the same
PCM prefix interpreted at each rate. This does not measure streaming latency.

| Rate | Adaptive | Current |
| --- | ---: | ---: |
| 44.1 kHz | 0.292 | 0.378 |
| 48 kHz | 0.314 | 0.398 |
| 96 kHz | 0.599 | 0.782 |
| 192 kHz | 1.352 | 1.776 |

This earlier offline candidate ran slower than real time at 192 kHz
and stored an additional full stretched buffer for extrapolation. Listen
on stereo hardware before deciding whether the improvement is audible.

## Adaptive spectral experiment

The original spectral control is reproducible at `f02ccb5`. The first
adaptive version at `f0f2132` keeps its stereo peak rotations, group-delay correction and sinc
resampler. The [lab instructions](tools/voidix/voidengine/README.md)
cover building both versions together, scoring and blind comparison.
The initial experiment ran in the offline lab.

- **Attacks.** Compare first differences in 2 ms blocks with eight times
  the moving mean and keep markers at least about 11 ms apart. Use a
  short Hann transform (512 samples at 48 kHz). Estimate the background
  from four preceding windows. Extract only excess energy with a shared
  stereo mask, subtract it from the sustain and place it once on the
  absolute output clock. Fade near neighbouring attacks and add the hits
  back after processing the sustain, before pitch resampling.
- **Chords.** Doubling the entire analysis window cut +3 chord error to
  0.31% but increased mean vibrato error to 1.11% and hurt attacks.
  Instead use two centred windows on the same FFT grid (4,096 samples
  at 48 kHz). The shorter Hann spans 46% of that grid. Compare low-band
  magnitudes against a 40 ms average and smooth the blend over 20 ms.
  Stable notes below 670 Hz use the longer window, tapering to the
  shorter window by 850 Hz. Both windows share a phase history. The
  synthesis hop is floor(N/32 × min(1,p/s)).
- **Texture.** Twice alternate long and quarter-length magnitude
  corrections on the stretched sustain. Compare each frame with the
  corresponding input frame. Keep phase and stereo balance, bound each
  gain to 0.5–2 and fade the correction out as the bass stabilizes.
  Forcing the original interference pattern back onto stationary notes
  increased chord error in development.
- **Peaks.** Measure after resampling. One fixed attenuation per excerpt
  keeps the estimated 4× peak at or below −1.05 dBTP, with no gain
  modulation. The raw diagnostic tap still exposes overshoots. The
  neutral path remains bit-exact. The standalone guard can also measure
  a completed offline mix. The m89 streaming output uses the separate
  guard described above.

### Results against the frozen control

The [quality checks](tools/voidix/voidengine/quality.cpp) use the harmonic
fixtures below and check that all six fundamentals survive. The new
percussion fixtures isolate the side signal over a sustained mid signal.
The click train has 18 hits, some less than 17 ms apart. For 32 short
noise bursts over a moving vowel, measure the strongest 1 ms interval and
the energy arriving 10 to 1 ms before each hit. All times use 48 kHz.

| Measure | Frozen | Adaptive |
| --- | ---: | ---: |
| Worst click displacement at −3 / +3, frames | 154 / 129 | 1 / 1 |
| Click energy within 3 ms at −3 / +3 | 71.73 / 93.55% | 96.37 / 94.72% |
| Early burst energy at −3 / +3 | 3.52 / 3.37% | 0.16 / 0.78% |
| Worst burst displacement at −3 / +3, frames | 46 / 38 | 15 / 6 |
| Chord stray energy at −3 / +3 | 11.775 / 14.558% | 1.036 / 1.291% |
| Mean chord stray energy across six shifts | 8.268% | 0.879% |
| Mean moving-vowel stray energy | 0.240% | 0.169% |
| Loud +3 vowel samples above full scale before protection | 284 | 8 |
| Loud +3 vowel level variation | 0.0046 dB | 0.0068 dB |

The +1 vibrato result slipped from 0.0159% to 0.0165%. The loud vowel
needed 1.167 dB attenuation. Stereo intersample peaks, simulated gain and
overlap, linked pitch and neutral bypass passed. Worst steady-tone error
was 0.0002 cents.

Rebuilt the 672 original comparisons with the pinned archive. The
[new scorer](tools/voidix/voidengine/score.cpp) uses integer milliseconds
and the nearest reference envelope sample at t/p. It reproduced the four
raw peak failures. The frozen short-window mix mean was 2.207 here and
2.175 in the historical run. Use the same scorer on both sides. Each
row shows the mean cosine distance ×100 at ±3 and the number of paired
improvements over the frozen control.

| Material | Window | Frozen | m88 HQ | Adaptive | Improved |
| --- | ---: | ---: | ---: | ---: | ---: |
| Test 0–13 mix | 1024 | 2.207 | 1.777 | 1.608 | 27/28 |
| Test 0–13 mix | 4096 | 1.815 | 2.635 | 1.460 | 27/28 |
| Test 0–13 voice | 1024 | 1.234 | 1.009 | 0.945 | 26/28 |
| Test 0–13 voice | 4096 | 1.104 | 1.429 | 0.895 | 25/28 |
| Held-out 14–17 mix | 1024 | 1.970 | 1.772 | 1.392 | 8/8 |
| Held-out 14–17 mix | 4096 | 1.813 | 2.231 | 1.688 | 4/8 |
| Held-out 14–17 voice | 1024 | 1.640 | 1.475 | 1.279 | 7/8 |
| Held-out 14–17 voice | 4096 | 1.791 | 1.831 | 1.612 | 6/8 |

The worst original ±3 short-window mix was index 11 at −3 (4.372 to
2.836). On held-out mixes the average long-window 95th percentile rose
from 3.649 to 4.381. Revisit index 17 at +3. At ±1 m88 HQ still had lower
mean short-window error on both voices and mixes. Short blind mono spot
checks gave no consistent preference. Eight new training rounds passed
the loudness and peak checks. Stereo listening on hardware remains open.

Of 84 original mixes, six adaptive renders had 27 over-range samples
before protection, up from four renders and 15 samples. Worst estimated
peak was +1.018 dBTP (index 3 at −7). The guard attenuated 25 of the 184
renders including isolated voices and held-out material. All protected
outputs measured ≤−1.05 dBTP with zero over-range samples. The 4× meter
is an estimate. Do not apply whole-excerpt attenuation independently to
decoder blocks.

One process per one-second stereo buffer at +3 took 0.303, 0.324,
0.647 and 1.318 seconds at 44.1, 48, 96 and 192 kHz respectively, including
startup, I/O and protection. The frozen executable took 0.088, 0.091,
0.178 and 0.335 seconds. These single wall-time samples used the same
PCM prefix interpreted at each rate for workload testing. The 192 kHz
run fell behind real time. See the separate m89 streaming measurements above.

## Measurements

### Why High Quality can sound worse

The m88 window sweep used a synthetic vowel with varying pitch. It tested
64, 80, 90, 100 and 120 ms windows and 8, 12, 16 and 20 ms hops.
Projecting 50 ms sections onto the expected harmonic trajectories across
±3 and ±7 gave the best aggregate scores at 80/16 ms without formant
compensation (0.9808) and 90/20 ms with it (0.9647). The experiment
motivated the shorter m88 windows. It could not detect every artifact.

| Original harmonic projection score | −7 | −3 | +3 | +7 |
| --- | ---: | ---: | ---: | ---: |
| Normal | 0.9777 | 0.9810 | 0.9422 | 0.7298 |
| m88 High Quality | 0.9833 | 0.9920 | 0.9864 | 0.9615 |
| m88 with Keep formants | 0.9413 | 0.9830 | 0.9835 | 0.9691 |

Higher was better in this specific projection. It did not measure clipping
or preference. At neutral speed and pitch the tested baseline outputs were
identical. With a three-second, 48 kHz mono file at 0.75×, m88 High Quality
delivered the expected 192,000 frames and Normal delivered 191,345.
Keep duration and perceived roughness as separate tests.

In m88, `music_timing.h` resamples then adjusts tempo for Normal.
`stretch.cpp` maps spectral peaks with Signalsmith Stretch in High Quality.
The latter uses 80 ms windows and a 16 ms hop for pitch changes, or 90 and
20 ms with formant compensation. Both paths feed the same gain, EQ, room,
stereo and output code. `music_engine.h` clamps to signed 32-bit PCM in
`write_audio`. A lower average level can still hide new peaks above full scale.

Local m88 baseline through `audio_output` and an ALSA file sink, at unity
speed and volume, flat EQ, ReplayGain and effects off. Counts below are
samples at either PCM limit in the middle 2.5 seconds of a loud synthetic
vowel. The unshifted peak was 0.888 of full scale.

| Pitch in semitones | Normal | High Quality | High Quality with Keep formants |
| ---: | ---: | ---: | ---: |
| −7 | 0 | 0 | 222 |
| −3 | 0 | 169 | 2 |
| +3 | 0 | 402 | 0 |
| +7 | 0 | 68 | 0 |

At −6 dB preamp all twelve runs had zero samples at either limit. At +3,
the standard deviation of short-term levels was still 0.010 dB in Normal,
0.065 dB in High Quality and 0.145 dB with Keep formants. These differences
are measurable. Their audibility and the cause of grain on songs remain open.
The formant option changes both the window and the compensation in m88.
Vary those independently in the comparison.

To reproduce, send three seconds of 48 kHz mono in 480-frame blocks, then
flush. At sample i, set t = i / 48000 and advance phase from zero before
synthesis. Use double precision and radians.

```
f = 180 + 6 sin(2π 5t) + 25 sin(2π 0.8t)
phase += 2π f / 48000
a(k) = 0.1/k + 0.05 exp(−0.5 ((180k−800)/180)²)
             + 0.035 exp(−0.5 ((180k−2100)/250)²)
x = 2.43 sum over k = 1…26 of a(k) sin(k phase)
```

Count samples over [12000, 132000). For level variation, take periodic
Hann-weighted mean square in 1,920-sample windows starting at 12000 in
240-sample steps, ending strictly before 132000. Convert to dB before
computing population standard deviation. For a pitch reference, multiply
phase by the desired pitch ratio during synthesis. This reference preserves
harmonic amplitudes and does not model a singer changing vowels.

The two prototypes were measured **before** output gain. On the same hot
+3 vowel the waveform path had zero over-range samples and 0.0033 dB of
level variation. Spectral had 284 over-range samples and 0.0046 dB of
variation. These are floating-point overshoots. The m88 table counts
samples after integer clipping. A fixed −6 dB was useful for diagnosis.
It does not guarantee protection on arbitrary music or boosted EQ.

### Attacks and pitch

The initial spectral version moved isolated clicks by as much as 407 frames
(8.48 ms at 48 kHz). Correcting phase slope at detected attacks brought
both prototypes within one sample at ±3 and ±7. Large expansions also
exposed repeated waveform hits and circular spectral wrap. The fixes
constrain adjacent grains and exclude hits outside a synthesis window.
Test single clicks at frames 7000, 17121, 28513 and 37079 in a 48,000-frame
mono signal. Check the peak against `round(mark / speed)` and require over
99% of total energy inside the combined ±144-frame regions. Repeat with
pitch ratios and speeds 0.5, 1 and 2. The steady tones were 90, 220, 443
and 1,800 Hz. Isolated clicks passing does not settle the mixed attack test.

### Harmonics, chords and vibrato

This second experiment uses a different vowel from the 180 Hz overload
fixture. At 48 kHz generate three seconds of mono at the original pitch,
then render at 1×. Start with `t = sample / 48000`. For each partial,
sum `0.5 × amplitude × sin(2π × frequency × u + phase)`.

- **Held vowel** uses `u = t`, zero phase and `frequency = 188k` for
  `k = 1…26`. Amplitude is `0.46/k + 0.18 exp(−0.5 ((188k−800)/180)²) + 0.11 exp(−0.5 ((188k−2100)/250)²)`.
- **Moving vowel** uses the same partials with
  `u = t + 0.0009 sin(2π 5t) + 0.004 sin(2π 1.78t)`.
- **Chord** uses `u = t`. Starting at index `j = 0`, use fundamentals
  110, 164.81, 220, 261.63, 329.63 and 493.88 Hz. For harmonics `k = 1…7`
  use amplitude `0.12/k` and phase `0.1kj` radians.

Centre a 65,536-sample periodic Hann window at frame 72,000. Undo the known
vibrato time map with 15 fixed-point iterations and cubic interpolation,
taking the best single lag in 1 ms steps from −24 to +24 ms for the moving
vowel. Sum positive-frequency FFT energy outside ±4 Hz of every intended
shifted partial, excluding DC and Nyquist. Divide by total analysed energy.
This measures energy away from expected lines. It cannot penalize a missing
partial if the remaining energy is still on expected lines. It is distinct
from the earlier projection score.

| Energy outside target bands, % | −7 | −3 | −1 | +1 | +3 | +7 | Mean |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Vibrato · Normal | 0.771 | 0.728 | 0.760 | 1.630 | 2.697 | 4.637 | 1.87 |
| Vibrato · m88 HQ | 1.809 | 0.721 | 0.893 | 1.019 | 1.731 | 4.019 | 1.70 |
| Vibrato · waveform | 3.137 | 2.737 | 2.374 | 2.673 | 5.743 | 6.019 | 3.78 |
| Vibrato · spectral | 0.533 | 0.119 | 0.019 | 0.016 | 0.129 | 0.624 | **0.24** |
| Chord · Normal | 30.978 | 17.576 | 4.884 | 10.623 | 8.469 | 10.844 | 13.90 |
| Chord · m88 HQ | 10.773 | 23.443 | 10.893 | 23.093 | 26.968 | 6.721 | 16.98 |
| Chord · waveform | 7.263 | 3.328 | 1.031 | 1.240 | 4.021 | 12.234 | **4.85** |
| Chord · spectral | 7.090 | 11.775 | 0.335 | 1.151 | 14.557 | 14.697 | 8.27 |

The held vowel produced mean stray energy below 0.001% for both spectral
and m88 HQ, 0.017% for Normal and 0.110% for waveform. The moving voice
and the chord were much more informative. Spectral won every vibrato shift.
Its +3 and +7 chord failures warrant separate tests for close bass partials.

### Stereo song comparison

Use the [MUSDB18 seven-second archive](https://github.com/sigsep/sigsep-mus-db/releases/download/v0.4.0/MUSDB18-7-STEMS.zip)
from the [dataset project](https://sigsep.github.io/datasets/musdb.html).
Archive SHA-256 was `365f66acffc57282e474a4c24b32afec3678258c50b8d45646ac849b0a287df3`.
Take the **first 14** `test/` MP4 files in archive order. Use stream
index 0 for the mix and 4 for vocals. The original test used the native
FFmpeg decoder with V-Music resampling to 48 kHz stereo, converting signed
32-bit output to float by dividing by 2³¹. Each input had 326,566 frames.
The installed FFmpeg libraries work without a command-line `ffmpeg` program.
When preparing data elsewhere, check stream selection, leading padding,
amplitude and length before comparing results.

1. Use each mix and voice for six shifts (±1, ±3, ±7) at 1×, Keep formants
   off. Four methods give **672** renders. Keep unclamped float outputs.
2. Make a speed-linked sinc reference per input and pitch through
   `compare phase-raw 2 48000 SEMITONES SPEED` with `SPEED = 2^(SEMITONES/12)`
   at full precision. Equal pitch and speed must skip stretching. This
   reference has a different duration. It approximates the desired local
   spectrum and cannot serve as ground truth for timing or naturalness.
3. Allow a single delay per render in ±35 ms. Maximize normalized correlation
   of 1 ms stereo energy envelopes (square root of summed squares) from
   130 to 6,599 ms. Match candidate time `t + delay` to reference time
   `t/p`. Preserve all local timing errors.
4. Use periodic Hann windows of 1,024 and 4,096 frames, centred from
   frame 6000 to below 320000 in 480-frame steps. Reference centre is
   `round(t/p)` in frames. Use per-bin magnitude `sqrt(|L|² + |R|²)`
   above DC and below 19 kHz. Ignore frames where reference band power
   falls below 0.001 of its mean. Average `1 − dot(a,b)/(|a| |b|)` over
   valid frames. Lower cosine distance means closer local spectral shape.
   Also inspect the 95th percentile and the worst track.
5. Count the lowest mean distance across methods for each source and
   signed pitch. The short window is 21.3 ms, the long one 85.3 ms.
   Each row below contains 28 comparisons (14 songs in two directions).
   These are metric wins. The same song contributes multiple observations.

| Excerpt | Shift | Frames | Normal | m88 HQ | Waveform | Spectral |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Voice | ±1 | 1024 | 0 | 28 | 0 | 0 |
| Voice | ±1 | 4096 | 0 | 15 | 0 | 13 |
| Voice | ±3 | 1024 | 0 | 20 | 0 | 8 |
| Voice | ±3 | 4096 | 0 | 7 | 0 | 21 |
| Voice | ±7 | 1024 | 1 | 11 | 0 | 16 |
| Voice | ±7 | 4096 | 3 | 13 | 0 | 12 |
| Mix | ±1 | 1024 | 0 | 28 | 0 | 0 |
| Mix | ±1 | 4096 | 2 | 8 | 0 | 18 |
| Mix | ±3 | 1024 | 0 | 20 | 0 | 8 |
| Mix | ±3 | 4096 | 3 | 0 | 1 | 24 |
| Mix | ±7 | 1024 | 0 | 8 | 0 | 20 |
| Mix | ±7 | 4096 | 8 | 6 | 0 | 14 |

At ±3 on full mixes, the mean short-window distance times 100 was 2.175
for spectral and 1.798 for HQ. The long-window results were 1.813 and
2.626 respectively. Repeating with a cubic reference below 8 kHz changed
the spectral long-window mix count from 24 to 23. The other three winning
counts at ±3 were unchanged. Inspect both windows. A method can lead on
average and still fail on rapid changes.

| Unattenuated mix result | Renders above full scale out of 84 | Samples above full scale | Highest estimated dBTP |
| --- | ---: | ---: | ---: |
| Normal | 0 | 0 | −0.421 |
| m88 HQ | 2 | 2 | +0.058 |
| Waveform | 0 | 0 | −0.418 |
| Spectral | 4 | 15 | +0.655 |

No isolated vocal render exceeded full scale. The four original spectral failures
were test indices 3 at +7, 8 at −3 and +7, and 10 at +1. Use these as
peak regression fixtures. For texture, revisit index 11 mixes at ±3 and
−7, and index 5 vocals at −3 and −7. Use different tracks for final validation.

**Listening evidence.** Eight stereo preview rounds used training material.
Additional blind spot checks used short, loudness-matched excerpts downmixed
to mono. There was no consistent audible winner. Mono checks cannot establish
stereo image or device quality. The selection guides development. Transparency
remains unproven. The larger comparisons above were separate
research runs. The fast lab test covers the synthetic regression subset.

## Next experiments

Keep the frozen and adaptive controls for comparison. Check long-window
tails on index 16 at −3, crossings at −1, slow ripple at +3
and stacked voices alongside selective formant control. Use fresh
excerpts outside the measured intervals. The first passes on items 1–3 and offline fixed
attenuation in item 5 are complete. The remaining experiments follow.

1. **Freeze the control.** Save baseline renders and timing from the same
   build and input. Use short percussive material over a continuous sung
   note or chord. Compare unattenuated peaks and matched listening files.
   Record the worst excerpt alongside the mean. A simple click alone already
   passes. Keep the existing fast tests green at each change.
2. **Improve attacks first.** Inspect the marker spacing, the choice of
   attack when two share an analysis window and the hard group-delay
   threshold in `spectral`. Try a short-window onset detector and smooth
   per-bin confidence. Compare with a short percussive branch using soft,
   complementary weights. Keep one absolute clock and stereo decisions
   shared. Align latency before summing, check for comb filtering, and
   avoid moving the entire sustain with each drum hit. Test breaths,
   cymbals, repeated hi-hats and room tails.
3. **Resolve dense chords.** Compare a longer bass window and explicit
   peak matching across frames against the current single-resolution
   implementation. Keep the moving-vowel result as a countercheck. Test
   crossing notes and stacked voices. Avoid switching entire algorithms
   abruptly. The first target is a lower +3 chord error without losing the
   ±3 sustained vocal advantage or causing new short-window regressions.
4. **Check selective formant correction.** Compare the corrected voice,
   backing instruments and mix at matched levels. Include sibilants,
   layered singing and guitars. Investigate weak vocal correction and
   accompaniment spillover together before adjusting detector thresholds.
5. **Control peaks.** Save pre-EQ floating point and pre-PCM output, then
   check the final signal after EQ, gain, effects and overlaps. Compare
   fixed attenuation and a stereo-linked look-ahead safety stage. A global
   change in `write_audio` could alter Normal and unity playback. Preserve
   both. Require clean transitions and inspect gain reduction for pumping.
6. **Reduce latency.** Profile the repeated FFT work and the final drain
   with long inputs. Preserve decoder block independence and stereo phase.
   Check simultaneous pitch and tempo changes in Power Saver.
7. **Verify both apps.** Use the [native checks](tools/voidix/README.md#v-music)
   at both scales. Listen during seeks, range repeats and transitions.
   Check lyrics, vinyl position and V-Media timing during slider changes.

## Playback requirements

- For processed VoidEngine audio, reserve headroom and measure true peak
  after EQ, stereo processing and crossfade. Prefer fixed attenuation for
  known peaks. For streaming, compare conservative headroom with a linked
  look-ahead safety stage acting only on excess peaks. Target ≤ −1 dBTP
  on processed tests. Log gain reduction in tests and reject pumping.
  Keep Normal unchanged for comparison.
- Match round(input frames / s) after draining. Use the same absolute
  sample clock across arbitrary decoder block sizes. Prime after seeks from
  preceding audio and discard the lead-in. Account for look-ahead in the
  audible position, lyrics, vinyl arm and A–B loop. Flush the final tail once.
- Measure time to first sample, seek time, peak memory and worst processing
  time per block at 44.1, 48, 96 and 192 kHz. Initially budget up to 250 ms
  of source look-ahead and aim for twice real-time throughput at 48 kHz
  stereo on the target machine. Check underruns in Power Saver and at 2×.
  Report inability to sustain playback. Never silently change the engine.

## How to decide

| Check | Evidence for future changes |
| --- | --- |
| Integrity | Bit-exact neutral bypass with flat controls, exact processed frame counts, finite samples, no hard clipping, no clicks at seek, switch or end |
| Pitch and bandwidth | Steady tones within one cent in the passband, vibrato and glides compared with synthesized references, sweeps for aliasing and spurious tones |
| Texture | Track level variation, extra sidebands, transient spread, onset offsets and duplicated attacks. Inspect each alongside listening results |
| Stereo | Identical channels stay identical, opposite channels survive, panned sources stay put, mono fold-down reveals no new hollow tone |
| Listening | Compare Normal, m88 High Quality and candidates on the same randomized, time-aligned 8–15 second loops, matched within 0.2 LU. Include hidden repeats and allow ties |

Use test recordings only. Reserve different songs for tuning and final
judgment. Start at ±3 with dry and layered singing, a bright chorus with
cymbals, piano chords, guitar strums, sustained bass and wide reverb. Repeat
at ±1, ±7 and ±12, then test simultaneous tempo changes including the two
extreme duration ratios of 0.25 and 4. Score grain, harsh consonants, pitch
wobble, attack clarity, stereo stability and overall preference before
revealing names. Compare Keep formants on and off separately. Record ties and investigate repeatable regressions on full mixes.

## Research sources

The comparison of waveform matching, phase locking and harmonic/percussive
processing draws on [Driedger and Müller’s review](https://www.mdpi.com/2076-3417/6/2/57).
Use [ITU-R BS.1770](https://www.itu.int/rec/R-REC-BS.1770) for loudness and
true-peak measurement. [Roberts and Paliwal’s listening study](https://arxiv.org/abs/2006.00848)
motivates testing varied material alongside numerical measures.

For transient handling, see [Röbel’s phase vocoder paper](https://dafx.de/paper-archive/2003/pdfs/dafx32.pdf).
For envelope preservation, see [the DAFx source–filter discussion](https://www.dafx.de/paper-archive/2004/P_296.PDF).
[ITU-R BS.1770-5, Annex 2](https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.1770-5-202311-I%21%21PDF-E.pdf)
describes oversampled peak estimation. The lab uses a windowed-sinc
estimate and a gated loudness meter. Neither is a certified conformance test.

Dependency pins and licences are in [NOT-OURS.md](NOT-OURS.md),
[Signalsmith Linear 7bb1c8f3](recipes/signalsmith-linear/info) and
[Signalsmith Stretch 88061fd4](recipes/signalsmith-stretch/info).
The apps have their own FFT since 2026-12-27 (`desktop/vapps/void_fft.h`):
the output agrees with the one before to rounding, for a third of the
processor time. The offline lab uses the Linear FFT. Stretch supplies the
m88 comparator. Rubber Band was discussed as an optional comparison.
It has no measured result here and is not required to resume.
