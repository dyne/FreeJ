# Linux native CI

The build workflow runs the compatibility and static profiles on the Debian 13
amd64 image shown in [build.yml](../.github/workflows/build.yml). It runs on pull
requests and branch pushes that change build inputs. Website changes run the
Pages workflow. Changes limited to project prose, manuals or issue templates
skip native CI. Changes to the installer, editor schemas, runnable demos and
test media trigger native CI, including when a change also updates the website.
Tags, manual dispatch and the nightly run at 03:17 UTC retain full coverage.
Both profiles verify the checked-out event SHA before building. Pull request
runs normally check the synthetic merge revision.
Use a topic-branch push run when the check must identify the topic commit itself.
Manual dispatch becomes available after the workflow reaches the default branch.

## Automatic releases from master

A push to `master` that passes the same path filter starts the
[release workflow](../.github/workflows/version.yml).
It compares the event SHA with the highest stable FreeJ tag on its history.
The pinned SemVer action applies conventional commits across the entire range.
Breaking changes bump major, features bump minor, and fixes, performance changes,
refactors and tests bump patch. When the workflow runs, a range containing only
chores or documentation skips publication. Manual dispatch previews the version.

Both Linux profiles build and test the calculated package version. When the
native jobs, frei0r frame comparison and WebAssembly probe pass, the publish
job downloads the packages from that run, generates SHA-256 checksums, and
publishes a release tagged at the tested SHA. The source tarball records its
version for builds outside Git. The libfreej SOVERSION is tracked separately.
The static release asset, `freej-linux-amd64-static.tar.gz`, packages the
tested CLI, script examples and licenses under `freej/`. Its `VERSION` file
and compiled CLI report the release version. The CI stage archive contains
the full static development install.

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

## Native build jobs

The separate musl job pins `dyne/musl-action` at
`abc4ba007dfe8305b78ca772445db4418090e64f`, SDK `v3.2.0`, and x86_64.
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

The musl engine build follows the SDK v3.2.0 standalone recipe and its locked
patches. FreeJ's existing native-stack patch is identical to that upstream
patch and is applied once. Target zlib must supply its header, archive and
pkg-config metadata inside the SDK. Target pkg-config and CMake searches
exclude host libraries while native build programs remain available. The
recipe builds with explicit GNU host and musl target triples, then combines
the C++ engine, standalone support objects, Rust archive and pure-virtual
support. It excludes dynamic environment interposers and localizes the
remaining environment symbols as in the tagged recipe.

The job-owned `stage/` contains `lib/libmozjs-161.a`, dereferenced headers in
`include/mozjs-161`, the release stamp and `share/mozjs-161/provenance.json`.
That manifest binds the archive and headers to their source stamp, compiler,
target zlib, configuration and aggregation recipe. SDK archives and engine
build outputs use distinct paths. To check a completed engine workspace, run
`python3 tests/test-mozjs-musl.py WORK`; this also checks that missing target
zlib is rejected while a host copy is present.

FreeJ consumes this stage through `FREEJ_MOZJS_STAGE`, which requires the
static profile and checks the locked version, standalone mode, musl target,
source stamp and source/configuration/archive digests. The merged engine is
linked once with its staged headers. All other static dependencies resolve
inside the target SDK or compiler sysroot. The existing GNU object-directory
and shared-library choices keep their original paths.

After preparing an engine workspace, the musl production gate runs:

```bash
bash tests/freej-musl-build.sh NEW_FREEJ_WORK ENGINE_WORK TARGET_CC TARGET_CXX
python3 tests/freej-musl-smoke.py FREEJ_WORK ENGINE_WORK DYNE_SDK_ROOT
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
named with the checkout SHA, run ID and attempt. This job adds no release
package variant.

The job installs Debian build tools and runtime packages, records the exact
package versions, and builds the SDKs using the same checksummed source inputs
listed in [Native profiles](native-profiles.md). The SpiderMonkey recipe
verifies the Firefox Release 161.0.1 archive, Rust and cbindgen inputs, applies
the native-stack patch and builds the standalone engine with the pinned GCC
12.4.0 SDK. The hosted cache stores compiler objects under a Debian version,
architecture, compiler, profile and lock/recipe key. The keys include the
engine source lock and patch. Each job starts a separate empty compiler cache for the FreeJ
cold build. The warm build reuses persisted FreeJ objects and adds any objects
from the cold build that the cache lacks. Both passes build in a clean tree,
run CTest, stage and audit the FreeJ executable,
and run the profile's show. The comparison checks capability selection,
engine version and archive or library digests, executed checks, and frei0r
frame bytes. The SDK build runs before both FreeJ passes. Compatibility also compares the
canonical replay frames.
The warm run must record compiler cache hits. The archive and each staged
binary have individual SHA-256 digests.

Compatibility replays the pinned Brightness show through SDL dummy and through
X11 on Xvfb. The deliberately reversed fixture must exit 1 with the reordered
cue's RGB mismatch. The OSC fixture observes packets on loopback through argument
parsing and dispatch. The synthetic PCM fixture observes the known impulse at
FreeJ’s native PipeWire input and compares the first responsive FFT window to
the expected impulse spectrum. These checks leave OSC-to-visible and audio-to-visible response unmeasured.

The installed static CLI renders an image and a built-in effects show on Xvfb.
An installed factory consumer captures a known impulse from a private
PipeWire daemon. ELF and file-access checks cover the isolated stage. The parity job compares the two
profiles' digests for the same 24 frames, using the pinned native modules and
built-in archive. The [capability ledger](capabilities.md) records the historical
reference.

Both profiles also run the installed modern JavaScript example and compile
an external C++20 consumer against the staged package. The normal and
`--static` pkg-config queries are logged and checked against each other.
The shared loader must resolve `libfreej.so.1` and the staged SpiderMonkey
and FFmpeg libraries from the package. The loader audit checks the movie
libraries against the pinned SDK binaries. The selected compatibility SDK
and system supply the remaining shared libraries.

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

The standard CTest suite on pull requests and topic-branch pushes excludes the
`nightly` label. Nightly runs, manual build dispatches, tag pushes and release
builds run the full suite. Both suites include `edit-verify`, the installed
runtime checks and native frame parity.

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

Each profile uploads its own artifact named with the checkout SHA, run ID and
attempt. It contains the warm `stage.tar.gz`, SDK build logs, cold and warm
test logs, capabilities, link audits and identities. Run `sha256sum -c SHA256SUMS`
from the artifact's `evidence` directory. These are CI build artifacts. Use the
recorded prefix and SDK inputs when reproducing the compatibility loader
paths or using installed build metadata.

The job summary reports whether the CLI built, staged and
passed the link audits, then lists the completed runtime checks. The coverage
report uses the staged package's selected capabilities to identify disabled
backends. Physical checks are named separately. Runtime logs and `checks.json`
retain the executed fixture identities and outcomes.

## Run the same recipes on Debian 13 amd64

Provision the packages listed in the workflow. From a FreeJ checkout, choose
a new scratch directory outside the checkout. Both invocations require distinct
empty work and evidence paths. The extracted Firefox source, engine objects
and toolchain alone occupied about 5 GiB per profile in the standalone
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
when running either build script to reproduce the pull request CTest selection.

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
