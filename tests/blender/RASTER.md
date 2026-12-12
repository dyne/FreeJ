# Native raster contract

`RasterSession` is private integration code. All native layers share one
designated graphics thread, one EGL context and renderer. Each session has its
own scene and offscreen RGBA8 target with depth. That thread constructs, updates
and destroys all graphics resources. Resizing changes only a session's target.
Scene commands and rendering run in the same queue. Callers wait
without holding a Layer or viewport lock. Returned frames own their straight
ARGB pixels; filters must receive a separate writable copy. The native Layer
uses FreeJ's existing publication/frame leases and compositor.

The fitted view looks along -Z from +Z, centered on the axis-aligned bounds of
the transformed model at rest. A bounding sphere encloses those bounds. A
45-degree vertical perspective, the narrower horizontal/vertical half-angle
and a 10% sphere margin determine distance. Near/far bracket that distance by
1.2 radii (near is at least .001). Empty bounds use a unit sphere. Resize refits
the captured rest bounds; animation and controls never refit them.

Selecting an imported camera uses its source node's evaluated world matrix,
including parent transforms. Perspective uses glTF `yfov`, `znear`, optional
`zfar` (otherwise infinite), and its explicit `aspectRatio` or the current
output aspect when absent. Orthographic `xmag` and `ymag` remain unchanged on
resize, so output aspect may stretch the image, as glTF defines. Projection
matrices are constructed explicitly, rather than relying on loader defaults.

Selected-scene punctual lights attach to their source nodes and evaluate with
those nodes. Directional and spot lights point down local -Z; point/spot use
inverse-square decay, authored range and spot cone angles. Only scenes without
punctual lights receive the neutral preview rig: a white sky/white ground
hemisphere of intensity .6 and a white directional light of intensity 2 from
world +Z toward the origin. This is a material-preview fallback, not Blender's
world/environment shader. Both modes clear to transparent black.

`blender-layer-pixels` runs on explicitly selected software Mesa. Its Python
fixture adapter changes only GLB metadata, retaining the actual Blender mesh,
UV, normal and image bytes. The C++ CPU oracle projects independently specified
fixture vertices using scalar camera equations, tests interior/exterior pixels
away from a two-pixel raster edge band, checks known nearest texture colors,
moves a camera parent and a mesh, and tests both 4:3 and 2:1 outputs. It also
reverses the known light, compares depth-overlapping red/blue geometry, and
passes the original half-transparent red mark through real Layer publication,
SDL SRCALPHA composition and the existing Invert0r filter. Retained leases and
renderer input must remain unchanged after repeated filtering.

The test needs an existing Invert0r provider. Bundled builds discover it
normally. Directory builds can set `FREEJ_BLENDER_TEST_INVERT` to its module;
when present, the configured `FREEJ_FREI0R_BUNDLE/modules/invert0r.so` supplies
the compatibility test. Missing providers fail with a named diagnostic.

## Native requests and publication

`BlenderLayer` is registered only with the feature enabled, through the ordinary
Layer factory. Context dispatch accepts `.glb` case-insensitively. Native factory
construction permits Mesa software EGL only when `LIBGL_ALWAYS_SOFTWARE=1` is
explicitly selected; native embeddings can also pass `allow_software=true`.
An unavailable context is an observable open error that preserves an existing
scene. Two native layers use the same actual EGL context and graphics owner,
with independent target sizes and source generations.

Each layer has a coalescing dispatcher and the ordinary 25 Hz Layer worker.
The graphics owner atomically validates and applies a complete sparse control
snapshot, clears absent overrides and evaluates the pose exactly once per
request. Immediate single-part Scene APIs keep their immediate evaluation.
`blender-snapshot` verifies sparse/cleared snapshots, rejected snapshots leaving
pose and evaluation count unchanged, and the immediate API. Native rendering
checks the per-request count, including a 204-node fixture.
Every request copies one host-clock transport time, controls revision, source
generation, camera, controls and target dimensions. There is one waiting request
per layer, alongside at most one in flight. New live work replaces older waiting
live work; an exact waiting request retains priority within its own epoch and
session. Clip selection replaces obsolete exact work from an old timeline, so
a paused new clip redraws even without a Layer worker. Edits arriving behind it
schedule the next eligible frame. The viewport can repeat the last published
frame on its own cadence. Paused controls and camera changes schedule a redraw
without advancing the frozen time, even with the ordinary worker stopped.

Native and Scene transport use the same clock mapping. Render evaluation at a
captured time preserves the live anchor. The source stamp records that sampled
time, rather than reading the clock again after GPU work. An exact `seek(seconds)`
starts a new timeline and returns only after its filtered pixels are in FreeJ's
ordinary immutable frame store, or reports cancellation/error. Seek, successful
open, resize and close invalidate old work. Layer's final publication predicate
runs after feed/filter/copy; the matching commit acknowledgment runs after the
frame store publishes, under the same Layer lock used to invalidate timelines.
This also fences producers already inside a filter when an operation begins.
Renderer waits never hold Layer or viewport locks. Filter input is copied from
the retained immutable render result before each publication.

A resize owns its changing state through both its epoch and session identity.
Open and clip selection refuse while that state is active, preserving the
source, transport and published frame. A staged open rechecks its captured
dimensions before replacing the source, including closed-layer initialization
that changes geometry without a scene epoch. Resize exception cleanup only
changes its own owner; a still-current failure restores the old target outside
locks, while an obsolete callback cannot clear a newer resize or overwrite its
error. Staged-open errors and cancelled exact waits likewise do not overwrite
a newer operation's error. Commit hooks are copied before waiting so replacing
or clearing a test hook does not retire an in-flight callback.

`blender-layer-native` uses factory layers, real workers, SDL composition and a
controlled clock with 60 Hz viewport ticks. It delays an actual completed
readback outside the graphics thread so another layer keeps rendering on the
same context; it separately holds a real filter while lifecycle operations
invalidate publication. Every injected gate has a bounded wait and owned release
path. It checks first eligible live cues, paused camera/control redraw, exact
seek cancellation, stale handles, successive composited frames after seek,
reopen, resize and close, and prints source repeats/coalescing/stale discards.
Its 1280x720 one/two-layer measurements separately report synchronous RGBA
`glReadPixels` and exact request-to-publication wall time, with driver/mode.
These are environment measurements, not guaranteed frame-rate budgets.

Recorded on 2026-12-12 with the compatibility GCC12 build, AMD Ryzen 7 PRO
8700GE, software llvmpipe (LLVM 19.1.7, 256 bits), SDL dummy and surfaceless EGL.
Command: `ctest --test-dir BUILD --no-tests=error --output-on-failure -V -R '^blender-layer-native$'`.
The fixture has two small Blender triangles; these measurements do not represent
large production scenes. Both native layers share one context and render thread.

| 1280x720 measurement | Samples | Mean ms | P95 ms |
| --- | ---: | ---: | ---: |
| One layer RGBA glReadPixels | 8 | .387 | .506 |
| One layer exact end-to-end | 8 | 1.643 | 2.589 |
| Two layers RGBA glReadPixels, per layer | 16 | .544 | .675 |
| Two concurrent exact requests, complete pair | 8 | 3.009 | 3.363 |

The playing 25/60 Hz observation repeated the same source on 6 of 12 viewport
ticks. Across the lifecycle stress case, counters recorded 51 requests, 33
completed renders, 54 publications, 18 coalesced waiting requests, 11 rejected
stale publication/result attempts and 23 repeated publications. Counts include
deliberate stalls, cancellations and repeated filters; stale attempts are not a
count of distinct lost source frames. Exact requests either publish or report
cancellation. Five repeated CTest runs also passed with all gates released.
