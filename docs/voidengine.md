# VoidEngine pitch plan for V-Music

The first [offline comparison](../tools/voidix/voidengine/README.md) is
available as of 2026-12-21. The m88 player remains the baseline. Both
prototypes render short excerpts in memory. Streaming, adaptive formant
preservation, final playback peak protection and player integration remain open.

On the synthetic vowel below at +3 semitones, the waveform prototype
produced zero samples over full scale and 0.0033 dB of short-term level
variation. The spectral prototype produced 284 over and 0.0046 dB before
gain adjustment. The maximum steady pitch errors across four tones at
±3 and ±7 semitones were 0.854 and 0.002 cents respectively, rounded up.
These measurements do not establish a listening preference.

## Prototype decision, 2026-12-21

Continue with **spectral VoidEngine** for independent pitch. Prioritize
steady tone and moving vocals. Keep Normal available. Leave m88 unchanged
until short attacks, dense chords and peak control improve.

The comparison used the first 14 songs in archive order from the test split
of the [MUSDB18 sample set](https://github.com/sigsep/sigsep-mus-db/releases/tag/v0.4.0).
Each song contributed a voice stem and a mix, separate from the preview
material. Four methods at ±1, ±3 and ±7 semitones produced 672 stereo
renders at 48 kHz and unchanged speed, with formant compensation off.
Short blind spot checks used loudness-matched mono excerpts. They did not
produce a consistent audible winner.

For each pitch, resample the original with speed linked to pitch. Compare
local magnitude spectra at corresponding positions in the song, compensating
one overall delay per render. This approximates the desired local tone
while allowing each engine to reconstruct phase differently. Average the
cosine distance between stereo magnitude spectra in Hann windows every
10 ms, excluding near-silence. Lower distance indicates closer spectral
shape. It cannot establish naturalness or assess playback on hardware.

| Lowest mean distance at ±3 semitones | Voice, 28 renders per method | Mix, 28 renders per method |
| --- | --- | --- |
| 1,024 samples, about 21 ms | m88 High Quality, 20 | m88 High Quality, 20 |
| 4,096 samples, about 85 ms | Spectral, 21 | Spectral, 24 |

Replacing the sinc reference with cubic interpolation and limiting analysis
to 8 kHz changed the last count to 23 and left the other three unchanged.
The longer windows resolve closer harmonics. Short windows better localize
rapid changes. These counts describe measurements, not listening votes.

A synthetic 188 Hz vowel with 26 harmonics, vibrato and a slow pitch glide
favoured spectral at all six shifts. After undoing the known pitch motion
and allowing up to 24 ms of constant time alignment, the mean fraction of
energy more than 4 Hz from the intended harmonics was 0.24% for spectral,
1.70% for m88 High Quality, 1.87% for Normal and 3.78% for waveform.
On a steady six-note chord, waveform led with 4.85% versus 8.27% for
spectral. The chord test alone would have led to a different choice.

Four of the 84 spectral mix renders contained samples above full scale
before attenuation. Two m88 High Quality mix renders exceeded full scale.
Normal and waveform had none. Require peak protection and a repeat of the
short-window comparison before enabling the new path in V-Music. Check
large shifts separately. The ±3 result does not hold across every interval.

## What the listener gets

Two choices in Speed & pitch. **Normal** keeps the existing FFmpeg path.
**VoidEngine** prioritizes fidelity and can read ahead. Reuse the saved
quality flag. Keep Vinyl as a link between speed and pitch, and Keep formants
as a timbre preference for independent pitch. Neither adds a quality tier.
Preserve the current default and saved settings. Leave V-Media projects and
their renderer alone during development.

Prioritize a natural lead voice in a finished stereo song at ±1 to ±4
semitones and unchanged speed. Listen for clean sustained vowels, continuous
slides, clear consonants, a stable stereo image and a single distinct attack
on every drum hit. Cover the whole ±12 semitone and 0.5–2× speed range.
Changing pitch while holding time cannot be lossless. An upward shift can
move real content beyond the output bandwidth. Filter it before it folds
back. Avoid inventing missing treble after a downward shift.

## First isolate the distortion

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

## Build in order

1. **Separate overload from pitch artifacts.** Save floating-point output
   before EQ and before PCM conversion. Compare the existing paths with
   enough fixed gain reduction to avoid overload, including peaks between
   samples. Loudness-match by attenuating the louder render. Keep another
   pass at unity to catch clipping. Listen before investing in a new
   algorithm. A new pitch algorithm alone cannot protect the final mix.
2. **Establish the simplest reference.** For pitch ratio p = 2^(semitones/12)
   and speed s, stretch duration by p/s, then read at p times the original
   rate with one band-limited resampling pass. At +3 and 1×, 10 seconds
   becomes 11.892 seconds internally and returns to 10 seconds. Use a
   fractional phase accumulator, shared by both channels, and a windowed
   sinc with cutoff adjusted for p. Compare against the existing resampler
   on sweeps and impulses. At p = s skip stretching. At p = 1 skip pitch
   resampling. At unity bypass both and all new gain processing.
3. **Preserve the original waveform where practical.** Start with stereo
   waveform-similarity overlap-add. Search near the nominal source time for
   a consistent join across both channels. Sum channel correlations without
   folding to mono. Anchor every search to the absolute time map to prevent
   drift. Compare against Normal on vibrato, consonants and repeated attacks.
   A good match on one note can be a poor match on a chord.
4. **Test a separate candidate for dense mixes.** Track spectral peaks
   across frames and lock nearby phases to each moving peak. Test longer
   analysis for close bass notes and shorter analysis for moving vocals.
   Detect attacks with short windows and look ahead for the end of each
   attack. Use soft, complementary weights for sustained energy and
   percussion. Give attacks one placement on the target timeline, preserve
   their local shape, and absorb timing changes in the surrounding decay.
   Preserve the texture of breaths, cymbals and room tails without forcing
   them onto a harmonic grid. Use one time map and shared decisions for
   stereo, retaining relative channel phases. Check alignment and unity
   reconstruction before combining branches. Reject combinations that
   introduce comb filtering, double hits or flutter when confidence changes.
5. **Protect vowel tone selectively.** With Keep formants enabled, estimate
   the broad spectral envelope of stable voiced regions. Compare the
   original envelope with its shifted counterpart in log magnitude, smooth
   over time and frequency, cap the correction and fade it out on weak or
   ambiguous evidence. Test with backing vocals and guitars. Avoid assuming
   that a stereo mix has one fundamental or that the centre is a vocal.
   Compare sibilants separately. Avoid boosting noise in spectral gaps.
6. **Choose by listening, then integrate.** Keep the simplest candidate
   that wins on held-out songs. Use existing FFT and audio dependencies for
   the prototypes. No new service or model is needed. Use bounded buffers
   on the playback worker, preallocate scratch space and use double precision
   for timing, phase and accumulated gain. Measure the benefit of higher
   sample precision before paying for it throughout.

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

| Check | Evidence needed before replacing High Quality |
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
revealing names. Compare Keep formants on and off separately. Keep the
prototype out of the player if preference over Normal is inconsistent on
vocals or there is a repeatable regression on full mixes.

## Design references

The comparison of waveform matching, phase locking and harmonic/percussive
processing follows [Driedger and Müller’s review](https://www.mdpi.com/2076-3417/6/2/57).
Use [ITU-R BS.1770](https://www.itu.int/rec/R-REC-BS.1770) for loudness and
true-peak measurement. [Roberts and Paliwal’s listening study](https://arxiv.org/abs/2006.00848)
motivates testing varied material alongside numerical measures.
