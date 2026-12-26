# The installer stick

A USB stick that starts Voidix on any 64-bit PC with AVX2 (Intel since 2013, AMD Ryzen and later) and installs it there, fitted to that PC.

## Using it

1. In the PC's firmware settings (often Del or F2 at the start), turn **Secure Boot off**. Voidix's boot file is not signed.
2. Start the PC from the stick (boot menu, often F12, F11, F8 or Esc). Voidix starts without a password and opens the Installer.
3. Choose the keyboard, UK or US, on the first page. It counts at once, on the installed system and at its password screen.
   The Installer then shows what it found in the PC. **Scan again** looks once more, for example after plugging something in.
4. Choose the disk. **Everything on it is erased**, including other systems such as Windows.
5. Choose the password. It opens the disk at every start and unlocks the screen. Nobody can recover it.
6. The PC copies the system and builds its own kernel. That takes from a few minutes to half an hour. Then restart and pull the stick when the screen goes dark.

If something fails, the logs are on the stick's partition VOIDIX, in `voidix-logs`. Any computer can read them.

## Heat, and a PC that goes off

The first real PC went off while it built its kernel (2026-12-26), and a PC without power writes no logs. So `vinstall`, only while it installs:

- builds with half of the processor's threads (at least four) and without turbo. Both are as before when it ends.
- stops the compilers at 88 °C and goes on at 75 °C (after three minutes, below 88 °C). The Installer shows the temperature.
- writes `voidix-logs/crash-log` on the stick every three seconds: `heat.txt` (time, percent, step, processor and graphics temperature, free memory, load), `kernel.txt` (the kernel's messages) and `pc.txt` (processor, board, sensors).

After a PC went off, the Installer says on its first page at which percent and temperature. An installation that ends with an error keeps the record in its own log folder, as `heat`. One that is complete deletes `voidix-logs`. Nothing of this is on the installed system. Until everything is on the disk, the list of disks calls it "An installation of Voidix that did not finish".

## How it fits Voidix to the PC

- The stick's kernel has every PC driver as a module and all firmware. Devices name the driver they want, and `install/live/drivers` loads those.
- `install/scan.sh` turns the loaded drivers into kernel options (`make-config.sh`, `parents.py`), adds the common options of the processor's maker, and keeps exactly the firmware files the kernel loaded.
- The kernel's log names those files. `tests/install/firmware-vm.sh` starts the stick's real kernel and checks that `hardware.py` finds them. The first real PC lost all its firmware because older tests used made-up log lines. `vinstall` stops before erasing when the graphics card's firmware is not in the list, and refuses a kernel without every kept file.
- `install/build-kernel.sh` builds the kernel on the PC, for its own processor, with those drivers built in and no modules.
- `install/tailor.sh` keeps the graphics programs of the makers whose cards are in the PC.
- There is no second kernel to fall back on until an [update](updates.md) brings one. The stick starts the PC if the new kernel does not, and can install again. After new hardware is added, a new kernel is needed.

Programs are compiled for x86-64-v3 (`devices/generic/build.conf`).

## Making a stick

```
python3 install/live-config.py KERNEL-SOURCE OUT kernel/base.config install/common.config install/common-intel.config install/live.config   the stick's kernel options
sh install/build-any.sh RECIPE...                 packages that any PC can run
sh install/build-graphics.sh                      Mesa for one graphics maker each (tailor.sh)
sh install/live-firmware.sh ...                   firmware of all PCs
sh install/make-stick.sh system|live|kit|boot     the parts
sh install/make-stick.sh check                    no personal files, no instructions other PCs lack
sh install/make-stick.sh image FILE               for an emulator
sh install/make-stick.sh write /dev/sdX           erases that USB stick, writes it and compares every file
```

## Updates

An installed Voidix updates over the internet: Settings → System → Updates, or `vupdate` in Terminal. See [updates.md](updates.md). The stick is not needed for that.

## Not there yet

- Secure Boot, installing beside another system, wired internet, keyboard layouts other than UK and US.
