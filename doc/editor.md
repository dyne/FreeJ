# Local exact editing

The installed `freej edit` commands run headlessly before live context startup.
They need no display, audio server, network service, project scripts or system
`ffmpeg` executable. They use the profile's pinned FFmpeg libraries. The existing
live invocations keep their defaults.

```
freej edit probe interview.mov --json
freej edit probe interview.mov --json --video-stream 0 --frames 100:150
freej edit validate project.json --json
freej edit explain project.json --frame 0 --json
freej edit render project.json -o reference.mkv
freej edit preview project.json -o preview.mkv --scheduler timeline
```

Exact preview and render default to `timeline`; an explicit `--scheduler timeline`
selects the same policy. Both create a lossless A/V artifact for the project's
declared interval, without display pacing. Trim that interval to make a short
preview. Results identify the command and effective scheduler. Explicit `live`
is rejected before opening the project or admitting an output destination.

Interactive movie playback uses `freej --scheduler live clip.mov` or
`freej --scheduler timeline clip.mov`. Existing invocations and native `Context`
entry points default to live. Live keeps independently paced layers and presents
the latest available picture. Timeline selects one local regular movie at its
native dimensions, uses `-f` as its rational output cadence (25 by default), and
waits for the completed picture/PCM interval before presenting. Its presentation
uses the existing FPS/display clock; slow preparation never skips timeline ticks.
SDL and software screens consume the same native raster. Timeline playback ends
at the movie's displayed EOF. The prepared PCM remains available to in-process
consumers; these startup controls do not add an audio-device output route.

Policy belongs to the owning playback session and is immutable after startup.
Live camera/device inputs, multiple independently paced layers and Processing
shows require live. A timeline startup may load a JS controller script, but
adding live layers produces a capability error instead of silently ignoring
them. The saved project format continues to exclude scripts.

To roll back, stop playback, then launch `freej --scheduler live clip.mov` with
the same movie, or resume the original live-show command. No preference is
persisted and no media/project is rewritten. Session shutdown releases clocks,
jobs, leases and native controller registrations. Existing live exit status and
JS/controller behavior are retained; completed timeline playback returns zero.

Every command result is one JSON object on stdout. FFmpeg diagnostics go to
stderr. Success has `ok: true`; errors have `ok: false` and an `error` containing
`code`, `field` (a JSON Pointer where applicable) and `message`. Invalid input
returns 2. Unexpected internal failures return 3. Distinct codes include
`invalid_request`, `invalid_json`, `unsupported_version`, `media_error` and
`unavailable_capability`. No output media is created by probe or validate.

Probe lists **all** container streams with stable stream IDs, absolute stream
indices, decoder availability, original time bases and starts. Video metadata
includes dimensions, sample aspect, display-matrix rotation in degrees
counterclockwise and color range/matrix/primaries/transfer. Unknown values stay
explicit. Audio includes source rate, channel count and codec padding metadata;
no audio streams means absent audio. Asset identity is SHA-256 of the file bytes.
A requested frame range returns actual decoded presentation-order indices,
original PTS and displayed intervals on the source clock. It does not derive
positions from a floating frame rate. A source without exact timestamps or a
known last-frame duration is an unavailable capability for exact editing.

The installed `editor/editor-project.schema.json` describes version 1, with a
matching `editor/editor-example.json`. Copy the example beside your own asset
and adjust its geometry, cadence, stream indices and range using probe.
The example's `interview.mov` is a placeholder for your local asset.

Version 1 has one asset, one video track and one clip. Entity IDs are globally
unique, nonempty strings; clip references resolve by ID. Asset paths resolve
relative to the project file, even when the process runs from another directory.
Only local regular files are accepted and FFmpeg protocols are restricted to
`file`. Unknown fields, duplicate JSON object keys and unsupported versions are
rejected. Documents are limited to 4 MiB and 64 nested JSON values.

`video_stream` and `audio_stream` are absolute container indices. `audio_stream:
null` explicitly omits audio; selecting a nonexistent stream is invalid, and
selecting a stream whose decoder is missing reports an unavailable capability.
The output audio sample rate and canvas dimensions are explicit.

All rational values use integer `num` and positive integer `den`; cadence is
pictures per second (maximum 240). Frame ranges are half-open presentation-order
indices: `[100,150)` contains 50 source pictures. Time ranges use `unit: "time"`
and rational `start`/`end` in **original source seconds**, preserving stream
offsets. They must be nonempty and within the displayed source intervals.
Validation returns the unchanged declarative document and resolved identity,
first/exclusive-end frame, start/end and duration. The schema describes shape;
the CLI also checks stream availability, references, ranges and rational bounds.

`explain --frame N` addresses a zero-based **output** frame. Output tick N starts
at the rational time N/cadence and ends at the next tick, clipped to the project
duration. Its picture is the source presentation interval containing that start
time. Low-rate/VFR pictures are held until the next output tick selects a new
source picture; a source interval shorter than the output cadence may receive no
output sample. Source picture count and output frame count are reported
separately. Time-entry boundary holds are intersected with the requested source
interval, and validation reports both clipped boundary holds.

The explanation identifies the asset digest, clip, original source frame/PTS/time
base, selected hold, output interval and a SHA-256 of decoded RGB24 pixels. The
picture is actually decoded after seeking to an earlier random-access point,
draining/reordering as needed and matching the linear presentation index.
`video.seek` records the requested seek PTS, first decoded PTS and decoded frame
count. RGB conversion uses bit-exact bicubic conversion. This is a source picture
diagnostic; canvas transforms are applied by the later composition path.

Audio explanations contain an exclusive output sample span and source PCM spans
with original decoded PTS/time base, decoded-frame sample offset, source sample
indices, first/last channel values and canonical interleaved float32 little-endian
PCM hashes. A delayed stream has no source span before its audible start; that
uncovered output interval is silence. Codec skip/discard metadata is consumed
once and reported explicitly. Continuous audio packet clocks coarser than one
sample are reconstructed from sample counts when PTS differs by at most one
container tick; larger jumps retain gaps. Sample-resolution clocks retain even
one-sample discontinuities.

The output-rate sample grid retains the selected stream's rational start. A
boundary at source time T uses ceil((T - audio_grid_origin) * output_rate).
Output sample indices subtract the same absolute position at the clip start.
Adjacent cuts consequently share a boundary instead of separately rounding up
their durations. `first_sample_phase` reports the sub-sample offset between the
requested cut time and its first sample instant. Output sample count is the
difference of these absolute boundaries. For example, 30 frames at 30000/1001 fps
and 48 kHz contain 48048 samples, including when cut into [0,13) and [13,30).

## Lossless reference extraction

Reference rendering uses a per-context composition request containing the saved
revision, seek epoch, output frame, rational output interval and exact audio
sample span. The serial engine scheduler resolves every participating source
and parameter snapshot before preparation, holds immutable contributions, and
composites views in their declared bottom-to-top order. Presenting a second
software viewport consumes the same completed request without advancing its
sources. Output time in seconds is supplied separately from original source
time to temporal filters. Picture generations describe storage lifetime only.
The installed project format remains single-clip; the engine's contribution
interface supports multiple sources and views without expanding that format.

Preparation admits one request per context, with no pending-request queue.
Independent sources use at most the configured worker count (render uses four;
the serial reference uses one). A busy context returns explicit backpressure.
Completed ticks held by consumers count against a configurable lease limit
(eight by default); capacity errors leave those immutable ticks intact.
Each contribution carries the complete request identity and matching PCM span.
Composition and PCM mixing use declared source order, regardless of worker
completion order. Export reads both picture and PCM from that completed tick.

Cancellation is cooperative: blocking source adapters must observe the stop
token and preparation deadline, and all admitted workers settle before an
evaluation returns. The local-file adapter checks decoded packets/frames and
uses FFmpeg's interrupt callback. Scheduler waits hold no layer, list or JS
locks. A seek or failed partial preparation invalidates temporal history;
stateful sources reset and replay from frame zero using the rational evaluator,
with a replay-count limit and the same deadline. Stateless file decoding resets
its held-picture cache and seeks from a known decoder access point.

Missing input defaults to an explicit gap or EOF error. An engine source may
declare transparent picture/silent audio gaps or an EOF picture hold; a hold
requires a preceding completed picture in the same continuous epoch. The
single-clip file project retains its existing strict displayed-interval checks
and delayed-audio silence. Live devices continue on the existing live policy.

Both Linux profiles built with the current movie SDK recipe provide Matroska,
FFV1 level 3 and interleaved IEEE float32 little-endian PCM. Render reports JSON
on stdout; `--json` is optional for this command. No external encoder process is
started. The pinned SDK enables only the `ffv1` and `pcm_f32le` encoders and the
`matroska` muxer; programs, avfilter and the remaining encoders/muxers stay
disabled. The live recording entry points retain their existing behavior.

The reference format is an 8-bit SDR source picture converted to the evaluator's
canonical RGB24 raster, stored losslessly as FFV1 BGR0 with square pixels.
PCM preserves the evaluator's decoded float32 channel samples exactly. The
fixture format uses RGB24 source pictures and 48 kHz signed 16-bit PCM, whose
samples are exactly representable in float32. Source decoder/color conversion
precedes the lossless reference codec. Canvas dimensions must match the source;
rotation, non-square pixels, HDR and greater-than-8-bit sources fail with a
capability error. The selected source audio rate must match the declared output
rate, with 1–8 channels. Resampling and canvas transforms belong to later
composition/mixing features. `audio_stream: null` produces a video-only file.

Output pictures use the same tick resolution as explain, and PCM uses the same
absolute sample boundaries and retained phase. Missing source samples become
silence. Encoder clocks preserve rational ticks internally; Matroska's pinned
muxer stores timestamps in milliseconds. The JSON result discloses this quantum.
Independent verification allows up to one millisecond of container timestamp
rounding while requiring exact frame and sample counts/bytes. A final picture
interval below that precision, or a rational clock outside the encoder's integer
bounds, is rejected rather than silently extended.

Render writes a private sibling `.NAME.freej-*` file and drains/closes both
encoders and the muxer before publishing with an atomic rename. It verifies the
source digest again before publication. Bad destinations, source/project aliases,
capability failures and errors leave an existing destination intact. The CLI
handles SIGINT/SIGTERM by cancelling and removing its temporary file; the
in-process API accepts a cancellation callback without installing signal
handlers. Cancellation is checked again after the completed file is synced and
closed. The final publication decision briefly blocks SIGINT/SIGTERM and checks
already pending signals before admitting the atomic rename. Signals arriving
after that decision are deferred across publication; a committed delivery is
reported as successful. An untrappable termination can leave an unpublished sibling temporary
file. Publication replaces the destination with a completed private-mode file;
it does not preserve the old file's mode or owner.

Tests declare `/usr/bin/ffmpeg` and `ffprobe` as test-only tools for independent
fixture generation/decoding; they are never runtime editor dependencies.
