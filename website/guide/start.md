# Install FreeJ video mixer

## One-line install for Linux x86_64

Run this command in a terminal to install the latest static musl release for your user account. It works without sudo or a source checkout.

<!--@include: ../.vitepress/theme/InstallCommand.md-->

The installer verifies the release archive against its published SHA-256 checksum. It installs the runtime and examples in `~/.local/share/freej/current`, links the CLI to `~/.local/bin/freej`, and copies the FreeJ skill into `~/.agents/skills/freej`. Running the command again updates the runtime and skill. If you have edited the installed skill, move it aside before updating. [Read the installer](https://github.com/dyne/freej/blob/master/install.sh)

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

The version identifies the runtime. The capabilities report lists its effects, controls and delivery formats. Keep this directory for the [FreeJ edit tutorial](/guide/edit) and the [live layout show](/guide/live).

## Build from source

Build the compatibility profile from source if you need to load third-party frei0r modules.

For a source build, the project documents Debian 13 amd64, CMake 3.24 or newer, Ninja, a C++20 compiler and pinned SDKs. Start with the profile instructions, including the compiler and library environment, before configuring CMake. [Native build profiles](https://github.com/dyne/FreeJ/blob/master/doc/native-profiles.md) · [Installation reference](https://github.com/dyne/FreeJ/blob/master/INSTALL)
