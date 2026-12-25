# Voidix Linux

Voidix is a Linux distribution built around a small, event-driven desktop. The package manager, init system, Wayland compositor, desktop shell, UI toolkit and native apps are written in C. The current device profile targets the Samsung Galaxy Book5 Pro 14 (940XHA, Intel Lunar Lake).

**Status · m69, pre-1.0.** The [Spotify preview kit](https://github.com/kacper77745656/Voidix-Linux/tree/artifacts/update-2026.12.19-m69) requires m68. The desktop runs on the reference hardware. The general-purpose installer is in development. The scripts in `install/` include disk partitioning tools for a specific layout. Running them on another system can destroy data.

## Inside the system

- [vx](vx/) builds packages from [recipes](recipes/) and assembles whole-system generations. An unconfirmed boot rolls back to the previous generation.
- [Core](core/) handles encrypted startup, service supervision, application isolation, networking, audio and power management.
- [Desktop](desktop/) includes the compositor, shell, drawing toolkit and the native apps, which the Apps app installs, updates and removes together with Steam, Minecraft, Unity and others from its [catalogue](store/). Writer, Spreadsheet and Database share a compact ribbon. Files can open documents by dropping them on compatible windows.
- [Hardware profiles](devices/) supply device-specific kernel and firmware settings. The reference build combines the kernel, initramfs and firmware in one EFI file.

## Development

[Build the desktop on Voidix](tools/voidix/README.md) and run [headless integration tests](tests/vcomp-headless/) without installing a system update. A full distribution build also needs external sources and a prepared toolchain. Historical binary kits have been withdrawn.

See the [project notes and roadmap](BLUEPRINT.md), [VoidEngine pitch research](VoidEngine.md), [release history](CHANGELOG.md), [desktop conventions](docs/interaction-guidelines.md) and [third-party components](NOT-OURS.md).

## Licensing

No project-wide license has been selected. Third-party components retain their respective licenses.
