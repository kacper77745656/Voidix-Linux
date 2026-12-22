# Voidix project notes

## 1. Design goals

Keep idle CPU and memory use low. Prefer event notifications over periodic checks, start services on demand and redraw only damaged regions. Use C for system and desktop code. Share recipes across hardware profiles.

## 2. Current release

Local m91 (desktop 0.115) takes the VoidEngine treble above 1 kHz from the original waveform, so chords and low voices keep their texture. Generation 121 is installed for the next start, including vmedia-local. Generation 120 (m90) is running and becomes the fallback.

Local m90 (desktop 0.114) refines VoidEngine. It keeps harmonics in step through connected notes and glides, restores the stereo width and recovers faster after loud peaks.

Local m89 (desktop 0.113, FFmpeg 8.1.2 release 5) replaces High Quality with VoidEngine in V-Music and V-Media. The public kit is still m84.

Local m88 (desktop 0.112 release 2) adds V-Music EQ and streaming pitch controls, tag editing and V-Media timing changes. The kit passed staged verification.

Local m87 (desktop 0.111, FFmpeg 8.1.2 release 5) adds V-Music library views, watched folders, playback tools and V-Media timeline range deletion. The kit has been staged for testing.

Local m86 (desktop 0.110) retunes continuous Nylon and Steel and stabilizes picked-note tracking.

Local m85 (desktop 0.109) adds guitar input gain, limiting, body modelling and sample triggering to m84. The public m84 kit (desktop 0.108, core 0.50, LAME 3.100) adds live guitar to m81–m83. The m83 kit builds on m81 or m82. It enables MP3 export and discovers an optional local audio package under /usr. The m82 kit (desktop 0.106) adds the resizable V-Media dock, clip metadata, private recovery, VMP9 sound controls, inserts, automation, freeze, audio loops and WAV stems. It is incremental and requires m81. The earlier public m69 kit adds the official Spotify Linux desktop client to m68. This incremental update omits the changes in m65 through m68. Local m75 includes the local Spotify and audio updates, removable storage, V-Editor and V-Music. Local m76 renames V-Editor to V-Media and adds the first music production controls (desktop 0.100 and FFmpeg 8.1.2 release 4). Local m77 adds portable V-Media projects, track recording and arrangement, patterns and automation (desktop 0.101, core 0.48, FFmpeg release 4). Local m78 (desktop 0.102) adds compact track rows and an eight-band Advanced EQ. Local m79 (desktop 0.103) adds the track type menu, independent beat and instrument tracks, arrangement editors and pointer-based region splitting. Local m80 (desktop 0.104, core 0.49) adds musical regions, a loop browser, sound controls, MIDI and a side-by-side mixer. Local m81 (desktop 0.105) includes the m80 core for upgrades from m78, plus the V-Media loop library, held notes and compact editing views. m67 (voidix-desktop 0.94) fixes recording while minimized. m66 adds Screen Recorder (voidix-desktop 0.93, voidix-core 0.46). The local m65 preview includes Mistral 0.7 with optional inline scripts and manual Google verification forms. Interactive reCAPTCHA is unsupported in m65. After an explicit Verify action, development builds check script integrity and cross-origin permissions and isolate the initial Google verification frame. Chromium handles web files. The reference profile uses Linux 7.3.5 with built-in drivers. Panel self-refresh and Panel Replay are disabled after flicker during redraws.

## 3. Architecture and desktop

- Boot uses a single EFI image and LUKS2 root. Device identifiers belong in the local build environment.
- Packages use SHA-256 checksums. Updates switch generations at restart and retain a fallback.
- Sandboxed apps receive explicit file grants and per-app network permissions. Network modes are On, Local and Off. CPU budgets fall from four cores to two in Power Saver. Terminal is exempt.
- vcomp translates surface damage through the pending viewport before copying shared-memory pixels. Buffer damage is already in pixels.
- Spotify runs under its own app ID on Wayland. Its launcher uses software rendering because GPU startup was unreliable in the headless compositor. The client uses its bundled Chromium Embedded Framework. A private GTK browser association opens Spotify login links in Chromium inside the same sandbox. Voidix draws the window buttons. The optional app entry `buttons = X,Y` positions the first button in logical coordinates. Spotify requests 160,32. Its private libpulse.so.0 implements the playback calls used by the pinned client. The queue accepts a whole block across its target length and reports zero writable bytes until it drops below target. Storage is capped at twice the target. A per-stream writer sleeps when idle and uses a 200 ms ALSA buffer. It converts non-48 kHz input with a 96-tap windowed-sinc filter, preserving 32-bit PCM at 48 kHz. No system tray or background service is added.
- vaudio accepts both legacy 16-bit and new 32-bit playback rings, accumulates samples in 64 bits and writes 32-, 24- or 16-bit PCM according to the device. It retains partial writes, and preserves playback intent across underruns. Output preference is a connected analog headset, USB audio, HDMI/DisplayPort and then onboard speakers. vpower publishes volume and mute for digital outputs. Legacy monitor and microphone recording remain 16-bit; the high-resolution monitor captures the pre-volume mix.
- Files discovers removable volumes using kernel device events. Clicking or dropping on a volume mounts it with restricted mount flags; cross-volume drags copy by default, and eject flushes writes and refuses busy volumes. FAT, exFAT, NTFS, ext2/3/4, XFS and Btrfs support read/write. HFS and HFS+ open read-only. File imports discard privileged mode bits and refuse links and special files.
- Chromium recreates its Widevine location hint in the memory profile at startup if the app account has a separate installation in `~/.config/WidevineCdm`. Component updates remain disabled.
- Mistral runs inline scripts in sandboxed content processes only for sites the user enables. Google Search uses a separate in-memory cookie jar when Google scripts are enabled. Search may retry the same query once. The development verification frame supports one classic worker in a separate JavaScript realm with no independent network access.
- Screen Recorder (app id `snipping`, binary `vsnip`) takes screenshots, records the whole screen and records the sound playing. Video uses the GPU's H.264 encoder through VA-API. Our own code writes the H.264 headers, MP4 and FLAC. Audio Recorder saves vaudio’s mix before device volume as 48 kHz stereo WAV in selectable 16-, 24- or 32-bit PCM (default 24-bit). Video captures the 16-bit mix. On an unlocked desktop, vcomp keeps minimized Screen Recorder active during capture using vaudio’s recording list or the active video session. The app reports silence and dropped audio. The capture protocol's version 2 adds `record`. Pictures follow screen changes at the panel's rate, halved in Power Saver above 75 Hz.
- V-Music reads local files through private FFmpeg I/O. It stores metadata overrides, playlist membership, ratings, play history and watched folders in a versioned private library with a legacy reader. Inotify handles new files while open. The audio worker maintains the ALSA stream across matching formats, mixes overlaps, applies ReplayGain and EQ and shares the FFmpeg timing chain with V-Media. Audio progress drives the spectrum and LRC display. The visible vinyl interpolates the audio clock at compositor frame cadence, with a fixed-length tonearm following track completion. The optional sleep timer uses a single deadline. The saved quality flag selects Normal (FFmpeg) or [VoidEngine](VoidEngine.md) for independent speed and pitch. VoidEngine shares one streaming spectral implementation with V-Media. Linked peak protection follows the effects and track overlap. Simple EQ adds two shelves and a midrange bell to the graphic and parametric controls.
- V-Media is sandboxed. vaudio recognizes the app by its assigned UID for mic input only, while the system switch is enabled. The exception does not grant system mix capture. A separate V-Media capture request selects Mustang Micro USB audio with the same mic switch and recording indicator. The mixer rejects simultaneous microphone and amp capture. The six stereo guitar tones run on the capture worker and can be monitored or recorded. In m86, Nylon and Steel have a retuned continuous Live path for chords and an optional monophonic Picked notes path with a separate release tail and short pitch hold for the installed guitar samples. Both feed a linked stereo peak limiter. The audio worker uses pipe notifications. Playback, waveform scans, recording and export run on demand.
- The desktop uses charcoal surfaces, Inter, a muted blue default accent and rounded outline icons. The full bar is the default. All layouts keep Home and Quick Settings accessible. vcomp draws a soft shadow around each window that stands free, deeper for the active one, with a one-pixel light edge. Home, Quick Settings, previews and cards have the same shadow. Maximised, snapped and full-screen windows and the bar have none. Shadows are painted only outside the window and only where something changed, so they cost nothing at rest.
- [Interaction guidelines](docs/interaction-guidelines.md) cover shortcuts, file drops and cancellation. [Application notes](docs/apps.md) cover document formats, navigation and tests.

### V-Media — music production

V-Media stores up to 128 regions across eight tracks. VMP4 saves the musical grid, region patterns, mixer and sound settings with embedded audio. VMP5 adds per-pitch ties for held notes. VMP6 stores clip names and colours. VMP7 adds library patch IDs and strum. VMP8 adds 64 steps, drum lane settings and a project key. VMP9 adds insert chains, synthesis settings, automation curves, bus levels and frozen track links. Readers retain VMP1–8 support. A one-shot deadline saves changed projects in the private app home after one minute. A directory lock protects each live session. Projects include full recordings even when trimmed or muted. Use a rendered mix for sharing.

V-Media starts with the dock closed. Select a header for sound controls or double-click a clip for its editor. A searchable library of 30 original phrases supports drag placement at project tempo. Matching adjacent cycles can merge into one region. Each track can open Advanced. The small window uses compact track headers with segmented peak meters. Pad controls dock beside the beat grid. Meter, tempo and snap control the timeline. Instrument regions move, split and repeat. Each has one of eight patterns per track. Drums support six adjustable lanes, three kits, imported sample sounds and up to 64 steps. The piano roll scrolls across five octaves with patterns of up to 64 steps. Drag a note edge to set its duration. Scale lock and chord selection work independently of timeline snapping. The mixer has channel meters, pan, delay and room sends, master volume and repeating automation. Regular and eight-band EQ remain available.

V-Media mixes in floating point and offers VoidEngine timing and Match project BPM for audio clips. The first track sets the output format. FFmpeg decodes imports and handles rate conversion, Normal timing and Tape. Native synthesis, compression, EQ, gain and space feed WAV or FLAC output. Numbered WAV stems include track processing before the master. The desktop recipe links the LAME encoder for MP3 export. ALSA mic takes use a source-speed backing without master effects. MIDI files exchange pitched note durations and short drum hits. Typing keys and read-only MIDI input are optional. vaudio checks the V-Media app identity before passing a read-only descriptor for the first available raw MIDI input. MIDI input uses descriptor readiness. See the [V-Media workflow](docs/apps.md#v-media).

m87 adds Shift-drag inside clips and a right-click Delete selection action. The edit closes the gap on the selected track and supports undo.

The optional vmedia-local package installs 432 multisamples and kits in /usr/share/vmedia-sounds and three offline effects in /usr/lib/vmedia. The bank uses offline FluidSynth, sfizz and Surge XT CLAP rendering. Projects reference local multisamples. The desktop does not host live plug-ins. Personal musical and audio loops follow key and tempo. An optional offline helper prints CHOW Tape and Airwindows effects to audio. Native instruments support four inserts, 18 automation lanes and two shared sends. See the [stage checks](docs/vmedia-checks.md).

#### What to borrow

| Reference | What works | Reported friction and design response |
| --- | --- | --- |
| GarageBand for Mac | [Tracks, loops, instruments, Drummer and the piano roll](https://support.apple.com/guide/garageband/welcome/mac) let people build a song around a recording. [Smart Controls](https://support.apple.com/guide/garageband/gbndf553bab8/mac) put a few useful sound controls within reach for each instrument. | [Macworld](https://www.macworld.com/article/668212/garageband-for-mac-10-4-6-review.html) found level adjustments cumbersome when mixing. [Some users](https://www.reddit.com/r/GarageBand/comments/1keu77g/) want more control over effects routing. Keep level and meter visible, show effects in processing order and let users expand each effect for precise settings. |
| FL Studio | The [step sequencer](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/channelrack.htm), piano roll and [Playlist](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/playlist.htm) make it easy to build a beat, reuse patterns and arrange variations alongside audio and automation. | [Users describe confusion](https://www.reddit.com/r/FL_Studio/comments/1i7ttou) about which mixer channel controls a clip in the flexible [routing workflow](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/basics_workflow.htm). Follow the idea behind FL Studio’s Track Mode. Give each track a matching mixer strip by default and show its output. |

Both apps let musicians hear a short idea in context and refine it before arranging the whole piece. In V-Media, keep a loop playing while controls change. A useful first test is whether someone can soften a harsh vocal and compare two reverb settings without losing their place.

#### Checks and later work

- Measure CPU use, listen for timing artifacts, check the recording offset on a real device and test the system mic switch during an overdub. Compare the mix with the exported WAV. Test large project saves, reopening and disk-full handling.
- Longer arrangements, multi-part MIDI import and per-track insert effects are possible extensions. The current piano roll scrolls over five octaves and uses a sixteenth-note grid. Import currently limits held notes to a single bar.

## 4. Road to 1.0

1. Complete the installer. Driver selection and kernel generation work on the reference profile. Remaining work includes live USB creation, hardware scanning, firmware selection, encrypted disk setup and the graphical installer. Validate AMD support and boot on a dedicated test drive.
2. Reduce idle memory and CPU use. Measure Chromium and graphics allocations separately. Compare idle power at 60 and 120 Hz and measure lid-closed sleep.

Reduce [VoidEngine](VoidEngine.md) startup delay and high-rate CPU cost in both apps. Test sustained notes and percussion together on fresh excerpts after the final mix correction. Compare the streaming limiter against offline fixed gain at matched loudness. For V-Media, check continuity across chord changes, assess pluck detection on repeated notes and measure live guitar monitoring delay and playback load and input timing on hardware with large arrangements and live edits. Keep personal sample and plug-in packages separate from public release archives. Investigate live engine controls, flexible bus routing and audio device selection through vaudio.

## 5. Verification backlog

- Compare m91 VoidEngine with m90 and Normal at matched loudness, blind, at −1 to −4. Use chords, connected singing, bells and wide mixes.

- Listen to m90 VoidEngine with Keep formants on and off, especially the weak correction on test 36, accompaniment on 25 and 40 and vocals on 43. Check the 185 Hz crossing at −1, early percussion, stacked voices and stereo hardware. Check startup, seeks, gain changes and transitions on hardware. At 192 kHz both tested shifts with formants exceeded real time on the build host.

- Check pitched V-Music audio for overload after EQ and compare vocals at matched loudness with headroom. Test sibilants, sustained notes, attacks and stereo stability on held-out songs.

- Check the Mustang Micro Plus levels, direct monitoring bleed and headphone latency by ear. Compare Live with Picked notes during rapid changes in m86. Check dock resizing, contrast, bounce playback, meters and private recovery in the m86 sandbox. Check that the launcher finds Nylon Guitar and Print FX after restart.

- Compare vocal pitch changes with and without formant preservation, especially large downward shifts. Check vinyl animation on the 120 Hz panel, including album artwork, pause and seeking. Check m89 V-Music timing, ReplayGain, cover art, crossfade, LRC sync, media keys and the sleep deadline on hardware with a long playlist, minimized playback, headset and USB DAC changes, and opening files from Gallery and removable storage.
- Test USB MIDI, external output, buffer changes and CPU load with a frozen track. Compare the exported stems and mix by ear.
- Compare Regular and Advanced EQ during hardware playback and listen for transients when switching modes. Check V-Media with a long m73 Audio Recorder file, including opening from Gallery through Files, listening on a USB DAC, and exporting to Downloads. Listen for stretching artifacts, loop seams, clipping and lag during live effect changes. Check that the renamed launcher and WAV association work in the sandbox.
- Check m84 on hardware with a USB MIDI keyboard, microphone count-in and overdub timing. Verify device disconnect, loop seams, preview latency, sample swaps, room sends and MIDI interchange. Compare moved, split and repeated regions with rendered audio.
- Spotify reached a signed-in desktop on m70 but playback failed at the start of a track. On m71 the signed-in client loaded the adapter but stayed paused with one frame free and no frames sent to vaudio. On m72 signed-in playback starts but intermittent audio cuts and lag were reported. On m73 verify long signed-in playback, seeking, pause and resume while minimized, wired headset and USB DAC hotplug and volume, and the device bit depth and rate on hardware. Check menu access, QR and browser sign-in, browser callback, relaunch and logout on hardware. Separately check protected playback in Chromium on m68.
- Check Mistral cookie persistence, touchpad input and HTTPS navigation on hardware. Live Google results and opening a result remain unverified. The latest live query required reCAPTCHA. The initial frame script now finishes. Its worker still needs timer support.
- Verify external drive hotplug, FAT/exFAT/NTFS and Linux filesystem copies, drive-to-drive transfer and safe eject on hardware.
- Check m73 audio capture during browser playback on a laptop, including minimizing and restoring. Check screen recording on hardware for 120 Hz pacing, Power Saver, sound sync over a long recording, an external screen, and playback in Chromium, LibreWolf and Mistral. hh cannot run the compositor side.
- Compare bar previews with the shell over custom wallpapers. Check auto-hide, Home scrolling, display stability, Settings, file drops and full-screen screenshot paste into Writer.
- Check exported documents in Word for pagination, fonts, tables and pictures. DOCX import, print preview, column sizing and image resizing remain open.
- Verify IPv6 on a routed network and startup with a hardware clock set too far ahead.
- Revisit older coordinate-based UI tests and known failures in Activity scrolling, partial redraw, app damage, GPU rendering and Files fi8. General Wayland drag and drop remains open.

## 6. Build and release

[Build notes](tools/voidix/README.md) cover desktop tests and release checks. Keep EFI fixtures isolated from the live boot partition. A kit dry run checks update logic only. Compile the packaged sources separately to catch missing build dependencies.

## 7. Browser integration

Mistral is maintained separately. The pinned revision in `tools/voidix/mistral-source.sh` supplies the archive for `recipes/mistral/`. Keep shared vkit, vwin and vcomp fixes in sync across projects.

## 8. Maintenance notes

- 2026-12-22 · Window shadows and a light edge, approved by the owner. A whole-screen frame of two windows went from 2.3 to 2.6 ms on the reference laptop (8.3 ms are available at 120 Hz). The new `real-gpu.sh` runs the compositor's real drawing code on the GPU without a display. It compares every partly repainted frame with a whole redraw while windows open, move, snap, maximise, minimise, change focus and close and menus open. It found that a focus change did not repaint the shadow, which is fixed. All four animation styles now pass with no wrong pixel. 27 desktop tests passed on a plain build. No kit yet.
- 2026-12-22 · First part of a review of every app and the desktop. Shared drawing is faster and pixel-identical: fills, blends, corners, text and the change scan. An app can now draw only what moves by itself (`moving` in `vwin.h`), and V-Music uses it for the record, playing bars, spectrum and time. At 2880×1800 the Songs page while playing fell from 19% to 0.7% of a core. Now Playing went from 31 to 63 pictures a second and from 61% to 6% of a core. A wheel step that cannot move anything no longer draws the window. V-Music covers are scaled smoothly at the size shown. Checks: 16.8 million blends, 270,000 shapes and 14,400 text lines matched the old code; V-Music's partial pictures matched whole ones in 12 situations, and the same check caught two injected faults. The desktop, V-Music and V-Media tests ran on a plain build. Files passed 20 of 20 checks and Writer 28 of 28 in a private test root (their first run without one had tested nothing, although the scripts reported success). Eight tests fail exactly as they do without the change: activity-scroll, grow-text, partial-redraw (Database hover), suspend-bg, home-scroll, kbd-light, level-bar and look-page. The menu and level-bar picture comparisons need Python's PIL, which this machine lacks. The test compositor ended the real Terminal 5 s after a test's last window closed; it now keeps to private app groups. No kit.
- 2026-12-22 · Built and installed local m91 for the next start, with the VoidEngine treble stage. Checksum, kit dry run, staged package verification and 29 jobs on the packaged V-Music, V-Media, mixer, DSP and stream tests passed. All 368 installed files and links matched staging. Listening remains open.
- 2026-12-22 · The owner found m90 better than m89 but still slightly airy beside Normal. VoidEngine now takes the treble above 1 kHz from the original waveform, with phase-matched joins. Chords and low voices with vibrato keep their texture. `pulse` checks both, and m90 fails them. Three lab limits changed, as recorded in VoidEngine.md. `quality --full`, the stream test and 30 native V-Music, V-Media, DSP and mixer jobs passed on a plain build. No kit and no listening test yet.
- 2026-12-21 · Built and installed local m90 for the next start. The VoidEngine output guard now uses a 0.88 ceiling and an 80 ms release. `quality --full` and the lab, stream and native tests passed. Packaged V-Music and V-Media checks at both scales, mixer, checksum, kit dry run and staged package verification passed. All 368 installed files and links matched staging. Hardware listening remains open.
- 2026-12-21 · VoidEngine sounded airy beside Normal. Connected notes lost their treble pulse and the projections widened the stereo image. Both are corrected in the shared engine, with a new `pulse` lab check that m89 fails. Lab checks including `quality --full`, the stream test, V-Music at both scales, mixer, vinyl, and V-Media preview and export passed on a plain build. No kit and no listening test. Low voices with vibrato and the level difference from Normal remain open.
- 2026-12-21 · Built and installed local m89 for the next start. Shared streaming VoidEngine replaces High Quality in both apps. Native DSP and stream tests, two local FLAC checks, 1×/2× packaged UI and preview/export checks, mixer, checksum, kit dry run and staged package verification passed. All 368 installed files and links matched staging. Hardware listening remains open.

- 2026-12-21 · Offline VoidEngine now recombines hits before the final two corrections. All 64 local FLAC shifts improved in the long window and 60 improved in the short window. Raw peaks rose from +5.37 to +6.38 dBTP. All 128 protected renders stayed at or below −1.05 dBTP. Native DSP, mixed hits, 48 crossings and 54 vowels passed. No player change or kit.

- 2026-12-21 · Refined offline VoidEngine pitch shifting. Worst level error on the original 12 stereo crossings fell from 4.238 to 1.449 dB. Short-window error fell on 29 of 32 local FLAC shifts. Long-window error rose on 18. Native DSP, 48 crossings, 54 vowels, 96 protected renders and isolated playback controls passed. No player change or new kit.

- 2026-12-21 · Added labelled playback to the offline VoidEngine listening tool. Level and peak checks passed. Named and blind switching, pause, restart, next and quit passed with an isolated ALSA sink. No player change or new kit.

- 2026-12-21 · Refined offline VoidEngine voicing detection. Test 38 accompaniment change at +3 fell from 14.12% to 2.53% relative RMS. Native DSP tests passed. All 40 vocal shifts beat off and 35 beat the previous detector. Fresh off renders matched `6e2a64c`. No player change or new kit.

- 2026-12-21 · Offline VoidEngine Keep formants reduced envelope error in all 54 synthetic cases and 32 vocal shifts across 16 songs. Native DSP tests passed. With the option off, raw and protected output matched `6e2a64c` byte for byte in 64 song cases. No player change or new kit.

- 2026-12-21 · Offline VoidEngine stereo refinement reduced the worst error across 12 synthetic crossings from 12.35 to 4.24 dB. Native tests and 248 protected song renders passed peak checks. The 192 kHz run was slower than real time. No player change or new kit.

- 2026-12-21 · Improved offline VoidEngine attacks and chord tracking. Native DSP checks passed. All 184 protected song renders measured at most −1.05 dBTP. Some held-out long-window comparisons regressed. No player change or new kit.

- 2026-12-21 · Consolidated the V-Music pitch research in [VoidEngine.md](VoidEngine.md). Verified the pinned header downloads and offline DSP checks. Documentation only, no new kit.

- 2026-12-21 · Selected spectral VoidEngine for further development after 672 offline renders, blind mono spot checks and synthetic vibrato and chord tests. Four spectral mix renders exceeded full scale. No player or kit changes.

- 2026-12-21 · Built two offline VoidEngine prototypes, no new kit. Pitch, attack, duration, stereo, alias rejection, vowel, meter and ALSA file playback checks passed. Prepared eight matched blind comparisons. Listening remains open.

- 2026-12-21 · Planned VoidEngine, no new kit. A loud synthetic vowel clipped in m88 High Quality at +3 semitones. A −6 dB preamp cleared clipping in all tested variants. Listening on full mixes remains open.

- 2026-12-21 · Built local m88 through vx build. Staged verification, checksum, dry run, Escape, 1×/2× V-Music and V-Media checks, mock mixer, transitions, tags, vinyl, arrangement and studio checks passed. Hardware listening remains open.

- 2026-12-21 · Local V-Music preview with streaming pitch processing and Simple EQ. Plain build, synthetic vocal comparison, 60 tone measurements, preset checks at both scales, 96,000-frame mixer and shared effects tests passed. Listening on music remains open.

- 2026-12-21 · V-Music source preview. Cached platter, compositor-paced rotation, interpolated playback position and fixed-length tonearm. Plain builds, clock and tonearm geometry, library, bit-exact playback and pause/resume passed. An 8 ms headless compositor yielded 123.5 and 119.5 frame callbacks per second at 1× and 2×. Panel cadence and listening on hardware remain open.

- 2026-12-20 · Restored the Voidix palette and system accent in the V-Music source and local preview after m87. Plain build, library and playback checks, and headless theme pixel checks passed. No new kit.

- 2026-12-20 · Built and staged local m87 through vx build. Plain build, Escape, dry run, package verification, 1×/2× library tests, eight audio format cases, 96,000-frame mixer check, folder events, queue reorder, matching-format gapless output, one-second crossfade, EQ, timing and V-Media range and effects checks passed. Hardware listening and desktop integration remain open.

- 2026-12-20 · Added right-click deletion for selected V-Media timeline ranges and Shift-drag inside clips in the source preview. Plain build, Escape, keyboard deletion, 1×/2× context deletion and PCM export, track split and project round trip, and editor checks passed.

- 2026-12-20 · Built local m86 through vx build with FFmpeg 8.1.2 release 4 and installed generation 118 with m85 as fallback. Kit checksum, dry run, plain build, Escape, staged verification, four-rate guitar fixtures and packaged 1×/2× synthetic guitar, takes and export passed. All 51 installed payload files and links matched staging. First boot and hardware listening remain open.

- 2026-12-20 · Preview only, no new kit. Retuned continuous Nylon and Steel, stabilized picked notes and added a bounded monitor write retry. Plain build, offline passage, pitch fixtures and 1×/2× mock guitar and export checks passed. Launched via vapp. Hardware listening remains open.

- 2026-12-20 · Built local m85 through vx build, installed generation 117 and launched a private m85 preview through vapp on m84. All 51 payload files and links matched staging. Plain build, Escape, dry run, package verification, DSP, 45 pitches per bank at four rates, 1×/2× synthetic monitoring, sample playback, takes and MP3 checks passed. Mustang USB enumeration confirmed. Physical listening and first boot pending.

- 2026-12-20 · Published m84 and installed the rebuilt download as generation 116 with m81 (113) as fallback. All 79 payload files and links matched staging. The local bank and offline effects remain available. Plain build, Escape, kit dry run, package verification, four-rate DSP and 1×/2× synthetic monitoring, recording, overdub, isolation and MP3 checks passed. Physical Mustang Micro Plus enumeration and latency remain untested.

- 2026-12-20 · Published m83, rebuilt the verified download and installed it with vmedia-local as generation 115. It supersedes pending m82 and keeps m81 as fallback. Plain, Escape, native audio, dry run, 1×/2× headless and minute recovery checks passed. All 488 installed payload files and links matched staging. Generation 115 passed bank, print and MP3 checks. Boot and hardware listening pending.

- 2026-12-20 · Built m82 (desktop 0.106) through vx build, published it to artifacts and installed the downloaded copy as generation 114 with m81 (113) as fallback. Staged verification, checksum and kit dry run passed. The download matched the built kit. Packaged V-Media passed nine headless tests at 1× and 2× (core, dock, editor, phrase, rack, audio loop, tracks, song, live) and recovery. All 52 packaged files and symlinks matched the new generation. First boot and hardware listening remain open.

- 2026-12-20 · Optional sound library and editor source, no kit. Two native bank builds produced 432 entries including 132 Surge presets. One duplicate whistle pair. Guitar search, project render comparison and 1×/2× personal loop key and tempo checks passed.

- 2026-12-20 · V-Media VMP9 source and optional local helpers, no kit. Plain desktop, Escape, PCM, timing, arrangement, studio and minute recovery passed. Sixteen headless cases passed at both scales including audio loops, rack, print, freeze, stems and MP3 export. Hardware checks pending.
- 2026-12-20 · V-Media source only, no kit. Plain builds, Escape, PCM, effects, arrangement, studio, 1×/2× headless editing, live controls, recording, export, dock and bounce passed. Interrupted-session recovery passed at one minute. Hardware listening remains open.

- 2026-12-20 · Installed local m81 as generation 113 for the next restart with m78 (112) as fallback. The kit checksum and package verification passed. All 82 packaged files and symlinks matched the tested build. First boot and hardware tests remain open.

- 2026-12-20 · Built local m81 (desktop 0.105, core 0.49) through vx build. Plain builds, Escape, staged verification, checksum and kit dry run passed. PCM, effects, VMP4/5, held MIDI notes, repeat merging and all 30 phrase checks passed. Packaged 1× and 2× checks covered preset selection, note resizing, 32 steps, search, snapped drops, live editing, recovery and export. Isolated recording and overdub passed. Hardware listening and latency remain open.

- 2026-12-20 · Built local m80 through vx build. Plain builds, Escape, staged verification, checksum and kit dry run passed. PCM, RF64, effects, tempo, swing, FLAC, MIDI and VMP4 checks passed. Packaged 1× and 2× checks covered editing, playback, simulated MIDI, loop addition, save, recovery and V-Music. Isolated recording, overdub and compressed audio imports passed. A different app identity was denied MIDI input. Hardware input and listening remain open.

- 2026-12-20 · Built local m79 (desktop 0.103) through vx build. Plain builds, Escape, staged package verification, kit checksum and dry run passed. PCM, RF64, effects, instrument and mixed project round trips passed. Packaged preview, export, EQ, arrangement, Add and pointer cut passed at 1× and 2×. Isolated microphone and overdub checks passed. Hardware playback and recording remain open.

- 2026-12-20 · Installed local m78 as generation 112 with m77 (111) as fallback. Kit checksum and staged package verification passed. All 52 staged payload files and symlinks matched the installed generation, including release metadata. Hardware playback awaits restart.

- 2026-12-20 · Built local m78 through vx build. Plain builds, Escape, staged verification, kit dry run, PCM, RF64, timing, eight EQ bands, arrangement and both project formats passed. Packaged preview, EQ export and song round trips passed at 1× and 2×. Isolated mic and overdub checks passed. Hardware listening remains open.

- 2026-12-19 · Installed local m77 as generation 111 with m75 (110) as fallback. Kit checksum and staged package verification passed. All 234 staged payload files and symlinks matched the installed generation, including release metadata. The old V-Editor launcher and binary are absent. Hardware playback and recording await restart.

- 2026-12-19 · Built local m77 with vx build. Plain builds, Escape, staged verification, kit dry run, PCM, RF64, timing, effects and arrangement tests passed. Packaged preview, export and portable project round trips passed at 1× and 2×. Private vaudio tests covered synthetic mic input, blocked mix capture, backing playback and switch-off during overdub. No system installation or hardware recording test.

- 2026-12-19 · Built local m76 with vx build. V-Media adds a single waveform and whole-track processing. Plain builds, Escape checks, staged verification and kit dry run passed. RF64, 18 PCM cases, timing, gain, balance and fade tests passed. Packaged preview and WAV export matched at 1× and 2× for cuts and double speed. No system installation or hardware listening test.

- 2026-12-19 · Documented the V-Media direction and proposed audio editing workflow after reviewing GarageBand and FL Studio. Documentation only, no kit or runtime tests.

- 2026-12-19 · Built local m75 with vx build. Staged package verification, kit dry run and plain builds passed. Headless V-Music checks covered WAV, FLAC, MP3, Opus, playlists, automatic advance, ratings, filtering, persistence and seek. The isolated vaudio pause and resume check preserved all 96,000 stereo 32-bit frames. No system installation or hardware playback check.

- 2026-12-19 · Built local m74 (desktop 0.98) with vx build. V-Editor passed 18 PCM edit and export comparisons and a sparse RF64 tail test. Packaged preview through isolated ALSA and WAV export passed in hh at 1× and 2×. Plain builds, escape checks, staged package verification and kit dry run passed. No live installation or hardware test.

- 2026-12-19 · Built and installed local m73 (core 0.47, desktop 0.97, Spotify release 8) with vx build. Generation 109 is ready, with 108 as fallback. The USB audio and storage boot file built with all requested kernel options, kit dry run passed, and the installed EFI and its predecessor backup matched the verified files. Package verification and nine installed file comparisons passed. The kit is specific to the local boot disk.
- 2026-12-19 · The isolated m72 Spotify adapter inserted 3,968 silent frames during a 120 ms scheduling stall. Packaged m73 played all 96,000 frames without gaps. Its 48 kHz 32-bit and ordinary 24-bit ALSA playback were bit-exact. The 44.1 kHz resampling and 96 kHz anti-alias tests, playback ABI, pause, resume, flush, volume, output packing and partial-write tests passed. Legacy monitor and microphone capture, 24/32-bit WAV, visible and minimized recorder, and 200 vpower checks passed. Files operations (85 checks), existing drag (8), box (9) and simulated drive-to-drive drag passed. Live Spotify, USB audio and storage hardware checks await restart.

- 2026-12-19 · Installed local m72 as generation 108 for the next restart with m71 (107) as fallback. Package verification passed. Installed Spotify binary, launcher, app entry, playback adapter and release metadata matched the tested files. Signed-in playback remains open.

- 2026-12-19 · Built local m72 (Spotify release 7) with vx build. The 44.1 kHz prebuffer test failed on m71 at 88,192 of 88,200 bytes and passed with the packaged m72 adapter through an isolated vaudio mixer. Package verification, release metadata comparison, launcher and link checks, resampling, pause, resume, flush, volume, queue wrap and kit dry run passed. No system installation or signed-in m72 test.

- 2026-12-19 · Installed local m71 as generation 107 for the next restart with m70 (106) as fallback. Package verification passed. The installed Spotify binary, launcher, app entry, playback adapter, vcomp and release metadata matched the tested files. Signed-in playback remains open.

- 2026-12-19 · Built local m71 with vx build (desktop 0.96, Spotify release 6). Package checks, kit dry run, headless button and Escape checks passed. The isolated mixer received 48 kHz S16 and converted 44.1 kHz float samples through the packaged adapter. Pause, resume, volume, flush and queue wrap passed. The client opened at 2× with a fresh profile and did not request libpulse during startup. Signed-in playback remains unverified.

- 2026-12-19 · Built and installed local m70 (desktop 0.95, Spotify release 4). The scaled shared-memory test updated 20,000 of 80,000 pixels before the fix and all 80,000 after it. At 2× in hh, Spotify showed the login button and QR panel and opened Chromium. DMA-BUF damage, escape, package checks, kit dry run and installed file comparisons passed. Account sign-in and playback remain open.

- 2026-12-19 · Built m69 with vx build, published the kit and verified its download. Installed generation 105 with 104 as fallback. Package verification, dependency and link routing checks, kit dry run and installed file comparisons passed. Spotify testing 1.3.12 rendered the sign-in screen in hh. Stable 1.3.4 stalled during startup. Account sign-in and playback remain unverified.

- 2026-12-19 · Built local m68 with vx build and installed generation 104 with 103 as fallback. Kit dry run and release metadata comparison passed. The staged Chromium launcher created a Widevine AAC MediaKeySession with the locally installed module in an isolated profile.
- 2026-12-19 · Installed local m67 as system version 103 for the next restart, with m66 (102) as fallback. Verified the release metadata and compared the installed vsnip and vcomp with the tested package.

- 2026-12-19 · Local m67 built with vx build, dry run passed. Reproduced the minimized recorder freeze in hh. Packaged recorder passed visible and minimized WAV checks, including bit-exact ALSA playback, idle suspension, silence and forced overrun warnings. run-mon, snip-layout, snip-writer and escape passed. No installation or live browser test.

- 2026-12-19 · Installed local m66 as system version 102 for the next start, with 101 (m65) as fallback. The kit built natively with vx build. The installed vsnip is byte-identical to the tested package. Screen recording on hardware waits for the restart. Public kit remains m64.

- 2026-12-19 · Snipping became Screen Recorder with Record screen and Audio Recorder pages. The id stays `snipping`. Encoder level is capped at 5.2 for iHD (6.0 gave corrupt P pictures). Headers still declare 6.0. QP 20, variable frame timing. Local kit m66 (core 0.46, desktop 0.93) built with vx build. Dry run, tests/recorder (GPU encode to 2880x1800 at 120 Hz, MP4, FLAC), run-mon, recorder-audio, snip-layout, snip-writer and escape passed with the packaged binaries. The compositor's recording path is untested on hardware.

- 2026-12-19 · Mistral bbdfab9 added scoped selectors, element clicks and an isolated verification worker. The live anchor script completed. Replay reached worker setTimeout. Both builds, browser suite, four fuzz runs and isolated HTTPS checks at both scales passed. No live result or new kit.

- 2026-12-19 · Mistral 4409693 added Uint8Array subarray and slice plus page-requested intervals that pause while hidden. Both builds, full suite, JS VM fuzzing and isolated HTTPS checks at both scales passed. The live frame error at line 732 reproduced in memory. No new kit.

- 2026-12-19 · Mistral development added dynamic verification scripts. Both builds, the browser suite, JavaScript and URL fuzzing, and isolated HTTPS tests including cancellation at both scales passed. Integrity checks, embedded verification frames and live results remain open. No new kit.

- 2026-12-19 · Reproduced Google HTTP 429 after restarting into m65. Mistral development added static external scripts and scoped manual verification scripts. Both builds, full browser suite, fuzz checks and isolated HTTPS verification window tests at both scales passed. Dynamic scripts and interactive frames remain open. No new kit.
- 2026-12-19 · Installed and verified local m65 for the next start with m64 as fallback. Native kit builds, dry run, browser suite and packaged startup, script, result-click, Settings and form tests passed. Google returned a reCAPTCHA page. Public kit remains m64.
- 2026-12-19 · Mistral development builds passed local result-click and sandbox checks. A local link opened the live Example Domain page. Google redirected a live Search retry to verification. No live results or kit. Routine testing is preapproved in both projects.
- 2026-12-19 · The separate Mistral project passed local window checks for opt-in scripts, document events, link navigation and permission revocation across tabs. Live Google Search still returned a retry page. No kit. Voidix m64 remains on Mistral 0.6.
- 2026-12-18 · Consolidated design decisions, test gaps and release notes for public review. Removed personal records and historical downloads. Documentation and source checks only, no kit.
