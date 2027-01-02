# Desktop development on Voidix

Run from the repository root on a prepared Voidix system. The first command checks installed prerequisites. The plain build uses system libraries and writes to `~/vwork/plain`.

```sh
sh tools/voidix/check.sh
sh tools/voidix/bd.sh plain
sh tools/voidix/bhh.sh plain
B=$HOME/vwork/plain sh tests/vcomp-headless/escape.sh
sh tools/voidix/bd.sh plain
```

`sh tools/voidix/bd.sh trap` makes a second, stricter build that ends an app at the first undefined step in C, such as an overflow or a wrong shift. Use it for tests with random or damaged input.

The headless compositor reuses desktop objects. Rebuild the desktop after testing. Some tests also accept `HH` and `VA` for custom binary paths.

`hh` replaces the GPU with a stand-in, so it cannot show blur, shadows or transparency. `hg` is the same compositor with the real drawing code on the computer's GPU, still without a display. After a change to drawing or to what is repainted, run:

```sh
sh tools/voidix/bhg.sh plain
B=$HOME/vwork/plain sh tests/vcomp-headless/real-gpu.sh
```

## Release checks

1. Update package versions and source archives together. Keep the core Makefile version aligned with its recipe. Record user-visible changes in [the changelog](../../CHANGELOG.md).
2. Build a kit with `sh kit/make-kit.sh NAME "RECIPE..." "NOTE"`. Include the generated release metadata.
   `sh tools/voidix/stage-kit.sh` does steps 2 to 4 in one go and unpacks the packages into a private root for the tests. It installs nothing.
3. Compile the packaged sources through the kit’s `build-set.sh` with real `vx build` isolation. Run the relevant tests against the packaged binaries.
4. Run `sh kit/dry-run.sh kit-out/build-kit-NAME.tar` and check for `ROUND OK`. For EFI kits set `ESP` to a disposable fixture containing the previous boot file.
5. Review the contents for local data before publishing. Check the downloaded archive against SHA256SUMS and verify the remote branch tip.

Boot file builds require local `UUID` and `ESP` values matching the target LUKS and FAT volumes. Never publish a device-specific EFI image.

The legacy `install/ssd-install.sh` requires `DISK`, `LUKS_UUID`, `ESP_ID` (eight hex digits), `STICK_UUID` and `BOOT_SHA256`. It assumes an Arch btrfs partition at partition 2. Check the target layout and use an independently verified boot image digest. The general installer is unfinished.

## V-Music

For m89, build FFmpeg, LAME, Signalsmith Linear and TagLib before the
desktop. The offline m88 control also needs Signalsmith Stretch. For a plain build with those dependencies staged under a
temporary prefix, export AUDIO_DEPS pointing to its usr directory and
include its lib directory in LD_LIBRARY_PATH. The V-Media tests below
link the shared C++ stretch object from the plain build.

The desktop needs FFmpeg 8.1.2 release 3 from m75 for local audio. On an older system, build
the kit's ffmpeg recipe first and stage its package in an isolated directory. For a plain build
with the staged prefix in `F` (the stage's usr directory), use the following environment.

```sh
export MUSIC_CFLAGS="-I$F/include"
export MUSIC_LDFLAGS="-L$F/lib -Wl,-rpath-link,$F/lib"
export LD_LIBRARY_PATH="$F/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
```

Run these checks from the project root after building hh. Set APP to a staged vmusic binary
to test a packaged player. The format tests generate fixtures with Python and libFLAC.
The mixer check builds an isolated vaudio and ALSA plugin and writes to a temporary file.

```sh
export B=$HOME/vwork/plain
c++ -std=c++17 -O2 -Idesktop/vapps tests/voidengine-stream.cpp "$B/desktop/vapps/stretch.o" -o "$B/voidengine-stream"
"$B/voidengine-stream"
python3 tests/vcomp-headless/vmusic.py
HH_SCALE=2 python3 tests/vcomp-headless/vmusic.py
python3 tests/vcomp-headless/vmusic-library.py
HH_SCALE=2 python3 tests/vcomp-headless/vmusic-library.py
bash tests/vcomp-headless/vmusic-all.sh             # all of V-Music at once, a minute, with random input (vmusic-random.py)
python3 tests/vcomp-headless/vmusic-albums.py      # albums of one's own, play buttons; a name after it runs only that part
python3 tests/vcomp-headless/vmusic-listening.py   # history, shutdown, crossfade, the room's end, Even volume
sh tests/audio/eq.sh && sh tests/audio/eq.sh music
sh tests/vcomp-headless/vmusic-mixer.sh
sh tests/vcomp-headless/vmusic-level.sh
sh tests/audio/rate.sh
cc -O2 -Idesktop/vapps tests/music-vinyl.c -lm -o /tmp/music-vinyl-check
/tmp/music-vinyl-check
(D=$(mktemp -d) && cd "$B/desktop" && cc -Ivapps ../tests/music_project.c vapps/{music_project,music_audio,arrange,project,editwav,mediafx,stretch}.o \
  -lasound -lavfilter -lavformat -lavcodec -lswresample -lavutil -lstdc++ -lm -o "$D/song" && cd "$D" && ./song)
python3 tests/vcomp-headless/file-once.py          # needs root: Files and the app run as two users
python3 tests/vcomp-headless/vmusic-vinyl.py
HH_SCALE=2 python3 tests/vcomp-headless/vmusic-vinyl.py
```

## V-Media

Use FFmpeg 8.1.2 release 4 from m76 for timing changes. On m75, stage the new
FFmpeg package first and set F to its usr directory. Set LD_LIBRARY_PATH to
"$F/lib" and EXTRA_LDFLAGS to "-L$F/lib -Wl,-rpath-link,$F/lib" for plain
builds and tests. Set APP to the staged vmedia executable for package checks.

After building the desktop and hh, run the following from the repository root.

```sh
T=$(mktemp -d)
export B=${B:-$HOME/vwork/plain}
cc -Idesktop/vapps tests/vmedia.c desktop/vapps/editwav.c -o "$T/pcm"
cc -Idesktop/vapps tests/mediafx.c desktop/vapps/mediafx.c desktop/vapps/editwav.c \
  "$B/desktop/vapps/stretch.o" $EXTRA_LDFLAGS -lstdc++ -lavfilter -lavutil -lm -o "$T/fx"
"$T/pcm" && "$T/fx"
for scale in 1 2; do
  HH_SCALE=$scale sh tests/vcomp-headless/vmedia.sh
  HH_SCALE=$scale FX=1 sh tests/vcomp-headless/vmedia.sh
  HH_SCALE=$scale FX=eq sh tests/vcomp-headless/vmedia.sh
  HH_SCALE=$scale FX=voidengine sh tests/vcomp-headless/vmedia.sh
done
```

After a change to vkit, vwin or an app's drawing, compare every picture with one drawn whole. After making vkit's drawing, the
text or the terminal's grid faster, compare them with the commit before:

```sh
sh tests/vcomp-headless/page.sh
sh tests/same/run.sh origin/main
sh tests/terminal/paste.sh
```

For m77, add the arrangement, project and input checks. Set VA to the staged
vaudio executable to exercise the packaged microphone policy. The recording
tests run a private vaudio with a generated capture source and output sink.
The overdub case changes its private microphone switch during a take.

```sh
cc -Idesktop/vapps tests/arrange.c desktop/vapps/arrange.c desktop/vapps/project.c \
  desktop/vapps/editwav.c -lm -o "$T/arrange"
"$T/arrange"
sh tests/vcomp-headless/vmedia-song.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-song.sh
sh tests/vcomp-headless/vmedia-tracks.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-tracks.sh
sh tests/vcomp-headless/vmedia-clips.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-clips.sh
sh tests/vcomp-headless/vmedia-rows.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-rows.sh
sh tests/vcomp-headless/vmedia-pinch.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-pinch.sh
cc -Idesktop/vcomp tests/vcomp-headless/pinch-input.c -linput -o "$T/pinch-input"
"$T/pinch-input"
sh tests/vcomp-headless/vmedia-record.sh
OVERDUB=1 sh tests/vcomp-headless/vmedia-record.sh
```

For m80 and m81, check the studio formats and live controls as well. The live test passes
a read-only pipe over a private socket to simulate a keyboard. It uses a null
audio output and a temporary Downloads directory.

```sh
cc -Idesktop/vapps -Icore tests/studio_io.c desktop/vapps/arrange.c \
  desktop/vapps/project.c desktop/vapps/editwav.c desktop/vapps/mediafx.c \
  desktop/vapps/studio_io.c desktop/vapps/rec_flac.c desktop/vapps/music_audio.c \
  "$B/desktop/vapps/stretch.o" $EXTRA_LDFLAGS -lstdc++ -lm -lavfilter -lavformat -lavcodec -lswresample -lavutil -lasound -o "$T/studio"
"$T/studio"
sh tests/vcomp-headless/vmedia-live.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-live.sh
sh tests/vcomp-headless/vmedia-editor.sh
HH_SCALE=2 sh tests/vcomp-headless/vmedia-editor.sh
```

### Local V-Media library

On x86-64 Voidix run `sh tools/voidix/sounds/build.sh` to download verified
sources, compile the renderer and create a personal library in
`~/vwork/vmedia-sounds`. Allow several GB for the temporary build. Set
`VMEDIA_LIBRARY` to use another directory for building, testing or playback.
No plug-in is loaded by the desktop app. The offline CLAP host loads the
pinned Surge XT build only. The resulting mono 24 kHz multisamples capture
four seconds per key at one velocity, spaced five semitones apart. Drum kits
contain six hits each. Higher and lower pitches use resampling. Projects save
bank IDs, so keep the same library available or bounce and export audio.

Run `sh tests/vcomp-headless/vmedia-bank.sh` after building the optional library.
For the other tests leave VMEDIA_LIBRARY unset. Run vmedia-dock.sh and
vmedia-phrase.sh alongside vmedia-editor.sh at both scales. Run
`sh tests/vcomp-headless/vmedia-recovery.sh` separately. It interrupts its
temporary editor after the actual one-minute deadline.

For the optional MP3 encoder and offline effects, run the following before
building V-Media. These scripts check the downloads and stage files under
`~/vwork/plain/audio`. The Airwindows release asset may rotate. A missing
asset requires a reviewed URL and checksum update.

```sh
sh tools/voidix/sounds/lame.sh
sh tools/voidix/sounds/effects.sh
sh tools/voidix/bd.sh plain
sh tools/voidix/bhh.sh plain
for scale in 1 2; do
    for test in rack audio-loop export print; do
        HH_SCALE=$scale sh "tests/vcomp-headless/vmedia-$test.sh" || exit 1
    done
done
```

The export test requires LAME. The print test requires the separate CLAP
helper and both plug-ins. See [manual checks](../../docs/vmedia-checks.md).

### Installed V-Media audio

The m83 desktop recipe uses LAME 3.100 from the kit build root. Building the
public kit requires HTTPS access on the first build or the verified source in
the vx cache. On m81 or m82 the kit round is `lame voidix-desktop` followed
by the generated voidix-release package. The build root needs the standard
`recipes/build-base` and FFmpeg 8.1.2 release 4.

The optional vmedia-local package is built privately after the library and
effects steps above. It installs the bank under `/usr/share/vmedia-sounds`
and the helper and plug-ins under `/usr/lib/vmedia`. The app discovers both
relative to its executable through the sandbox's read-only /usr mount.
A desktop update retains this package. Keep the private recipe and .vx file
outside public kit directories.

For a prepared kit work tree with KIT, TOOLS, CACHE and WORK set as for
build-set.sh, run from the repository root. Use a fresh work directory and
a cache accessible to the vx build sandbox. Allow several GB of free space.

```sh
private=$(mktemp -d /var/tmp/vmedia-package.XXXXXX)
cp recipes/build-base "$private/"
WORK=$HOME/vwork sh tools/voidix/sounds/package.sh "$private/vmedia-local"
vx build "$private/vmedia-local" --cache "$CACHE" --work "$WORK" \
  --repo "$KIT/out:$TOOLS:$KIT/repo" --flags "$KIT/devices/galaxybook5pro/build.conf" \
  --out "$private"
```

Stage the private package with the three kit packages and check `vx verify`.
Use `APP=$stage/usr/bin/vmedia SYSTEM_BANK=$stage/usr/share/vmedia-sounds`
for vmedia-bank.sh to check automatic discovery. Run vmedia-print.sh and
vmedia-export.sh against that executable. Include the verified private .vx
in the same approved install transaction as the kit packages.

### The Apps app in a kit

Since desktop 0.120 the apps are not in `voidix-desktop` any more. `voidix-apps` has them packed, with the catalogue
from `store/`, and `kit/apps-step.sh` puts them into `/var/apps` when the kit is installed. A kit with
`voidix-desktop` therefore needs these recipes, in this order:

    voidix-core mistral voidix-desktop voidix-apps

- `ffmpeg lame signalsmith-linear taglib` belong in the list as before, so that the build finds their packages.
- `desktop/Makefile`, `recipes/voidix-desktop/info` and `recipes/voidix-apps/info` carry the same version.
- `make-kit.sh` puts `kit/apps-step.sh` into the kit and `next.sh` runs it after `vx install`. When a kit is installed by hand with
  `vx install`, run it by hand as well: `gen=N; . kit/apps-step.sh`, with N the new generation. Without it the new system has only
  Files, Settings, Terminal, Activity and Apps, until the others are installed in Apps.
- It takes over Chromium, Spotify, Unity and Blender from this computer and removes the packages `mistral`, `chromium`, `spotify` and
  `unity-launcher` from the new generation. Other local packages (`siups`, `homelab-launcher`, `vmedia-local`) stay packages.
- `stage-kit.sh` unpacks the apps into `apps/` of its folder. An app that looks for files next to itself has to find them from
  `/var/apps/ID` too: `sh tests/store/moved-vmedia.sh STAGING-FOLDER` checks it for V-Media's sound bank and Print FX.
- 32-bit games need a boot file made from the current `kernel/base.config`, as in m97 and later.
- After the kit is approved and published: `sh kit/publish-apps.sh /usr/share/voidix/store "MESSAGE"`. Until then Apps installs
  Voidix's own apps from the kit's copies and finds no newer catalogue.

Checks: `bash tests/store/check.sh` and `bash tests/store/window.sh` (B is the build folder), `tests/vinit/launch-tests.py` and `tests/sandbox/pid-file.sh`.

### Mustang Micro monitoring

Use the packaged mixer, plug-in, ALSA config and editor from m84 or later. The test below uses private sockets and synthetic audio. Run again
with HH_SCALE=2. The [hardware checks](../../docs/vmedia-checks.md#live-guitar-in-m85)
need the actual amp.

```sh
cc -O2 -Idesktop/vapps tests/guitar.c -lm -o "$T/guitar"
"$T/guitar"
APP=$stage/usr/bin/vmedia VA=$stage/usr/bin/vaudio \
VA_PLUGIN=$stage/usr/lib/alsa-lib/libasound_module_pcm_voidix.so \
VA_CONFIG=$stage/usr/etc/asound.conf GUITAR=1 sh tests/vcomp-headless/vmedia-record.sh
```

For m85, use the m84 core with the m85 desktop. Check the installed bank's
two guitar patches at four rates. Set PICKED=1 alongside GUITAR=1 above
and pass VMEDIA_LIBRARY=/usr/share/vmedia-sounds for the sampled monitor test.

```sh
cc -O2 -Idesktop/vapps tests/guitar-tracking.c -lm -o "$T/track"
cc -O2 -Idesktop/vapps tests/guitar-pick.c -lm -o "$T/pick"
for id in 151924680 28949438; do
    "$T/track" "/usr/share/vmedia-sounds/$(printf %07x 51846482).pcm" \
        "/usr/share/vmedia-sounds/$(printf %07x "$id").pcm" || exit 1
    "$T/pick" "/usr/share/vmedia-sounds/$(printf %07x "$id").pcm" || exit 1
done
```
