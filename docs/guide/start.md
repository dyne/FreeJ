# Install FreeJ video mixer

## One-line install for Linux x86_64

Run this command in a terminal to install the latest static musl release for your user account. It works without sudo or a source checkout.

<!--@include: ../.vitepress/theme/InstallCommand.md-->

The installer verifies the release archive against its published SHA-256 checksum. It installs the runtime and examples in `~/.local/share/freej/current`, links the CLI to `~/.local/bin/freej`, and installs the editing skill at `~/.agents/skills/freej-edit`. Running the command again replaces the installed runtime with the latest release. [Read the installer](https://github.com/dyne/freej/blob/master/install.sh)

Check the installed version:

```sh
~/.local/bin/freej -v
```

Include `~/.local/bin` on your PATH to run `freej` from any directory.

## Try it in a directory

Download `freej-linux-amd64-static.tar.gz` and `SHA256SUMS` from the **same release** into an empty directory. Verify and extract them there. [FreeJ video mixer releases](https://github.com/dyne/FreeJ/releases)

```sh
grep '  freej-linux-amd64-static.tar.gz$' SHA256SUMS | sha256sum --check - &&
tar -xzf freej-linux-amd64-static.tar.gz
./freej/bin/freej -v
./freej/bin/freej edit capabilities --json
```

The version identifies the runtime. The capabilities report lists its effects, controls and delivery formats. Keep this directory for the [live show](/guide/live) and [interview edit](/guide/edit).

## Choose a build for your set

| Profile | Effects | Delivery |
| --- | --- | --- |
| Static (musl) | Built-in Brightness, Invert0r and onecol0r | Lossless FFV1 picture and PCM audio in Matroska, plus WebM SDR |
| Compatibility (shared) | Can load third-party frei0r modules | Reference output and WebM SDR when the installed encoders are available |

For a source build, the project documents Debian 13 amd64, CMake 3.24 or newer, Ninja, a C++20 compiler and pinned SDKs. Start with the profile instructions, including the compiler and library environment, before configuring CMake. [Native build profiles](https://github.com/dyne/FreeJ/blob/master/doc/native-profiles.md) · [Installation reference](https://github.com/dyne/FreeJ/blob/master/INSTALL)
