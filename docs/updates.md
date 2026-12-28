# Updates

Settings → System → Updates looks for a new Voidix when you open it and installs it with one button. In Terminal, `vupdate` does the same. Voidix never looks for updates by itself, and nothing of this keeps running.

| Command | What it does |
|---|---|
| `vupdate` | looks, shows what is new, asks, installs |
| `vupdate check` | only looks |
| `vupdate install` | looks and installs without a question |
| `vupdate undo` | the version from before starts at the next restart |

## What happens
1. The list of the newest release is downloaded and its signature is checked. A list that is older than the one seen before is refused.
2. The packages that are new for this computer are downloaded. A download that breaks off goes on where it stopped. Every file has to match its checksum in the signed list.
3. They are installed as a new system version beside the running one. It starts at the next restart. If it does not start twice, the one from before comes back by itself.
4. If the update has a new kernel, the computer builds it for its own hardware, with half of the processor and pauses when it gets hot. That takes about 10 to 30 minutes. The PC starts it once, on trial. When the desktop is there and every graphics and network card still has its driver, it becomes the normal one, and the one before stays in the PC's boot menu as "Voidix (previous kernel)". This takes about 25 seconds after the start. A click on Restart or Shut down before that is no failure: the next start tries the new kernel again. Otherwise the old one starts again the next time, and this kernel is not offered again; a power cut, the power button and switching off at the password screen count as a start that failed. When a new kernel does not start at all, switch the PC off and on.

## Made for your hardware
The kernel, the drivers and the firmware are always those of the one computer. Voidix's own programs come in a version for every kind of processor in `devices/generic/processors`: AMD Ryzen of every generation, Intel Core since the fourth. `vupdate` finds out which processor the computer has (the name that `gcc -march=native` gives) and takes the version for it; nobody has to say or choose anything. Only a processor that is not in that file gets the general programs, which run on every PC with AVX2. An update can also have versions for one maker's graphics cards (`gpu:amd`) or one computer (`dev:galaxybook5pro`).

## When you change a part
An installed Voidix has only the drivers, firmware and graphics programs of its own parts. After you put in another graphics card, processor, Wi-Fi card, sound card or SSD, the desktop tells you once that there is something new, and Settings → System → Updates (or `vupdate`) offers "Fit Voidix", also when there is no newer Voidix. It then:

- works out which drivers and firmware the new parts need, from a table that comes with the kernel, and downloads the firmware from the Linux distribution Arch;
- builds the kernel again with them, and without the drivers of parts that are gone. It has the same name with a number (`7.3.5-202612271502.1`) and starts on trial like every new kernel: if the new card has no driver with it, the old one stays;
- gets Mesa, the graphics programs, for the new card's maker, and the programs tuned for the new processor;
- gives Steam its drivers for 32-bit games on the new card (Steam has to be closed).

Until that is done, a new graphics card shows a simple, slow picture. Nothing leaves the computer: it compares its parts with the downloaded table itself.

What it cannot do: without internet there is nothing to download, so a new Wi-Fi card that has no driver yet needs the old one for that moment, or the installer stick. The processor needs AVX2 (Intel Core since the fourth generation, every AMD Ryzen). A disk with Voidix that is moved into another computer is one with many new parts: it works the same way, if the Wi-Fi does.

## The first update (up to m104)
Voidix up to m104 has no `vupdate`. Type this once in Terminal:

```
curl -fsSL https://github.com/kacper77745656/Voidix-Linux/releases/latest/download/first | sh
```

It brings `vupdate` and installs the newest version. After the restart, use Settings.

## Making an update
1. Raise the versions of what changed, write `CHANGELOG.md`, build the packages: `install/build-any.sh` for every PC, then `install/build-tuned.sh` for each kind of processor, and `tools/voidix/stage-kit.sh` for the reference laptop.
2. Write the list (`kit/publish-update.sh` explains it) with every package that changed since m104. For a new kernel, `kit/make-kernel-kit.sh` makes its kit (`kernel = FILE`). Its name comes from `kernel/name.sh`: Linux's version and the time of the last change to the kernel's sources. A PC builds only a kernel with a newer name, with options worked out afresh from its list of drivers (`install/options.sh`).
   A list with a kernel also has what a computer with other parts needs: the table of all drivers (`drivers = FILE`, made by `kit/make-drivers.sh` from the stick's kernel of the same Linux), and Mesa for each maker (`fit = gpu:amd FOLDER mesa` and so on, from `install/build-graphics.sh`; `fit = - FOLDER mesa` is the complete one), in the version that computers have. `fit = card:intel FOLDER intel-media-driver` is for PCs that get an Intel card; build it with `install/build-any.sh`, the laptop's own is refused. `install/firmware-packages` names the firmware packages with their checksums: raise them together with the kernel.
3. `bash kit/publish-update.sh make NAME LIST` makes and signs it, and checks it. Nothing leaves the computer.
4. `bash kit/publish-update.sh publish NAME` uploads it as a GitHub release, first as a draft, and downloads every file back.

The private key is not in this repository. Whoever has it can change every computer with Voidix, and without it no update can be made: keep a copy in a safe place. The public key is `core/update/update.pub`. To change keys, publish an update signed with the old key that brings both public keys.

Tests: `tests/update/vupdate.sh` (a whole update with a made-up system and server, and changed parts), `tests/update/again-vm.sh` (a new kernel whose first start is cut short, on a virtual PC with a real boot menu, two minutes), `tests/update/parts.py` (what other parts need, with the real table), `tests/update/parts-vm.sh` (a PC gets other parts in an emulator, with two real kernel builds), `tests/update/pc-kinds.sh` (PCs of each maker, and then another card), `tests/update/publish.sh`, `tests/install/kernel-vm.sh` (for a new kernel: start one that was built from the kit in an emulator), `tests/install/bootentry.py`, `tests/vcomp-headless/settings-updates.sh`.
