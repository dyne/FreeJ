# Linux native CI

The [build workflow](../.github/workflows/build.yml) runs the static musl Linux
amd64 build, release policy tests and WebAssembly probe on pull requests that
change build inputs. It also runs on tag pushes, manual dispatch and nightly at
03:17 UTC on the default branch. Pull request CI runs once against the synthetic
merge revision. Use manual dispatch to test a branch directly.

Website changes run the Pages workflow. Changes limited to project prose,
manuals or issue templates skip native CI. Changes to the installer, editor
schemas, runnable demos and test media trigger native CI.

## Automatic releases from master

A push to `master` that passes the same path filter starts the
[release workflow](../.github/workflows/version.yml).
It compares the event SHA with the highest stable FreeJ tag on its history.
The pinned SemVer action applies conventional commits across the entire range.
Breaking changes bump major, features bump minor, and fixes, performance changes,
refactors and tests bump patch. A range containing only chores or documentation
ends after version selection. Manual dispatch of the release workflow previews
the version.

The musl job builds and tests the calculated package version. When the musl,
policy and WebAssembly checks pass, the publish job downloads the binary package
from that run, generates its SHA-256 checksum, and publishes a release tagged
at the tested SHA. GitHub provides source archives for the tag.
The static release asset, `freej-linux-amd64-static.tar.gz`, packages the
tested CLI, script examples and licenses under `freej/`. Its `VERSION` file
and compiled CLI report the release version.

GitHub generates the PR and contributor notes from the previous tag. The
release also lists commits made directly on master and links the CI results.
Only the publish job has write permission. A failed asset upload leaves a
draft. Rerun the failed job to resume that draft for the same commit.

The local regression fixture runs the pinned Node 24 bundle against a private
Git history and local GitHub API responses. With Node 24 and Python 3 with
PyYAML available, run from the FreeJ checkout:

```bash
scratch=$(mktemp -d)
git clone --no-checkout https://github.com/ietf-tools/semver-action.git "$scratch/semver-action"
git -C "$scratch/semver-action" checkout --detach 46feaa27e7375da0e3d602721e9fb9573598b880
python3 tests/version-workflow.py "$scratch/semver-action"
```

## Static musl build

The musl job pins `dyne/musl-action` at
`abc4ba007dfe8305b78ca772445db4418090e64f`, SDK `v4.0.0`, and x86_64.
`tests/musl-inputs.lock` pins the SDK archive SHA-256 and the frei0r source
revision and archive SHA-256. The FreeJ, engine and portable-bundle recipes
reject another SDK version, digest or compiler target before building.
`tests/frei0r-musl-build.py NEW_WORK` downloads and verifies that source,
invokes its `cmake/package-linux-portable.py build` command, and retains the
portable all profile in `NEW_WORK/stage`. The isolated prefix contains the
archive, both public headers, pkg-config metadata, the 169-plugin catalog,
the upstream omission reasons, source/SDK provenance and license texts.
It enables Cairo and excludes the six plugins named in `omissions.json`.
Its target CC/CXX and Rust linker come from that action; native GCC 12.4.0,
rustc/cargo 1.95.0 and cbindgen 0.29.4 execute on the Debian host. The engine
input lock includes both GNU host and musl target Rust standard libraries.
GNU builds select only the host component. Download cache keys bind the lock
and recipe, and every restored archive is checked again before extraction.
The extracted Firefox release stamp must match the lock before patching.
`FREEJ_MOZJS_PROFILE=musl FREEJ_MOZJS_PREPARE_ONLY=1` exercises input and
toolchain preparation without configuring or building an engine. The
`mozjs-inputs` CTest checks cache hit/miss validation and rejects a corrupt
cached archive and a mismatched release stamp.

The musl engine build retains the v3.2.0 standalone recipe's locked
patches while compiling with the selected v4.0.0 SDK. FreeJ's existing
native-stack patch is identical to that upstream
patch and is applied once. Target zlib must supply its header, archive and
pkg-config metadata inside the SDK. Target pkg-config and CMake searches
exclude host libraries while native build programs remain available. The
recipe builds with explicit GNU host and musl target triples, then combines
the C++ engine, standalone support objects, Rust archive and pure-virtual
support. It excludes dynamic environment interposers and localizes the
remaining environment symbols as in the tagged recipe.

The engine `stage/` contains `lib/libmozjs-<major>.a`, dereferenced headers,
the release stamp, build provenance, and the complete notice tree. The installed
SDK archive also contains the producer's engine lock and a file manifest.
FreeJ can link and package from that stage after the producer checkout and
object directory are gone. To check a completed source-built workspace, run
`python3 tests/test-mozjs-musl.py WORK`; this also checks that missing target
zlib is rejected while a host copy is present.

### Prebuilt SpiderMonkey for GitHub CI

`mozjs-sdk.yml` runs nightly on `master` and can be dispatched there manually.
It builds the current pin when its SDK release is missing. In parallel it
checks Mozilla's stable release feed, verifies the source checksum signature
against the pinned Mozilla release key, and builds newer releases as
candidates using the checked-in patches and toolchain. A candidate whose
patches, toolchain, or integration tests fail leaves the current pin usable.
Both channels build and package FreeJ with a clean extraction of the SDK
before attesting and publishing a `mozjs-sdk-*` dependency prerelease.

The reused native workflow for PRs and releases selects the asset by Firefox
source digest, toolchain and recipe inputs. It checks the asset digest and
the attestation from the `master` producer before verifying the extracted
file manifest. A missing release permits a source bootstrap. A malformed
release or failed verification stops the build. Dependency tags are excluded
from FreeJ release builds, and they never become the latest FreeJ release.
A candidate includes the exact proposed `engine.lock` in its archive. Adopting
it still requires a reviewed lock update and the same FreeJ integration gates.

FreeJ consumes this stage through `FREEJ_MOZJS_STAGE`, which requires the
static profile and checks the locked version, standalone mode, musl target,
source stamp and source/configuration/archive digests. The merged engine is
linked once with its staged headers. The frei0r archive comes from its separate
verified portable prefix. Its `frei0r-bundle.pc` is resolved with only that
prefix and the target SDK in the pkg-config search path. The static closure
includes Cairo and the selected C++ runtime. The remaining archives resolve
inside the target SDK or compiler sysroot. The existing GNU object-directory
and shared-library choices keep their original paths.

After preparing an engine workspace, the musl production gate runs:

```bash
export FREEJ_FREI0R_BUNDLE=FREI0R_WORK/stage
bash tests/freej-musl-build.sh NEW_FREEJ_WORK ENGINE_WORK TARGET_CC TARGET_CXX
python3 tests/freej-musl-smoke.py FREEJ_WORK ENGINE_WORK DYNE_SDK_ROOT "$FREEJ_FREI0R_BUNDLE"
python3 tests/test-frei0r-musl-link.py FREEJ_WORK ENGINE_WORK DYNE_SDK_ROOT "$FREEJ_FREI0R_BUNDLE"
```

The smoke check attributes `JS_NewContext` to a member of the canonical
FreeJ-built archive in the final link map and rejects any SDK engine member.
It also rejects missing or substituted trace evidence, checks x86-64 ELF
identity with no interpreter or dynamic dependencies, and invokes that exact
binary once with dummy SDL drivers. Its startup script evaluates and asserts
42, emits `FREEJ_SOURCE_BUILT_MUSL_JS_42`, then exits through the documented
startup-script `quit()` status of 1. The proof records both that status and
the successful checker exit separately. The workflow retains the map,
binary/engine digests, evaluation output and staged provenance in an artifact
named with the checkout SHA, run ID and attempt. On a release the job packages
the tested executable with the examples and licenses.

The same smoke checks the portable registry, Brightness, Cairo blend, and
alpha-over members in the link map and rejects the SDK's same-named archive.
It renders two frames with `builtin:invert0r` from an empty plugin environment
and compares every RGB byte with independent FFmpeg decoding. The SDK check
installs the selected archive and headers, links an external C++20 consumer
using `freej.pc`, checks its static ELF and 128 output pixels, and requires a
build to fail while the original staged bundle archive is temporarily absent.
The archive is restored before that check returns.

CI persists separate ccache stores for the musl build and WebAssembly probe.
Nightly and release builds on `master` populate caches that subsequent
`master` builds and pull requests can restore. GitHub scopes writes from
pull request runs to their merge ref. Publication uses the package from the
release run on `master`.

## Local GNU profile checks

Compatibility replays the pinned Brightness show through SDL dummy and through
X11 on Xvfb. The deliberately reversed fixture must exit 1 with the reordered
cue's RGB mismatch. The OSC fixture observes packets on loopback through argument
parsing and dispatch. The synthetic PCM fixture observes the known impulse at
FreeJ’s native PipeWire input and compares the first responsive FFT window to
the expected impulse spectrum. These checks leave OSC-to-visible and audio-to-visible response unmeasured.

The local GNU static profile renders an image and a built-in effects show on Xvfb.
An installed factory consumer captures a known impulse from a private
PipeWire daemon. ELF and file-access checks cover the isolated stage. The local
recipes can compare its 24 rendered frames to the shared profile's frames.
The [capability ledger](capabilities.md) records the historical reference.

Both profiles also run the installed modern JavaScript example and compile
an external C++20 consumer against the staged package. The normal and
`--static` pkg-config queries are logged and checked against each other.
The CLI and C++ consumer must both require `libfreej.so.2` and resolve it
from the staged package, which reports ABI `2` through pkg-config. The
shared loader also resolves the staged SpiderMonkey and FFmpeg libraries
from the package. The loader audit checks the movie libraries against the
pinned SDK binaries. The selected compatibility SDK and system supply the
remaining shared libraries.

The `edit-verify` CTest installs into a private prefix and runs the CLI with
a fresh home and no display or audio server. On Debian 13 it uses the
independent FFmpeg CLI with libvpx and libopus decoders, libx264 for a
display-matrix fixture and the `ebur128` meter. Both profiles compare exact
reference RGB and PCM bytes. The compatibility run also checks 8-bit SDR
color-bar interiors within eight RGB levels, an audio click within 10 ms of
the flash frame and exact audible sample counts after Opus delay and tail
discard. Separate controls shift the audio or reverse the picture while
keeping the other track intact. The verifier must identify both shifts.
FreeJ's loudness and true-peak readings must agree with the
independent meter within 0.2 LU and 0.35 dB, respectively, on the line-up
and intersample fixtures where applicable. The static test checks that an
unsupported WebM preset fails before project load or output publication.

The local standard CTest suite excludes the `nightly` label. Both local suites
include `edit-verify`, the installed runtime checks and the frei0r frame
fixture.

The `edit-demo` CTest carries the `nightly` label. It runs the installed
interview recipe with a fresh home from two directories, then repeats the edit
with an empty cache. It
compares decoded reference RGB and PCM and all four A/V join windows with
independent FFmpeg. The edit moves the first exit by two frames and changes
Brightness intensity. The completed return window reuses its A/V preview
because its active clips, audio history and sampled effect values match.
The test records the preview commands actually run, cache decisions,
independent media digests, the time to the first cut preview and the
capabilities selected by the installed package.

### Run the GNU recipes on Debian 13 amd64

Use the dependencies listed in [Native profiles](native-profiles.md). From a
FreeJ checkout, choose a new scratch directory outside the checkout. Both
invocations require distinct empty work and evidence paths. The extracted
Firefox source, engine objects and toolchain occupied about 5 GiB per profile in the standalone
build. Allow additional room for the compiler installation, downloads,
remaining SDKs, FreeJ builds and stage archives. Set
`FREEJ_MOZJS_DOWNLOAD_CACHE` to reuse verified source and toolchain downloads.
For each of `compatibility` and `static`, run:

```bash
profile=compatibility
scratch=$(mktemp -d)
export CCACHE_DIR="$scratch/sdk-ccache"
tests/native-ci-prepare.sh "$profile" "$scratch/sdk"
tests/native-ci-run.sh "$profile" "$scratch/sdk" "$scratch/evidence"
```

The local recipes default to the full suite. Set `FREEJ_CI_TEST_SUITE=standard`
when running either build script to omit the `nightly` cases.

Both runs start the pinned PipeWire daemon with a dummy driver and a private
Unix socket, and use Xvfb. The static runtime file audit needs Linux Landlock
and ptrace support.
The build recipes default to four parallel jobs. Set `FREEJ_CI_JOBS` to adjust this.
After both runs, compare their `evidence/warm/frei0r-frames.bin` files with `cmp`.

The independent frame probe uses the same frei0r input and its own pinned
Emscripten and Node toolchain. With a fresh writable output directory, run:

```bash
bash tests/wasm-frame-probe.sh "$scratch/sdk/frei0r.tar.gz" "$scratch/wasm-frame"
```

To reuse a previously installed read-only toolchain, point
`FREEJ_WASM_SDK_CACHE` at its `emsdk` directory with the original locked
archives still in `downloads`. The probe checks the archive checksums and
the installed bytes against them, then builds with a new compile cache.

The probe builds and compares the frame tick and effect output on native Linux and
WebAssembly. Its scope is the portable frame tick and frei0r runtime. The
Linux native jobs cover the SpiderMonkey integration.

## Collect evidence on a trusted Linux rig

Use a checkout you have reviewed and a workstation with the intended display,
audio interface and controllers. Run the same software recipes locally first.
Save their evidence directories alongside the rig data and keep the device
checks on the workstation. The hosted job runs with Xvfb and a dummy PipeWire
graph and needs only software fixtures.

Record the exact checkout, staged executable hash and runtime setup in the rig
log. Record the display mode and refresh rate, audio interface, sample rate
and buffer size, camera or sensor rate, device nodes and controller mappings.
Run the established show from a clean directory with the staged executable.
Check fullscreen and SDL input, physical PipeWire loopback and recording sync,
V4L2 camera and DV capture, and any ALSA MIDI, joystick, Wii or ViMo devices
used by the show. Give each check a pass, failure or specific reason it could
not run. The [capability ledger](capabilities.md) identifies the entry points
and dependencies for each device.

Follow the [stage measurement procedure](../tests/show-replay/timing-budget.md#outstanding-stage-measurements)
for present-to-photon latency and physical audio loopback. Keep the raw
capture, common timing reference and the software trace from at least five
warmed runs per workload. Record only observed measurements for the current
revision and keep the physical evidence local to the trusted rig.
