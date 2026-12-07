# Install FreeJ video mixer

The packaged runtime runs on Linux amd64. The static package is a good starting point for the live examples and the interview edit. It includes the executable, examples and three built-in frei0r effects.

## Try it in a directory

Download `freej-linux-amd64-static.tar.gz` and `SHA256SUMS` from the **same release** into an empty directory. Verify and extract them there. [FreeJ video mixer releases](https://github.com/dyne/FreeJ/releases)

```sh
grep '  freej-linux-amd64-static.tar.gz$' SHA256SUMS | sha256sum --check - &&
tar -xzf freej-linux-amd64-static.tar.gz
./freej/bin/freej -v
./freej/bin/freej edit capabilities --json
```

The version identifies the runtime. The capabilities report lists its effects, controls and delivery formats. Keep this directory for the [live show](/guide/live) and [interview edit](/guide/edit).

## Install for your user account

From a FreeJ source checkout, run `./install.sh`. The installer verifies the release checksum and replaces the runtime in `~/.local/share/freej/current`. It links the CLI into `~/.local/bin` and the editing skill into `~/.agents/skills/freej-edit`. Include `~/.local/bin` on your PATH to run `freej` anywhere. [Installer source](https://github.com/dyne/FreeJ/blob/master/install.sh)

## Choose a build for your set

| Profile | Effects | Delivery |
| --- | --- | --- |
| Static | Built-in Brightness, Invert0r and onecol0r | Lossless FFV1 picture and PCM audio in Matroska |
| Compatibility (shared) | Can load third-party frei0r modules | Reference output and WebM SDR when the installed encoders are available |

For a source build, the project documents Debian 13 amd64, CMake 3.24 or newer, Ninja, a C++20 compiler and pinned SDKs. Start with the profile instructions, including the compiler and library environment, before configuring CMake. [Native build profiles](https://github.com/dyne/FreeJ/blob/master/doc/native-profiles.md) · [Installation reference](https://github.com/dyne/FreeJ/blob/master/INSTALL)
