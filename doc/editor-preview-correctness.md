# Interactive preview correctness matrix

Run these checks from a playback-enabled build with the repository's prepared
SDK environment. Linux screen checks require Xvfb and libXtst; a collected or
skipped screen test does not establish playback correctness.

```sh
ctest --test-dir BUILD --output-on-failure --no-tests=error -V \
  -R '^(edit-preview-matrix|edit-probe|edit-play|edit-play-long|edit-play-layouts|edit-play-approval|edit-review-identity|edit-video-index-format|edit-video-index-publication|edit-video-index-reload|edit-barrier|edit-preparation-progress|edit-preparation-deadline|edit-preparation-dummy-screen|edit-play-startup|edit-play-progress|edit-play-progress-rendering|edit-play-audio-output|edit-play-audio-transport)$'
```

`edit-preview-matrix` generates CFR, VFR, H.264 with B pictures, and H.264 with
nonzero presentation timestamps. FFprobe verifies the intended fixture
properties and supplies presentation timestamps and the final duration.
Independent FFmpeg linear decoding supplies RGB bytes. Two timeline clips
omit two source frames at their cut; the oracle maps each timeline time to
the source presentation interval independently of FreeJ's index reader.

The test opens real `preview PROJECT --screen` windows for all four media
types, plus `play PROJECT` for the B-picture input. Every timeline frame is
stepped and compared exactly, then the last frame is clamped and a backward
seek crosses the cut to the first frame. The comparison hashes the 280×100
picture region at (20,100), leaving titles and the player status strip outside
the source-picture oracle. Separate title/layout tests cover those overlays.

Each input/entry case starts with a unique empty FreeJ cache. Startup counters
must prove a scan and no memory/disk hit. A title edit and same-process reload
must prove a memory hit and zero scanned frames. A fresh process after that
title edit must prove a disk hit and zero scanned frames. The source picture
oracle is repeated through all three tiers. Verbose output retains source
hashes, source/timeline frame mappings and observed region hashes. The fixture
and decoding commands live in the test, so the matrix can be regenerated.

| Coverage | Executable checks and oracle |
| --- | --- |
| CFR/VFR, B pictures, offset PTS, cuts, first/last, step/back-seek, title reload/fresh process, scan/disk/memory | `edit-preview-matrix`: independent FFmpeg timestamps/RGB; actual SDL X11 window; explicit tier counters |
| Complete index fields, rational intervals, final duration, preceding-GOP anchors, two video streams | `edit-video-index-format`: byte-layout oracle, scanner/loaded field equivalence, linear picture decode |
| Missing/corrupt/incompatible/unusable store; publication interruption and concurrent readers/writers; replaced/rewritten source | `edit-video-index-publication`: known fixture RGB, verified digest, deterministic owned gates, cleanup and scan/hit assertions |
| Immutable reload, bounded retention, title/trim/effect/layout edits, invalid reload preserves old picture/controls | `edit-video-index-reload`: known fixture pixels, object identity, counters, actual play/preview windows |
| Long offset H.264/FLAC, source trims, seeks, PCM continuity and sync | `edit-play-long`: independent system FFmpeg decode/filter oracle and captured SDL disk PCM |
| Audio-reactive opacity and geometry cues, pause/step/seek/resume/end/restart, format reload/failure/recovery | `edit-play-audio-transport`: eight entry/device/startup-tier cases, asserted scan/disk opens and memory reloads, independent lossless source markers, offline composed-picture reference, real disk/failing output, PCM marker within 120 ms |
| Device-init/open failure; silent project; invalid video/media/project; stdout protocol | `edit-play-audio-output`, `edit-play-startup`: real backend failures, warning/order and error-envelope assertions, successful-present markers |
| Plain/TTY progress, counts, warm tier messages, live blocked feedback | `edit-play-progress`, `edit-play-progress-rendering`: pipes/PTY and actual loop counters |
| Slow advancing work vs frozen work, explicit cancellation, worker settlement, no partial publication | `edit-barrier`, `edit-preparation-progress`, `edit-preparation-deadline`: controlled gates and bounded waits |
| Reported dummy-audio spelling, verified SDL3 spelling, pre-window and first-picture delays, structured timeout | `edit-preparation-dummy-screen`: actual generated Quantum Landscape screen command, timestamps and live pipe observations |
| Public probing, layout/approval and source-identity contracts | `edit-probe`, `edit-play-layouts`, `edit-play-approval`, `edit-review-identity` |

The SDL disk backend is a working output control, not a physical audio device.
Its captured PCM and presentation hooks establish software sync within the
stated tolerance; hardware latency and physical display scanout remain
unmeasured. Controlled tests release and settle owned processes on failure.
The generated Quantum Landscape fixture does not establish the cause of the
unavailable field project incident.

Startup wall-clock comparisons and their separate OS-residency controls are
documented in [the startup report](editor-preview-startup.md). Deterministic
frame/tier assertions belong in CI; wall-clock speed thresholds do not.

## Observed acceptance run

On 2026-12-09, the GNU compatibility Release build executed all 19 selected
CTest identities above: 19 passed, zero failed, zero skipped. The new screen
matrix executed 15 media/entry/tier cases and 405 exact image-region
comparisons. The subsequently expanded audio-transport test passed all eight
entry/device/startup-tier cases, each with 11 composed-picture snapshots and
asserted memory reloads. All four working-device cases reproduced the same
initial PCM marker digest; picture/PCM marker differences were 2.667 ms against
the existing 120 ms tolerance. All four silent cases emitted one warning and
performed zero device-only mixing/queueing/clock reads. Failed reloads retained
usable pictures and transport in both states. These are focused results; the
whole-milestone playback-enabled full gate is a separate acceptance requirement.
