# The catalogue of the Apps app

One folder per app. `desktop/vapps/store*.c` (program `vstore`) reads it, installs, updates and removes.

An app that Apps installs is a folder `/var/apps/ID` with its description file `/var/apps/ID.app` beside it. Voidix finds it at once,
without a restart, and vapp shows it to the app read-only. The packages' apps in `/usr/share/apps` come first. What the user makes
stays in `~/.apps/ID`, or in the folder named by `place`, and is deleted only when the user asks for it.

Folders with a meaning of their own in `/var/apps/ID`: `etc/` is copied into the app's `/etc`, and `lib32/` is its `/usr/lib32`, which lets
it start 32-bit programs.

## Files of an app

| File | What it is |
|---|---|
| `info` | what Apps shows, and where the downloads are (below) |
| `app` | the description file, as in `desktop/apps/`, with `/var/apps/ID/...` as the command. `cpu = game` gives it all of the processor instead of half, except in Power Saver |
| `list` | optional script: prints more `source` lines once the first downloads are there (`$SRC`) |
| `build` | optional script: makes the app's folder `$DEST` out of the downloads `$SRC`; `$HERE` is this folder. Without it the one archive is unpacked |
| `fit` | optional script: like `build`, but only for the drivers of a graphics card that came later (`gpu` below); the installed app is in `/uses` |
| `newest` | optional script: prints the newest version from the page named by `check` (`$SRC/page`) |
| `adopt` | optional script: like `build`, for an app that is on this computer already, as a system package or a folder |

`common.sh` has helpers for the scripts. Exit code 9 means "needs a newer Voidix"; the last line printed is the reason.

## Keys of `info`

- `name`, `about` (one line), `text` and `note` (each line is a paragraph), `from`, `icon`, `group` (`games create internet voidix`)
- `version`, `download` and `size` in bytes, `check = URL`, `updates = itself` for an app that updates itself (its `version` then counts what Voidix adds: raise it when the recipe changes, and Apps offers an update)
- `gpu = intel amd nvidia`, with `source-intel`, `source-amd` and `source-nvidia`: files that an app needs only for the graphics cards of one
  maker (Steam's 32-bit Vulkan drivers). A computer downloads those for its own cards; the recipe gets the makers in `$GPU`, and the
  installed app has them in its `.store` file. When a card by another maker comes in, `vstore fit` (Apps, or `vupdate`) runs the recipe's
  script `fit` instead of `build`: it starts with a copy of the installed app in `/uses` and only adds the drivers.
- `source = URL CHECKSUM [FILE [BYTES]]`. The checksum is a SHA-256, `sha512:...`, `md5:...`, or `-`: no checksum, only HTTPS. That is for
  lists that `list` reads and for files that their maker replaces without a new name. `voidix:PATH` is Voidix's own download: from `/usr/share/voidix/store` when it is the right version, else from the
  `artifacts` branch
- `internet = yes`: may use the internet from the start. The user can change it in Settings, and that choice stays
- `background = yes`: may go on working while its window is hidden (Workshop). Set when it is installed; Settings, Apps changes it
- `uses = ID`: another app whose folder this one may read (Spotify opens Chromium to sign in)
- `place`, `keep`, `own`, `user`, `data`: for an app in its own folder in the home folder (Unity, Blender)
- `package`: the system package with the same app. `system = yes`: a part of Voidix, without Install and Remove

## Rules

- Downloads and scripts never run as root. They run as their own user in their own namespaces and only curl has the internet. Then root
  checks the new folder without following links, drops setuid bits and moves it into place.
- Every program that is downloaded has a checksum, in the catalogue or in a list from its maker fetched over HTTPS. The one exception
  is the Minecraft launcher: Mojang publishes one changing file without a checksum, so it is protected by HTTPS alone.
- Nothing stays running when an install is done, and nothing looks for updates by itself.

## Building and testing

`pack.sh` makes the catalogue archive and `finish.sh` adds Voidix's own apps; `recipes/voidix-apps` runs both. `sh tests/store/check.sh`
tests the program with a small server and a private root (`VSTORE_ROOT`, `VSTORE_BASE`). `kit/apps-step.sh` moves the apps of an older
system over, and `kit/publish-apps.sh` puts the downloads online for an approved kit.
