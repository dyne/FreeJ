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

## Controlled before/after comparison

The 2026-12-09 comparison repeats both routes on the same host and exact MP4
bytes listed above. The reference is a fresh build of the instrumented L1
commit `8e8f21979b2035aeb0fb345549556690194fb3b7`; the candidate contains L2–L5
through `9c8b0a4bf06f63cba162619a7ba1d603f540c2ef`. The earlier baseline CSV,
original executable and retained measurements were preserved. A fresh reference
was built because the original executable dynamically loads `libfreej`, whose
original measured hash was not retained. The new reference came from an exact
Git archive of L1, with independently recorded executable and library hashes.

Both builds use the same prepared GNU SDKs, GCC 12, compatibility profile,
C++20, CPU acceleration disabled, and `-O2 -DNDEBUG` followed by Release's
`-O3 -DNDEBUG`; the compiler/profile/flags were compared directly. This measures
the complete L2–L5 startup change, including progress and device handling, rather
than estimating an isolated index-only effect.

| Build | Executable SHA-256 | `libfreej.so.1.0.0` SHA-256 |
| --- | --- | --- |
| L1 reference | `de1312ccf18a4709de50d537b94f1e32a41d6b7b27a2a4b5ff5c2836a22e5749` | `56d125f8efa3ffb5238be74542646630a89f226b5233d04eb2d75516866d14e4` |
| L2–L5 candidate | `f92c0741332a15102f6c447e556f26c5cb830405b52b346d8003b05bdfeb30e7` | `aa1e8c6dd193f452059d5eb49813d5177b54dc19842ecd83fa7a344103f38887` |

The filesystem was rechecked: ext4 on `/dev/md3`, RAID1 over `nvme0n1p4` and
`nvme1n1p4`, both reporting rotational=0. Xvfb remains 640×480×24, the canvas
192×108, SDL X11/software rendering and SDL disk output to `/dev/null`. The
player starts paused at zero. Each matrix has a separate Mesa cache, so its
first-open setup outlier remains visible. Runs were sequential in the order
reference-preview, candidate-preview, candidate-play, reference-play. CPU
frequency, host contention, controller/device caches, physical audio and display
scanout were not controlled; host load averages and UTC run intervals are
retained in the metadata.

The new runs add the same real title to both builds and change only that title
and revision on reload. The independent first-picture oracle excludes its
lower-picture region. This title work makes the new reference slightly slower
than the historical no-title baseline; only the newly paired rows are used for
the before/after percentages. All 192 main observations had maximum RGB channel
error zero against the independent FFmpeg first-picture oracle.

Three repetitions per media/OS/route cell each perform a fresh process in an
empty FreeJ root, title reload, quit, a second fresh process using that root,
and another title reload. Before every operation the harness reapplies per-file
DONTNEED or preread. Every DONTNEED observation measured zero resident source
bytes; every preread observation measured 65,536 short or 9,097,216 long bytes
with `fincore`. There was no global cache flush. OS residency and FreeJ cache
state remain independent columns. Residency measurements cover the source MP4;
index-file, library, font and driver residency were not independently controlled.

The reference always scans (60 short or 9,000 long frames), including reloads;
its FreeJ root stays empty. Candidate process 1 proves one scan/build, process 2
proves one disk hit, and every reload proves one memory hit. Disk and memory
hits scan zero frames. These are assertions on actual timing counters, not
inferences from a populated directory. Thus process 2 also measures a fresh
disk hit after a title edit. Candidate source identity still reads the complete
media twice on every operation: 124,552 short or 18,189,556 long hash bytes,
versus 62,276 or 9,094,778 in L1.

The table gives median milliseconds (minimum–maximum), **L1 → candidate**,
with three repetitions per cell. Process 1 is scan → scan; process 2 is scan →
disk. Both reload columns are scan → memory.

| Input / OS / process | Preview open | Preview reload | Play open | Play reload |
| --- | ---: | ---: | ---: | ---: |
| short / DONTNEED / 1 | 83.0 (82.7–144.9) → 95.6 (90.5–177.3) | 19.1 (18.2–19.5) → 12.1 (11.6–12.4) | 82.6 (81.3–140.1) → 89.2 (87.9–148.2) | 19.1 (18.6–20.2) → 11.7 (10.8–11.8) |
| short / DONTNEED / 2 | 81.3 (81.1–82.2) → 81.0 (80.2–81.1) | 18.2 (18.2–18.9) → 11.2 (11.0–11.3) | 81.6 (81.2–81.7) → 81.4 (79.4–81.5) | 19.2 (18.9–19.6) → 11.4 (11.2–11.8) |
| short / preread / 1 | 81.9 (80.0–82.3) → 91.0 (87.6–97.4) | 18.9 (18.3–19.1) → 11.3 (11.1–11.5) | 80.9 (80.1–81.6) → 89.2 (88.6–89.6) | 18.7 (18.6–19.1) → 11.3 (11.2–11.3) |
| short / preread / 2 | 81.8 (81.6–82.4) → 79.2 (78.6–79.9) | 18.6 (17.9–19.1) → 11.7 (10.8–12.2) | 81.0 (79.7–81.5) → 80.9 (78.9–81.2) | 19.4 (18.4–19.6) → 11.1 (11.0–11.3) |
| long / DONTNEED / 1 | 531.9 (531.8–533.5) → 581.7 (579.3–589.9) | 471.2 (471.1–474.3) → 182.3 (181.3–182.8) | 529.1 (527.4–533.7) → 577.5 (575.7–584.0) | 475.7 (472.0–475.8) → 183.9 (182.6–185.3) |
| long / DONTNEED / 2 | 536.6 (534.1–537.8) → 254.9 (254.5–257.3) | 472.2 (469.7–473.2) → 182.7 (182.7–186.2) | 529.4 (528.7–539.2) → 255.6 (255.1–258.8) | 473.2 (469.9–478.0) → 183.1 (182.3–185.0) |
| long / preread / 1 | 533.2 (532.4–536.0) → 581.3 (576.6–588.2) | 470.2 (465.8–481.9) → 181.5 (179.6–181.5) | 527.4 (525.3–527.6) → 582.0 (571.0–584.4) | 470.4 (465.1–474.2) → 181.2 (180.9–181.6) |
| long / preread / 2 | 530.9 (529.6–532.0) → 253.4 (252.9–253.6) | 470.9 (468.0–472.3) → 181.9 (180.5–182.1) | 527.9 (526.7–534.4) → 252.8 (251.3–254.6) | 472.3 (469.3–474.0) → 187.8 (180.4–188.9) |

Long disk-hit opens improved 52–53%, and long memory reloads 60–62%, across
these matched cells. Their before/after ranges do not overlap. Short disk opens
are mostly unchanged at this resolution; short memory reloads save about 7–8 ms.
Cold FreeJ opens regress: long medians rise about 48–55 ms (9–10%), and short
medians about 7–13 ms. This is a reuse improvement with a first-open cost.

## Remaining work and cold-open investigation

The following nested stage medians use the long, preread, process-2 cells.
Reloads retain the existing device format, so no reload device-open duration is
reported. `index_ms` measures scanning; cache parse/validation/publication work
is elsewhere in project-load time. A zero scanner duration is not zero cache
lookup cost. Probe is nested in other stages, and decode is inside evaluation;
do not sum this table as exclusive elapsed time.

| Route / build / operation | Present total | Probe | Full hash | Scan | Source audio | Device open | First decode |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Preview / L1 / open | 530.9 | 9.9 | 18.0 | 300.3 | 133.8 | 62.2 | 2.8 |
| Preview / candidate / disk open | 253.4 | 7.9 | 35.9 | 0 | 134.8 | 62.4 | 2.8 |
| Preview / L1 / reload | 470.9 | 9.6 | 17.8 | 302.4 | 136.3 | — | 1.8 |
| Preview / candidate / memory reload | 181.9 | 5.9 | 35.7 | 0 | 135.5 | — | 1.7 |
| Play / L1 / open | 527.9 | 9.6 | 18.0 | 298.7 | 132.7 | 62.1 | 2.9 |
| Play / candidate / disk open | 252.8 | 8.1 | 36.2 | 0 | 134.7 | 62.0 | 2.8 |
| Play / L1 / reload | 472.3 | 9.5 | 18.9 | 303.6 | 136.5 | — | 1.8 |
| Play / candidate / memory reload | 187.8 | 6.0 | 36.4 | 0 | 140.9 | — | 1.8 |

The extra full source verification explains about 18–20 ms of long startup
cost. A separate diagnostic repeated the candidate preview matrix with a
test-only observer around the real cache-file `fsync`; it did not skip or alter
the call. All 48 diagnostic picture/tier observations passed. Six publication
calls per media measured medians of 6.089 ms short (6.006–13.212) and 21.571 ms
long (20.777–33.738). This establishes a publication cost in addition to the
extra hash; both account for much of the cold regression. Serialization,
integrity checks and other startup changes were not separately timed, so the
remaining difference is not assigned to a specific operation. Diagnostic rows
are separate from the 192 main comparison rows.

Source audio still costs roughly 134–141 ms: about 53% of long disk-hit startup
and 75% of these memory reloads. Full hashing remains about 36 ms. The current
`load_sequence` calls `validate_audio` for each audio clip; `decode_audio` reads
through the source, builds `AudioIndex`, and validates converted samples in the
selected range. It does this again after title-only reloads.

A follow-up could evaluate immutable source metadata keyed by verified content,
absolute audio stream and decoder/validation compatibility: exact PTS and
de-rounded begin/sample grid, samples/rate, per-block skip/discard, minimum
sample rate, independence, decoded bounds and codec-discard summary. It would
also need to preserve layout/clock checks, finite-PCM validation for each
selected trim, source-change handling and complete-entry integrity. AAC is not
an independently seekable frame codec in the current `AudioRangeReader`; cached
metadata alone must not be treated as permission to bypass priming/replay or
change the PCM oracle. No audio cache or audio behavior change is implemented.

The [comparison CSV](editor-preview-startup-comparison.csv) retains all 192 raw
rows, commands, environments, full hashes, hit tiers, counters, UTC times,
residency evidence and independent picture hashes. The
[comparison JSON](editor-preview-startup-comparison.json) retains fixture
generation/probe commands, build/loader identities, all grouped stage medians,
ranges and median absolute deviations, plus the separate `fsync` observations.
Empty CSV cells mean absent/inapplicable fields. The original
[historical baseline CSV](editor-preview-startup-baseline.csv) is unchanged.

Reproduce the new matrix in a configured SDK environment with new output roots:

```sh
# Build REFERENCE from exact L1 commit 8e8f219, CANDIDATE from the implementation,
# with the same playback-enabled compatibility SDK/compiler/Release flags.
python3 tests/editor/benchmark_play_startup.py REFERENCE/src/freej \
  --output EVIDENCE/performance-before-preview --fixture-root RETAINED_L1_PREVIEW \
  --title-edits --expect-scans --repeats 3 --verb preview
python3 tests/editor/benchmark_play_startup.py CANDIDATE/src/freej \
  --output EVIDENCE/performance-after-preview --fixture-root RETAINED_L1_PREVIEW \
  --title-edits --expect-index-reuse --repeats 3 --verb preview
python3 tests/editor/benchmark_play_startup.py CANDIDATE/src/freej \
  --output EVIDENCE/performance-after-play --fixture-root RETAINED_L1_PREVIEW \
  --title-edits --expect-index-reuse --repeats 3 --verb play
python3 tests/editor/benchmark_play_startup.py REFERENCE/src/freej \
  --output EVIDENCE/performance-before-play --fixture-root RETAINED_L1_PREVIEW \
  --title-edits --expect-scans --repeats 3 --verb play
```

If the retained media are unavailable, omit `--fixture-root` on the first run
and use that output as the subsequent fixture root; compare its hashes with
those above before treating it as the same-media reproduction. Archive each
`rows.json`, `identity.json`, `input.json`, stderr/stdout and screenshots before
summarizing. Use the deterministic tier/picture assertions in CI; wall-clock
thresholds are observations under these conditions, not universal guarantees.
