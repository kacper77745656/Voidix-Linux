# Third-party components

This inventory documents source origins, licenses and the original dependency review. Version and replacement estimates are historical. Check [recipes](recipes/) for current package metadata, including Chromium and Mistral.

How to read the "Replace?" column (one person's rough effort, not a promise):
- **small**: days. **medium**: weeks. **large**: months. **not realistic**: years of work or needs a company's knowledge.
- **keep**: replacing it would make Voidix worse (crypto, standards apps must speak, vendor firmware).
- "only for X" means the package is there just because X needs it, so it goes away if X goes away or changes.

Where a package runs: **system** (every boot), **desktop**, **browser** (only for LibreWolf), **build** (only on the build
root when packages are built; not needed to use Voidix), **tool** (a command for the user or for checks).

## Spotify desktop client

The m69 recipe downloads Spotify’s proprietary Linux amd64 client from [Spotify’s testing repository](https://repository.spotify.com/dists/testing/non-free/binary-amd64/Packages). The recipe pins the version and SHA-256. The executable, bundled Chromium Embedded Framework, app icon and other vendor resources stay in the downloaded package and local build output. See [Spotify’s terms](https://www.spotify.com/legal/end-user-agreement/) and the bundled `Apps/native-licenses.html` for third-party notices. The kit contains only the recipe and Voidix integration.

## What the Apps app downloads

Nothing here is part of a kit. Apps downloads it from its maker when the user installs the app, and checks it against the checksum in `store/ID/info` or in the maker's own list. Mojang publishes no checksum for the Minecraft launcher, which is protected by HTTPS alone. The makers' licences apply.

| App | Downloaded from | Licence |
|---|---|---|
| Steam | Valve (`client-update.steamstatic.com`, `repo.steampowered.com`) | proprietary |
| Minecraft launcher | Mojang (`launcher.mojang.com`) | proprietary |
| CurseForge | Overwolf (`curseforge.overwolf.com`) | proprietary |
| Unity editor and Hub | Unity Technologies | proprietary |
| VSCodium, .NET SDK and two C# extensions (with Unity) | GitHub, Microsoft, Open VSX | MIT |
| Blender | Blender Foundation | GPL-3.0-or-later |
| Chromium, Spotify | as in their recipes | BSD-3-Clause and others, proprietary |
| D-Bus, PulseAudio and the libraries they need (with Steam), a few libraries for Unity and Blender | Arch Linux's package archive, pinned | LGPL, MIT, BSD and others, in the packages |
| 32-bit libraries and graphics drivers for Steam's games: glibc, GCC's libraries, Mesa, LLVM, the X11, Wayland and Vulkan libraries and what they need | Arch Linux's package archive, pinned | LGPL, GPL with the runtime exception, MIT, Apache 2.0 with the LLVM exception and others, in the packages |

## Optional local browser components

Chromium can load Google Widevine CDM (proprietary, tested with Linux x64 4.10.3112.0) for protected playback. The module is installed separately from the kit. The local download from Google was checked against the SHA-512 in [Mozilla’s Widevine manifest](https://github.com/mozilla-firefox/firefox/blob/main/toolkit/content/gmp-sources/widevinecdm.json).

## 1. Files from elsewhere inside our own repository

| What | Where | Used for | Licence | Replace? |
|---|---|---|---|---|
| Spleen 16x32 bitmap font (Frederic Cambus) | `core/lib/font_spleen16x32.c`, `LICENSE.spleen` | Text of the password screen, the rescue terminal (vterm) and the bitmap text the compositor draws itself (vcomp/draw.c, also linked into vshell) | BSD-2-Clause | small: draw our own 16x32 font (ASCII + the UK symbols) |
| xdg-shell, xdg-decoration, linux-dmabuf, viewporter, pointer-gestures protocol files (wayland-protocols 1.49, copied unchanged) | `desktop/protocol/*.xml` with their licence files | The way every normal app talks to vcomp (windows, title bars, GPU buffers, scaled pictures, pinching) | MIT | keep: apps (GTK, Firefox, Mesa) speak exactly these; changing them breaks the apps |
| relative-pointer and pointer-constraints protocol files (wayland-protocols 1.49, copied unchanged; added 2026-12-25) | `desktop/protocol/*.xml` + licence files | How games take the mouse, also through Xwayland | MIT | keep: Xwayland and SDL speak exactly these |
| xwayland-shell-v1 protocol file (wayland-protocols 1.49, staging, copied unchanged; added 2026-11-12) | `desktop/protocol/xwayland-shell-v1.xml` + licence file | How Xwayland tells vcomp which of its Wayland surfaces shows which X11 window | MIT | keep: Xwayland speaks exactly this |
| UK keyboard map text (made by xkbcommon from xkeyboard-config) | `desktop/vcomp/keymap_gb.c` | The keyboard map vcomp sends to every app | MIT (xkeyboard-config data) | small: write a shorter UK keymap by hand (it is a text format) |
| MAX98390 speaker amplifier driver parts and speaker tuning tables (Kevin Cuperus' thesofproject/linux pull request #5616 and samsung-galaxy-book-linux-fixes) | `kernel/patches/0002-...patch` | All four speakers play (Linux 7.2 has no driver for them) | GPL-2.0 | the driver code: medium (already partly rewritten); the tuning tables: keep (speaker calibration data from the vendor) |
| Wayland C code generated by wayland-scanner | made at build time from the XML files | Glue between our programs and libwayland | MIT | goes with libwayland (section 4) |

## 2. Kernel and firmware

| What | Version | Used for | Licence | Replace? |
|---|---|---|---|---|
| Linux | 7.2.10 | The kernel: hardware drivers, memory, processes, file systems, network, sound, GPU | GPL-2.0 | not realistic |
| Terminus font inside Linux | (with the kernel) | Text of the kernel's crash screen (DRM panic) | GPL-2.0 / OFL | keep (only seen when the kernel crashes) |
| Intel GPU firmware: GuC, HuC, GSC, display DMC (linux-firmware) | as fetched 2026-10-16 | The GPU's scheduler, video and display power firmware | Intel redistributable | not possible (signed by Intel) |
| Intel Wi-Fi firmware iwlwifi-bz-b0-fm-c0-c102 (linux-firmware) | as fetched | The Wi-Fi card's own program | Intel redistributable | not possible (signed) |
| wireless-regdb (regulatory.db + signature) | as fetched | Which Wi-Fi channels and power are legal in the UK | ISC | small, but keep: the kernel checks its signature |
| Firmware of all PCs (linux-firmware, only on the installer stick; an installed PC keeps the files its kernel loaded) | 20261224 | Graphics, Wi-Fi, Bluetooth, sound and network cards need their makers' programs | each maker's redistributable licence, kept beside the files | not possible (signed by the makers) |
| AMD and Intel processor updates (linux-firmware, Intel microcode; on the stick) | 20261224, 20261110 | Fixes for the processor, loaded by the kernel at the start | redistributable | not possible (signed) |
| Intel CPU microcode 06-bd-01 | as fetched | CPU bug and security fixes, loaded at boot | Intel redistributable | not possible (signed) |
| Sound Open Firmware (sof-bin, Intel-signed build) + topology + DRC library | 2026.09.2 | The audio DSP's program and the microphones' signal chain | BSD-3-Clause + Intel licence | not possible (the laptop only runs Intel-signed DSP code) |

## 3. Toolchain and the base system (every Voidix install has these)

| Package | Version | Used for | Licence | Replace? |
|---|---|---|---|---|
| glibc | 2.44 | The C library every program uses (and the en_GB.UTF-8 locale) | LGPL-2.1+ | not realistic (musl would be smaller, but is not ours either) |
| gcc (with libgcc, libstdc++) | 16.2.0 | Compiler; libgcc/libstdc++ are needed at run time by C++ programs (Mesa, LLVM, LibreWolf) | GPL-3.0+ (runtime exception) | not realistic |
| binutils | 2.47 | Assembler, linker, strip | GPL-3.0+ | not realistic |
| linux-headers | 7.2.10 | Kernel interface headers for building | GPL-2.0 (syscall note) | comes from Linux |
| bash | 5.3 | `/bin/sh` and the root shell in vterm; every build script | GPL-3.0+ | large (a small POSIX shell of our own would do for scripts) |
| coreutils | 9.12 | ls, cp, mv, cat... for the user and for build scripts | GPL-3.0+ | large in total (many small tools; each is small) |
| findutils, grep, sed, gawk, diffutils, patch | see recipes | Text and file tools; builds need them | GPL-3.0+ | medium each; gawk also pulls in gmp and mpfr |
| gmp, mpfr | 6.3.0, 4.2.2 | Big-number maths for gawk (and coreutils' factor); GCC uses them when compiling | LGPL-3.0+ | goes away with gawk/coreutils |
| tar, gzip, xz, bzip2 | see recipes | Unpacking sources and kits | GPL / Public domain / bzip2 licence | medium (unpacking only would be smaller) |
| zstd | 1.5.7 | vx's package format (library), the zstd command | BSD-3-Clause / GPL-2.0 | large (the format is complex); keep the library for now |
| zlib | 1.3.2 | Mesa, many libraries; not in our programs since 2026-12-06 (our own `desktop/vkit/vk_z.c` for PNG and zip) | Zlib | done for our programs; the library stays for Mesa and others |
| ncurses, readline | 6.6, 8.3 | Terminal handling for nano, bash, top | MIT-like / GPL-3.0+ | go with nano/bash/procps |
| util-linux | 2.42 | mount, lsblk, fdisk, blkid and friends (tools for the user) | GPL-2.0+ and others | medium (vinit already mounts by itself) |
| e2fsprogs | 1.47.4 | mkfs.ext4, e2fsck (checking the disk) | GPL-2.0 | not realistic for fsck (keep) |
| dosfstools | 4.2 | mkfs.fat / fsck.fat for the boot partition | GPL-3.0+ | small |
| kmod | 34.4 | On the installer stick only: loads the drivers a PC's parts ask for. An installed Voidix has its drivers inside the kernel and no kmod | GPL-2.0+ / LGPL-2.1+ | small |
| hwdata (names of PCI and USB parts) | as fetched 2026-12-25 | On the installer stick only: the names on the "Your PC" page | GPL-2.0+ or XFree86 | not possible (a list of names) |
| procps-ng | 4.0.7 | ps, top, free | GPL-2.0+ / LGPL | small |
| nano | 9.2 | Text editor in the rescue terminal | GPL-3.0+ | medium |
| file | 5.48 | The `file` command; libmagic for util-linux | BSD-2-Clause | small (could also be dropped) |
| curl | 8.23.0 | HTTPS downloads (vx fetching sources on the build machine) | curl (MIT-like) | small-medium (vdns/vtime already do TLS with Mbed TLS) |
| ca-certificates | 2026.09.25 | The list of trusted certificate authorities (Mozilla's list via curl.se) | MPL-2.0 | keep (it is data everyone shares) |
| tzdata | 2026e | Time zones (Europe/London and the rest) | Public domain | small: ship only Europe/London |
| Mbed TLS (with TF-PSA-Crypto) | 4.2.0 | All of Voidix's own crypto: disk unlock (vunlock, vterm, vdiskpw), Wi-Fi (vwifi), DNS over TLS (vdns), secure time (vtime), vx's checksums | Apache-2.0 | keep (decided: we don't write our own crypto) |
| OpenSSL | 3.5.10 (LTS) | Python's `ssl` module only (pip, HTTPS from Python programs); Voidix's own programs keep Mbed TLS. Folder `/usr/lib/ssl`, its `cert.pem` links to the ca-certificates bundle (added 2026-12-07, kit m38) | Apache-2.0 | keep while Python needs it |
| Argon2 reference code | 20190702 | The disk password hash (LUKS2) in vunlock, vterm, vdiskpw | CC0 / Apache-2.0 | keep (crypto) |
| alsa-lib, alsa-ucm-conf | 1.2.16.1 | vaudio talks to the sound card through alsa-lib; UCM files say how the laptop's speakers and microphones are routed; apps load our plug-in through alsa-lib | LGPL-2.1+ / BSD-3-Clause | medium for vaudio (raw ALSA calls + our own routing for this one laptop); apps still need alsa-lib |
| alsa-utils | 1.2.16 | amixer, aplay, alsamixer... (checking sound) | GPL-2.0+ | small (tools only; could be dropped) |
| passt (pasta) | 2026.10.02 | Gives an app that is allowed the internet a network of its own: vapp makes a network namespace, pasta puts a tap card in it and makes the real connections for the app from the host side (so the app sees a made-up address and hardware address and cannot reach the host's 127.0.0.1). Added 2026-11-25 | GPL-2.0+ / BSD-3-Clause | medium (our own relay would also give per-app traffic counts and per-site rules; needs the TCP/UDP/DNS/ping relay written) |
| firmware-galaxybook5pro | 2026.10.16 | The firmware of section 2, packed for the installed system | see section 2 | see section 2 |

## 4. Libraries our own desktop programs use

| Package | Version | Used by | Licence | Replace? |
|---|---|---|---|---|
| FFmpeg (libavformat, libavcodec, libavutil, libswresample, libavfilter) | 8.1.2 release 5 | V-Media and V-Music share local timing filters. V-Music reads WAV, FLAC, MP3, Ogg Opus, Vorbis, AAC and M4A with AAC or ALAC. LibreWolf also uses FFmpeg for playback. | LGPL-2.1+ | large |
| libwayland (+ libffi, expat for the scanner) | 1.26.0 | vcomp (server), vshell and our apps (client); also every other app | MIT | medium for our own programs (the wire format is simple); other apps still bring their own use of it |
| FreeType | 2.15.0 | Not in our programs since 2026-12-06 (our own `desktop/vcomp/ttf.c` draws Inter); stays for GTK text (LibreWolf, section 5) | FTL / GPL-2.0 | done for our programs |
| HarfBuzz | 14.3.0 | Not in our programs since 2026-12-06 (`ttf.c` does Inter's kerning and contextual alternates); stays for GTK (section 5) | MIT | done for our programs |
| Inter font | 4.1 | The one typeface of the desktop | SIL OFL 1.1 | large (designing a typeface); keep |
| libinput, libevdev, mtdev, libudev-zero | 1.32.0, 1.14.0, 1.1.7, 1.0.3 | vcomp's keyboard, touchpad and touchscreen handling (gestures, clicks, tap) | MIT | medium: read evdev directly and do our own touchpad handling |
| Mesa (EGL, OpenGL ES, GBM, Intel iris and anv drivers) | 26.2.5 | vcomp draws the screen on the GPU; LibreWolf and GL apps draw through it | MIT | not realistic (GPU drivers) |
| libdrm, libpciaccess | 2.4.134, 0.19 | Needed by Mesa (vcomp itself uses raw kernel calls) | MIT | go with Mesa |
| vulkan-loader (+ Vulkan headers) | 1.4.363.0 | Lets programs use Mesa's Vulkan driver, also in X11 windows (added 2026-11-12; nothing uses it yet) | Apache-2.0 | small-medium, but there is no reason to |
| libxcb (with its composite, xfixes and res parts) | 1.17.0 | vcomp's X window manager talks to Xwayland with it (since 2026-11-12; also in section 5) | MIT | medium: the X protocol parts vcomp uses are few |

## 4b. X11 apps (desktop, since 2026-11-12; nothing runs until an X11 app starts)

| Package | Version | Used for | Licence | Replace? |
|---|---|---|---|---|
| Xwayland (26.1 release candidate) | 26.0.99.904 | The X server for apps whose .app file says x11 = yes; started by vinit on the first X11 connection, ended 10 s after the last | MIT-style (X.Org) | not realistic (an X server) |
| libxshmfence, libxcvt, libfontenc, libXfont2 (built-in fonts only), libxkbfile, xkbcomp | 1.3.3, 0.1.3, 1.1.9, 2.0.9, 1.2.0, 1.5.0 | What Xwayland needs: GPU fences, screen modes, its two built-in fonts, keyboard maps | MIT | only for Xwayland |
| libXxf86vm | 1.1.7 | Mesa's GLX (OpenGL for X11 apps) needs it | MIT | only for X11 apps |
| Mesa's X11 parts (GLX, the X11 platform of EGL and Vulkan) | 26.2.5 | OpenGL and Vulkan in X11 windows | MIT | with Mesa |

## 5. Only for LibreWolf (the browser and its toolkit)

| Package | Version | Used for | Licence | Replace? |
|---|---|---|---|---|
| LibreWolf (official prebuilt AppImage; the program files only, with Mozilla's own libraries such as libxul and NSS) | 159.0-1 | The web browser | MPL-2.0 | not realistic (a browser engine) |
| GTK 3 | 3.24.52 | The browser's window toolkit | LGPL-2.1+ | only for LibreWolf |
| GLib, pcre2 | 2.88.2, 10.49 | GTK's base library and its regular expressions | LGPL-2.1+ / BSD | only for LibreWolf |
| cairo, pixman, pango, fribidi, harfbuzz, fontconfig, freetype | see recipes | GTK's drawing and text | MIT / LGPL | only for LibreWolf (FreeType and HarfBuzz are also ours to use, section 4) |
| gdk-pixbuf, libpng | 2.44.8, 1.6.59 | Images in GTK | LGPL / libpng | only for LibreWolf |
| libepoxy | 1.5.10 | GTK's OpenGL loader | MIT | only for LibreWolf |
| at-spi2-core, libxml2, dbus (library only, no bus) | 2.62.1, 2.15.4, 1.16.2 | GTK links the accessibility library; it reads D-Bus descriptions with libxml2; no accessibility service or message bus runs | LGPL / MIT / AFL-GPL | only for LibreWolf |
| libxkbcommon, xkeyboard-config | 1.13.1, 2.48 | Keyboard maps inside GTK | MIT | only for LibreWolf |
| X11 client libraries: libX11, libxcb, libXau, libXdmcp, libXext, libXfixes, libXi, libXrandr, libXrender, libXcomposite, libXcursor, libXdamage | see recipes | Firefox and GTK link them even on Wayland (LibreWolf runs as a Wayland app); since 2026-11-12 also X11 apps and vcomp (libxcb) | MIT | only for LibreWolf and X11 apps |
| libva, intel-media-driver, gmmlib | 2.24.1, 26.3.5, 22.10.2 | Video decoding on the GPU (VP9, AV1, H.264) for LibreWolf and Chromium; since 2026-12-19 also Screen Recorder's H.264 encoding on the GPU (headers, MP4 and FLAC are our own code; OpenH264 and libFLAC only decode in its tests) | MIT / BSD | keep (the GPU vendor's encoder) |
| libva-utils (vainfo) | 2.23.0 | Checking that GPU video decoding works | MIT | tool only; could be dropped |

## 6. Only for building packages (not needed to use Voidix)

| Package | Version | Why it is there | Licence |
|---|---|---|---|
| rust 1.101.0, bindgen 0.73.2, cbindgen 0.29.4 (from the Arch archive, only to build Mesa for the installer stick) | see `install/recipes` | Mesa's drivers for newer NVIDIA cards are partly written in Rust | MIT or Apache-2.0 / BSD-3-Clause / MPL-2.0 |
| libelf (elfutils) | 0.193 | Read by Mesa's AMD drivers, and by the kernel build on the PC | LGPL-3.0+ or GPL-2.0+ |
| make, m4, pkgconf, bison, flex, gperf, nasm | see recipes | Build tools other projects' builds need | GPL / ISC / BSD |
| cmake, meson, ninja | 4.4.4, 1.12.1, 1.13.2 | Build systems of Mesa, LLVM, GTK and others (our own code builds with plain make) | BSD-3-Clause / Apache-2.0 |
| python (+ mako, markupsafe, packaging, pyyaml, pyparsing) | 3.15.0 (pyparsing 3.3.3) | Mesa's and GLib's build scripts, the Vulkan loader's code generator (needs pyparsing, added 2026-11-13); since kit m38 also built with OpenSSL so pip works | PSF / MIT / BSD |
| perl | 5.44.0 | Builds of other packages | GPL / Artistic |
| LLVM + Clang | 22.1.8 | Mesa compiles its GPU shader library with them | Apache-2.0 with LLVM exception |
| SPIRV-Headers, SPIRV-Tools (release candidate 2026.4~rc2), SPIRV-LLVM-Translator, glslang | see recipes | Mesa's shader tools | Apache-2.0 / MIT |
| wayland-protocols, xorgproto, xtrans, xcb-proto | see recipes | Protocol descriptions and headers other packages are built against | MIT |

None of these run on a finished Voidix unless someone builds packages there (the laptop does, with the kits).

## 7. Ours, but following someone else's standard

Written by us, so not in the lists above, but the rules come from elsewhere. Changing these would break compatibility,
so they stay as they are:
- **LUKS2** disk format (vunlock, vterm, vdiskpw, luks-tool), Argon2id, AES-XTS.
- **Wayland** wire protocol and xdg-shell / xdg-decoration / linux-dmabuf / viewporter / pointer-gestures / xwayland-shell (vcomp).
- **X11** window-manager conventions (ICCCM, EWMH: titles, closing, focus, states, moving) and the X clipboard (selections,
  TARGETS, INCR), in vcomp's X window manager.
- **WPA2/WPA3 (SAE)**, the 4-way handshake and nl80211 (vwifi); **DHCP** with the anonymity profile (vdhcp; IPv6 addresses are made by the kernel); **DNS over TLS** (vdns);
  **NTS** secure time with AES-SIV (vtime).
- **ALSA** plug-in interface (vaudio's plug-in), **evdev** and **DRM/KMS** kernel interfaces, **cgroup2**, **UEFI** boot (the
  kernel's EFI stub), **ELF** (vx reads library names), **PNG** (vkit), **ext4** (through the kernel).

## V-Media encoder and optional audio package

The offline builder in tools/voidix/sounds fetches checksummed upstream files.
Generated audio, binaries and downloaded sources remain local. Review the
individual terms before distributing any library or derivative samples.

- [FluidSynth 2.6.4](https://github.com/FluidSynth/fluidsynth) (LGPL) with [GCEM](https://github.com/kthohr/gcem) (Apache-2.0) renders [GeneralUser GS](https://github.com/mrbumpy409/GeneralUser-GS) under its own SoundFont licence.
- [sfizz 1.2.3](https://github.com/sfztools/sfizz) (BSD-2-Clause and bundled dependencies) renders four generated SFZ definitions.
- [CLAP 1.2.6](https://github.com/free-audio/clap) (MIT) supplies the host interface for [Surge XT 1.3.4](https://github.com/surge-synthesizer/releases-xt) (GPL-3.0). Factory patches and wavetables have their own credits and terms.
- [LAME 3.100](https://lame.sourceforge.io/) (LGPL) provides the MP3 encoder in voidix-desktop from m83. The lame recipe verifies the Debian source tarball and installs the static library, header and COPYING.
- [CHOW Tape Model 2.11.4](https://github.com/jatinchowdhury18/AnalogTapeModel) and [Airwindows Consolidated 5f121f3](https://github.com/baconpaul/airwin2rack) supply optional CLAP effects for offline rendering. See the upstream distributions for licences and bundled component notices.

## m88 audio tools

- VoidEngine used [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear) at 7bb1c8f3 for FFTs up to m106. The apps have their own since (`desktop/vapps/void_fft.h`); the offline lab still uses it. The offline m88 comparison uses [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) at 88061fd4. Both use the MIT licence.
- V-Music uses [TagLib 2.1.1](https://taglib.org/) for tags and cover art under MPL 1.1 or LGPL 2.1 or later.
