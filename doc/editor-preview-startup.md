# Interactive preview startup measurements

Both `freej edit play PROJECT` and `freej edit preview PROJECT --screen`
enter the same player. Add `--timings` to record startup on stderr. Standard
output keeps its normal report/error format, including `--json`.

The monotonic origin is entry to the editor command dispatcher, before route
selection and option parsing. Process creation and dynamic-loader time are
outside this origin; the X11 harness separately measures process launch.

`first_picture_ms` is sampled immediately after the first successful
`SDL_RenderPresent`. It is emitted once, before the window title update and
before audio-device resume. A failed initialization, renderer or presentation
cannot emit that success marker. `present_monotonic_ms` and
`command_entry_monotonic_ms` expose the same steady clock for comparison with
Linux's independent `time.monotonic()` observer. These are local clock readings,
not UTC timestamps or a measurement of physical display scanout.

The startup line freezes the work completed through that presentation:

| Field | Scope |
| --- | --- |
| `load_project_ms` | Command entry through project loading and validation |
| `setup_ms` | Loaded project through player construction |
| `first_tick_and_present_ms` | First locate, evaluation, device prebuffer and presentation |
| `startup_probe_ms` | All media open/stream-info calls through first presentation |
| `startup_hash_ms`, `startup_hash_bytes` | Full source identity reads |
| `startup_index_ms`, `startup_index_frames` | Linear source video indexing |
| `startup_audio_ms` | Source audio validation and preparation, including first mix reads |
| `device_open_ms` | SDL subsystem, window, renderer and initial audio-stream setup |
| `first_decode_ms` | Source-picture reader time during the first composition evaluation |
| `first_evaluate_ms` | Whole first composition evaluation, including source-picture reads |

These are nested measurements. Probe work can occur inside indexing, source
audio work and picture reading. First decode is inside first evaluation; first
mix contains source audio work. Do not sum these fields as exclusive stages.
The final `play_profile` line preserves the existing cumulative counters,
including work performed after first presentation. It also reports probe time,
device-open time, command entry and total command lifetime on error.

`reload_picture_ms` is sampled after the first successful presentation of a
committed reload, relative to entry to the reload handler. Its accompanying
probe/hash/index/audio/decode fields are deltas for that reload. Refreshing the
old picture after a failed reload emits no reload success marker.

## Baseline behavior

The pre-change compatibility build at
`a2081310e7f13c6beb0aef6bfb91d66ce10d2cb7` completed the full native build/test,
installation, staging and distribution script on 2026-12-09. CTest executed
65 passing tests, with zero failures and two skips: the prepared effect provider
lacks `builtin:sleid0r_wipe-left` and `builtin:curves`. The long verification
test also explicitly skipped its optional over-2-GiB delivery case. All X11
playback tests, including the original H.264/FLAC long-form oracle, executed.

The unchanged startup path is dispatcher → shared `play_command` →
`load_project`/`load_sequence` → source `inspect` and verified full digest →
`scan_video` per source/stream in that load → source `validate_audio` → SDL
initialization and `Devices` → `Player::run` → `locate` → composition evaluation
and source picture readers → initial device PCM queue → `Devices::redraw` →
`SDL_RenderPresent`. The video index map is local to one sequence load; this
baseline has no persistent FreeJ video index.

The startup test uses a real source picture, paused at its first timeline frame,
on an isolated X11 software display. It captures picture pixels and compares the
independent window observation with the successful-present timestamp, then
steps, reloads and attempts a malformed reload. Disk audio is the working-device
control. An unavailable audio backend exits 2 with `playback_error` at
`initialize preview devices`. A working disk backend with an unopenable output
path exits 2 with `playback_error` at `open audio playback device`. Both failures
occur after media loading; neither presents a successful first picture. A failed
video driver remains a separate fatal control.

Run the focused checks from a configured playback-enabled build:

```sh
ctest --test-dir BUILD --output-on-failure --no-tests=error \
  -R '^(edit-play-startup|edit-play-long)$'
python3 tests/editor/test_play_startup.py BUILD/src/freej --output NEW_EVIDENCE_DIR
python3 tests/editor/test_play_long.py BUILD/src/freej --output NEW_LONG_DIR --repeats 1
```

Retained startup observations on the measurement host gave 320.008 ms for play
and 315.174 ms for screen preview on the short offset keynote fixture. The
independent window observations followed successful presentation by 10.442 ms
and 7.594 ms, respectively; captured pixels contained the intended source
picture. Reload-to-present was 212.832 ms and 212.870 ms. These single runs
establish instrumentation, not a performance comparison. Controlled H.264/AAC
short/long repeated measurements are recorded separately.

The retained original H.264/FLAC long fixture has 8,988 indexed video frames and
12,644,267 hashed source bytes. One source-bearing launch at sequence second 13
measured 667.827 ms through first presentation: 517.169 ms through project load,
87.230 ms setup and 63.428 ms first tick/presentation. Nested work counters were
304.968 ms indexing, 147.391 ms source audio, 27.969 ms hashing, 7.361 ms probing
and 2.838 ms first source-picture decoding. Indexing and source audio preparation
dominate this host's load; the picture decode itself does not. This retained run
used the existing per-file DONTNEED request, with residency evidence in its raw
row; a DONTNEED request alone does not establish a cold physical-storage read.

## Controlled H.264/AAC baseline

The reproducible benchmark is `tests/editor/benchmark_play_startup.py`. It
generates 12-second and 1,800-second MP4s using system FFmpeg 7.1.5: 96×54
H.264 at 5 fps, GOP 10 with B-frames, and 8-kHz mono AAC at 32 kbit/s. A red
marker covers only the first source picture. Both streams start at zero.
It retains generation commands, complete FFprobe output and an independent
FFmpeg RGB oracle. The benchmark copies and verifies earlier inputs with
`--fixture-root`, allowing later binaries to use exactly the same bytes.

| Input | Duration | Bytes | SHA-256 |
| --- | ---: | ---: | --- |
| Short | 12 s | 62,276 | `6a8d46cd1684c07628a005411e3b9d61ed0fdcd73972f43964d234acdc09068c` |
| Long | 1,800 s | 9,094,778 | `55f80b27d7182e0c09a79a8107353f96a9d45302ed0cd1ef4f1ff48f98ec2773` |

These runs were observed on 2026-12-09 on host `alpstein`, Linux x86-64
6.12.118+deb13-amd64. The filesystem is ext4 on `/dev/md3`; sysfs reports
RAID1 over `nvme0n1p4` and `nvme1n1p4`, with rotational flags zero. Physical
storage latency, physical display scanout and hardware audio were not measured.
The GNU compatibility Release build uses the prepared pinned SDKs, C++20 and
ccache. Its CXX flags are `-O2 -DNDEBUG` followed by Release's `-O3 -DNDEBUG`.
The measured executable SHA-256 is
`dfaedc0e9b0e985a4d149c1365536e8895dd1c3eabc614ae9dde6ae22d23b503`.

Each command used an isolated 640×480 Xvfb desktop, SDL X11/software rendering,
and the SDL disk audio driver writing to `/dev/null`. The canvas is 192×108;
start and pause are both `00:00:00`, so the observer can compare a stable first
source picture. All 96 observed upper-half picture regions matched the
independent FFmpeg RGB oracle exactly (maximum channel error zero).

For each command, media length and OS control, three repetitions each run:
first fresh process in a new XDG cache root → reload in that process → quit →
second fresh process using that same root → reload. Before every open and
reload, the benchmark independently applies per-file DONTNEED or a full preread,
then samples `fincore`. There is no global host-cache flush. DONTNEED rows had
zero resident source bytes; preread rows had 65,536 short or 9,097,216 long
resident bytes (page-rounded). This controls page residency, not controller,
device or userspace buffering.

FreeJ cache state, OS residency and process history are separate raw columns.
Every isolated FreeJ cache root remained empty, including after a prior open.
Every short operation hashed 62,276 bytes and scanned 60 frames; every long
operation hashed 9,094,778 bytes and scanned 9,000 frames. A populated FreeJ
video-index cell is unavailable in this baseline because the implementation
does not exist. Repeated processes and reloads must not be labelled index hits.
Mesa's driver cache uses a separate directory, held across each matrix, so its
files are not mistaken for FreeJ indexes. The first short open in each command
matrix took about 136 ms; later opens were typically 75–80 ms. That setup
outlier remains in the raw rows and ranges.

The table gives median milliseconds (minimum–maximum), three repetitions per
cell. Process 1 starts with a new cache root; process 2 follows the first process
while OS residency is reapplied. Each reload is relative to the reload handler's
request, rather than process startup.

| Input / OS / process | Preview open | Preview reload | Play open | Play reload |
| --- | ---: | ---: | ---: | ---: |
| Short / DONTNEED / 1 | 77.6 (76.8–136.3) | 14.6 (14.1–15.6) | 79.4 (76.0–136.4) | 13.9 (13.5–14.2) |
| Short / DONTNEED / 2 | 75.9 (75.8–76.4) | 13.6 (13.2–13.7) | 78.0 (76.8–80.1) | 13.7 (13.4–14.9) |
| Short / preread / 1 | 77.6 (74.9–78.9) | 14.3 (13.2–14.8) | 76.4 (75.9–78.2) | 14.1 (13.8–14.6) |
| Short / preread / 2 | 75.4 (75.3–75.5) | 13.9 (13.9–15.0) | 76.2 (75.5–78.5) | 14.5 (14.1–15.0) |
| Long / DONTNEED / 1 | 527.0 (525.9–529.7) | 468.0 (467.5–468.6) | 526.9 (525.0–531.8) | 464.5 (464.1–466.1) |
| Long / DONTNEED / 2 | 527.9 (527.6–528.4) | 466.6 (465.2–470.8) | 525.2 (524.5–526.4) | 465.1 (464.8–466.1) |
| Long / preread / 1 | 527.8 (525.3–561.0) | 465.2 (460.6–466.7) | 523.9 (522.7–528.1) | 463.4 (463.0–477.2) |
| Long / preread / 2 | 525.0 (523.7–526.0) | 462.1 (459.0–462.6) | 525.9 (525.5–526.0) | 466.2 (464.9–466.8) |

Across the 12 long fresh-process preview opens, nested median work was 301.0 ms
indexing, 133.5 ms source audio, 19.1 ms hashing, 10.1 ms probing, 61.2 ms device
setup and 2.7 ms first source-picture decode. The total median was 527.3 ms.
OS page residency makes little difference for these small inputs on this host;
no storage-speed or index-hit improvement is claimed.

The [baseline CSV](editor-preview-startup-baseline.csv) retains all 96 numeric
rows, including original UTC times, separate observer timings, stage counters,
hash bytes and scan counts. In its `first_decode_ms` column, reload rows contain
the measured reload source-picture-reader delta. Device-open time is initial
startup only; its reload cells are empty because this fixture retains the same
device format. Full JSON rows, exact commands/environment, source MP4s,
screenshots, stdout/stderr and build identity remain in the assigned evidence
directory for the later comparison milestone.

From a configured SDK environment, reproduce with new output directories:

```sh
python3 tests/editor/benchmark_play_startup.py BUILD/src/freej \
  --output EVIDENCE/preview --expect-scans --repeats 3
python3 tests/editor/benchmark_play_startup.py BUILD/src/freej \
  --output EVIDENCE/play --fixture-root EVIDENCE/preview \
  --expect-scans --repeats 3 --verb play
```

For a future cache-enabled binary, use the retained fixture root and omit
`--expect-scans`; keep the same backend, build profile, start/layout, source
hashes and OS controls. Inspect actual cache outcomes before classifying hits.
