# SpiderMonkey standalone probe

The probe builds against the Firefox Release 161.0.1 source on Debian 13
amd64. Mozilla's product details identified 161.0.1 as the latest Release on
2026-12-03. The tarball contains Mozilla release sourcestamp
`7a5e357cc05ed44e67d9b67ab2b68a53af1df835` (Mercurial). The Git tag
`FIREFOX_161_0_1_RELEASE` points to
`33d569888c777e03a147c8318550602589eca55d`. The archive and tool downloads are
locked by digest in [engine.lock](../tests/mozjs-probe/engine.lock).

- [Mozilla product details](https://product-details.mozilla.org/1.0/firefox_versions.json)
- [Mozilla Release sources and signed checksums](https://ftp.mozilla.org/pub/firefox/releases/161.0.1/)
- [Mozilla's release tag](https://github.com/mozilla-firefox/firefox/tree/FIREFOX_161_0_1_RELEASE)
- [Mozilla's published signing key fingerprints](https://blog.mozilla.org/security/2026/08/10/updated-gpg-key-for-signing-firefox-and-thunderbird-releases/)
- [Rust 1.95.0 component manifest](https://static.rust-lang.org/dist/channel-rust-1.95.0.toml)

## Reproduce from a FreeJ checkout

Run on Debian 13 amd64 with the dependencies in [native-ci.md](native-ci.md),
GNU Make, GNU patch, GnuPG and LLVM binutils. Choose an absolute scratch
directory with no spaces and room for the extracted source, build, cache and SDK.
Start in the FreeJ checkout with both native SDKs prepared. Set `compat_sdk`
and `static_sdk` to their absolute work directories from
`tests/native-ci-prepare.sh`.

```bash
set -euo pipefail
repo=$(pwd -P)
mkdir -p "$scratch"/{inputs,compiler,engine}
cd "$scratch/inputs"
while read -r digest url; do
    [[ -n $digest && $digest != \#* ]] || continue
    curl --fail --location --remote-name "$url"
    printf '%s  %s\n' "$digest" "${url##*/}" | sha256sum --check
done < "$repo/tests/mozjs-probe/engine.lock"

release=https://ftp.mozilla.org/pub/firefox/releases/161.0.1
for file in KEY SHA256SUMS SHA256SUMS.asc; do
    curl --fail --location --remote-name "$release/$file"
done
gpg --dearmor < KEY > mozilla-release.gpg
mkdir -m 700 "$scratch/compiler/gpg"
gpg --no-options --homedir "$scratch/compiler/gpg" --batch --lock-never \
    --no-default-keyring --keyring "$PWD/mozilla-release.gpg" \
    --trust-model always --status-fd 1 \
    --verify SHA256SUMS.asc SHA256SUMS > signature-status
grep -E '^\[GNUPG:\] VALIDSIG 827E658608679618CD349F93678E455D76767AA3 .* 14F26682D0916CDD81E37B6D61B7B526D98F0353$' \
    signature-status
grep -Fx '6b87d451c34a5d9887ba8943fd422b41178c0ec8e7fe5e06e96a9d7689947967  source/firefox-161.0.1.source.tar.xz' \
    SHA256SUMS

for component in rustc cargo rust-std; do
    stem="$component-1.95.0-x86_64-unknown-linux-gnu"
    tar -xf "$stem.tar.xz" -C "$scratch/compiler"
    "$scratch/compiler/$stem/install.sh" \
        --prefix="$scratch/compiler/rust" --disable-ldconfig
done
export PATH="$scratch/compiler/rust/bin:$PATH"
export CARGO_HOME="$scratch/compiler/cargo-home"
tar -xf cbindgen-0.29.4.crate -C "$scratch/compiler"
cargo install --locked --path "$scratch/compiler/cbindgen-0.29.4" \
    --root "$scratch/compiler/cbindgen"
export PATH="$scratch/compiler/cbindgen/bin:$PATH"

# Pair the existing pinned GCC 12.4.0 with Debian 13's shared C++ runtime.
# The development package's relative shared-library symlink needs this
# SONAME at its normal position in the extracted compiler prefix.
cp -a "$compat_sdk/legacy/gcc12" "$scratch/compiler/gcc12"
gcc12="$scratch/compiler/gcc12/usr"
mkdir -p "$gcc12/lib/x86_64-linux-gnu"
ln -s /usr/lib/x86_64-linux-gnu/libstdc++.so.6 \
    "$gcc12/lib/x86_64-linux-gnu/libstdc++.so.6"
export CC="$gcc12/bin/gcc-12" CXX="$gcc12/bin/g++-12"
export MOZBUILD_STATE_PATH="$scratch/compiler/mozbuild"
export CCACHE_DIR="$scratch/ccache" CCACHE_COMPILERCHECK=content

cd "$scratch"
tar -xf inputs/firefox-161.0.1.source.tar.xz \
    --exclude='firefox-161.0.1/testing/web-platform/tests' \
    --exclude='firefox-161.0.1/js/src/tests/test262'
patch -d "$scratch/firefox-161.0.1" -p1 < "$repo/tests/mozjs-probe/native-stack-static.patch"
cd "$scratch/engine"
time "$scratch/firefox-161.0.1/js/src/configure" \
    --disable-bootstrap --disable-tests --disable-jemalloc \
    --disable-debug-symbols --with-ccache="$(command -v ccache)"
time make -j10

cd "$repo"
tests/mozjs-probe/run.sh "$scratch/engine" "$static_sdk" "$scratch/probe"
```

The probe uses GCC 12.4.0, GNU C++20, Python 3.13.5, Rust and Cargo 1.95.0,
and cbindgen 0.29.4. Debian 13 supplies GNU binutils and the shared C++
runtime. A C++17 compile fails in the pinned public headers on
`std::remove_cvref_t`. Compile consumers with C++20 and the Linux
`XP_UNIX` definition required by the exported Mozilla headers. Keep the
generated public headers with this exact engine build. The engine is built
with JIT, standalone NSPR emulation and bundled ICU and ICU4X enabled.
The shared link uses Debian's zlib, and the static link uses the pinned
native SDK's zlib archive. Keep the upstream shell target
enabled during the engine build. The pinned source adds its Rust library
to the standalone build in the same branch that enables the shell.
The Firefox archive defaults to mozjemalloc, which puts mozglue into the
shell executable. With that default, a separate embedder can link and then
crash before `main` when a weak mozglue symbol such as the mutex constructor
resolves to zero. `--disable-jemalloc` uses the standalone package's allocator
configuration and puts the required glue into the engine library.

The static probe groups the engine archive, `libjsrust.a`, `libpure_virtual.a`
and the native SDK zlib archive. GNU `objcopy` weakens the engine's diagnostic
`abort` definition in the static packaging copy, allowing glibc's definition
to supply the symbol and its internal abort lock. Mozilla's explicit
`mozalloc_abort` remains in the archive. The native-stack patch handles a
missing glibc symbol lookup by taking SpiderMonkey's existing pthread stack
query path. On the main thread, glibc can read `/proc/self/maps` to resolve the
stack bounds.

## Measured results

The patched engine built from an empty object directory and compiler cache in
3m 31s with ten parallel jobs on Debian 13. The build used 34 minutes of
aggregate CPU time, about 8.5 minutes at four fully utilized cores before
serial and I/O costs. The object tree used 629 MiB, the extracted source
used 3.69 GiB and the compiler cache used 37 MiB. The native job allows
90 minutes including SDK setup and both FreeJ passes. The local measurement
leaves room for that workflow, with hosted timing to be checked when integrated.

Both probe executables reported `JavaScript-C161.0.1` and evaluated the Intl
fixture to 42. The shared executable depends on `libmozjs-161.so` and uses
`$ORIGIN` to locate the staged library. The static executable has zero
`PT_INTERP` or `DT_NEEDED` entries. A fresh Landlock runtime root held the
static executable and the script. The runtime file trace observed the script,
`/proc` process information and `/sys` CPU topology. The tested script needed
no separate SpiderMonkey or ICU data file.

The unmodified starting revision passed 23 CTests in each native profile,
with zero failures or skips. Installed replays passed in both profiles and
the native 24-frame frei0r outputs matched byte for byte.

## Context and realm ownership

The pinned `JS_NewContext` creates a context and runtime for the calling
thread. Its implementation asserts an empty thread-local context, and
`JS_DestroyContext` must run on the creating thread. Initialize SpiderMonkey
and create the first context in a single-threaded phase. Use one context on
the FreeJ script thread and a separate global and realm for each owner's
console and each show. The probe also creates and destroys a separate worker
context on its own thread while the main context remains live.

The probe enters the intended realm with `JSAutoRealm` before evaluation or
dispatch. A realm-private pointer identifies the active binding in the
callback. The native method verifies the wrapper's class and checks that its
reserved slot refers to the same binding. Before retirement, the owner
clears the realm pointer and wrapper slot while the corresponding JS objects
are still rooted. The probe then collects garbage and checks that the
surviving owner's console and show keep distinct state and callback counts.
It recreates both owners and repeats with the opposite retirement order.

On both links, a C++ `JS::Call` enters a JavaScript callback, which calls a
native method. That method forces collection while holding a scoped root and
round-trips accented text and emoji through the UTF-8 APIs. The probe checks
a named exception at line 1 and requests an interrupt inside a finite
workload. An interrupt handler consumes only the outstanding request and
aborts that execution. A fresh evaluation on the same context returns 42.

The probe executable accepts `--compile-only SCRIPT` and uses
`JS::CompileUtf8Path` with that filename. The runner checks that a valid
top-level throw compiles successfully and a malformed file exits 1 with a
named syntax error.

## Scheduling across shows

`--scheduling` tests two shows on one context. A native call from A enters
B with `JSAutoRealm`. B throws an error at line 1 of `nested-show-B.js`.
The probe reports and clears it in B, enters B again, and checks that A
resumes in its own realm. A stop request belongs to a show. The interrupt
callback checks the active realm and leaves another show's request pending.
Reentering a show or returning to it from a nested call rearms any pending
request. The test services A's request while B is running, observes B finish,
then verifies that A stops and can evaluate another script.

Initialize the engine queue with `js::UseInternalJobQueues` before
`JS::InitSelfHostedCode`. The pinned `js/friend/MicroTask.h` exposes the
engine's regular FIFO. At an outer host boundary, dequeue up to two entries
with `JS::DequeueNextRegularMicroTask`. Keep the returned task rooted, find
its execution global with `asJS().executionGlobal()`, and check the global's
realm-private binding. Count each dequeued entry against the allowance.
Discard jobs for retired shows. Enter the live binding's realm before
calling `JS::RunJSMicroTask`. The host tracks entry depth during both
evaluation and job execution, so nested calls cannot start another batch.
The fixture uses ordinary Promise reactions on the script thread.
[Mozilla's job queue design](https://spidermonkey.dev/blog/2026/01/15/job-responsibility.html)

The four scheduling checks run on both links under a 20-second timeout.
The nested trace records A1, B2, A3, then B4 at the outer checkpoint.
With one job pending for each of two shows, retiring B before collection
and dispatch drops its job and leaves A's effect observable. A six-step
Promise chain and an independently queued job then span four frame ticks.
The test checks the exact order within and between batches of 2, 2, 2 and
1. Including the Intl, ownership and compile-only fixtures, each link runs
12 checks.

## FreeJ port inventory

| Legacy code | Pinned JSAPI and probe coverage |
| --- | --- |
| Parser lifecycle, console, includes and shows in `jsparser.cpp`, `include/jsparser.h` and `include/jsparser_data.h` | `JS_Init`, `JS_NewContext`, `JS_NewGlobalObject`, `JSAutoRealm`, `JS::Evaluate` and `JS::CompileUtf8Path` cover initialization, evaluation and validation in the probe. Context affinity replaces request and context-thread switching. Prefer scoped roots for transient values and persistent roots for retained globals and wrappers. |
| Global functions in `context_js.cpp`, conversion and class checks in `callbacks_js.cpp`, layer/filter/parameter/screen bindings and their accessor tables | Use `JSNative` with `JS::CallArgs`, handle-based arguments/results, `JS::GetClass` and `JS::Rooted`. The probe uses both UTF-8 string directions and `JS_DefineFunction`. Port accessors to modern `JSPropertySpec` getters and setters. |
| Constructors, native data and cleanup across layer, screen, encoder and controller wrappers | The probe uses `JSCLASS_HAS_RESERVED_SLOTS`, `JS::PrivateValue` and explicit invalidation. Class finalizers in the pin receive `JS::GCContext*` and `JSObject*`. Audit native ownership and tracing separately for each wrapper during the port. |
| Callback listeners in `controller.cpp`, keyboard, mouse, joystick, trigger, OSC, MIDI, Wii and ViMo | The probe uses `JS::Call` in the owning realm and retains roots through callback dispatch. Its interruption test uses `JS_AddInterruptCallback` and `JS_RequestInterruptCallback` in place of branch and operation callbacks. Exceptions use `JS::StealPendingExceptionStack` and `JS::ErrorReportBuilder`. |
| Media and optional code | Check camera/V4L2, video/FFmpeg, text, Cairo, X11 capture, audio collection, Flash and Ogg/Theora bindings, plus MIDI and Wii controller gates. Both native profiles select Cairo, ALSA MIDI, text, X11 capture and V4L2. Flash, legacy OpenGL/Unicap/OpenCV and CWIID should remain gated. See `JsExecutionContext::init_class` in `src/jsparser.cpp`, `src/CMakeLists.txt` and the profile capability records. |

### Building the FreeJ embedding

Set `FREEJ_MOZJS_OBJDIR` to the standalone Firefox object directory produced
by the recipe above. Both native profiles use its exported headers and C++20.
The compatibility profile links `dist/bin/libmozjs-161.so`; strict-static
uses `js/src/build/libjs_static.a`, the Rust archive and the pure-virtual
support archive. FreeJ packages a private static archive with a weak `abort`
and local mozglue environment symbols. The executable then uses glibc's
`getenv`, `setenv` and related functions directly. Mozilla's shared-library
interposers look up the next dynamic definition, which a static link cannot
supply. `-DFREEJ_MOZJS_PACKAGED_ARCHIVE=/absolute/path/to/archive` accepts
the verified probe archive as input to this packaging step. The public C++ headers and
the replay observer need the selected SDK's JS headers and `XP_UNIX`.
The C headers `freej.h` and `freej_plugin.h` retain their C interface.

The process uses a persistent script owner thread. Live parsers share one
physical JSContext and each console, loaded show and native compatibility
global has its own realm. A frame or completed outer evaluation drains up to
two FIFO Promise jobs. A retired realm drops its jobs, and a nested evaluation
leaves the checkpoint to its caller.

### Calling FreeJ from native threads

Console evaluation, file loading and unloading are synchronous from native
callers. A command returns after the owner has evaluated it and run its outer
checkpoint. A native thread may call `stop()` while that evaluation is in
progress. A callback already executing on the owner can enter another parser
inline. A nested `run()` returns to the host servicing the enclosing call for
input, native polling and presentation, then enters the owner for script
callbacks. Other queued calls wait for this call chain to finish.

Native code using JSAPI directly enters the script owner explicitly. For
example, a consumer can examine the stable native global inside its callback.

```cpp
parser->with_owner([&] {
    JsRealmScope realm(*parser->global_runtime);
    JS::RootedObject global(parser->global_context, parser->global_object);
    // Inspect or evaluate against global here.
});
```

The same rule applies to controller listener contexts and show wrappers.
Create, read and release stack roots inside the callback. Keep a stack root
across a reset or unload by performing the operation inside that same callback.
Create and reset longer-lived persistent roots on the owner before destroying
their parser. Return native values or copied data to the caller. A thrown C++
exception propagates back to the caller of `with_owner`.

`Context::start_threaded()` runs a native frame loop using preloaded script
state. `Context::join_threaded()` waits for it and services SDL window work
when called on SDL's main thread. A synchronous native script caller on
that thread also services window events while it waits for the owner. A GUI embedding that manages its own loop
continues processing SDL events on that thread. FreeJ performs pending
window presentation and resize there. Software-only frames can finish while
the caller is waiting. The native frame worker releases its SDL thread-local
storage at exit.

Context destruction requests the worker to stop and joins it before releasing
the realms and destroying the physical JSContext on its owner. Destroy the
Context from its host after external calls have returned and any independent
native submitters have joined. The script owner exits at process shutdown.
FreeJ calls `JS_ShutDown` there when it initialized SpiderMonkey itself.
