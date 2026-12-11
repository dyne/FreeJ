The public rendering probe uses `two-pages.pdf`, original CC0 test artwork.
Page 1 is 101 × 73 PDF points filled with RGB red; page 2 is 79 × 113 points
filled with RGB blue. Both central samples lie far from rasterized edges.
At 144 DPI their expected images are 202 × 146 and 158 × 226 pixels.
RGB24 row widths require padding, so the probe reads each image's actual stride.
The fixture has no external assets, fonts, timestamps or random identifiers.

Reproduce the exact PDF with Python 3, without presentation software:

```sh
python3 tests/pdf/generate-fixtures.py
python3 tests/pdf/generate-fixtures.py --check
```

The generator can write another location using `--output /path/to/two-pages.pdf`.
The fixture and generator are covered by `LICENSE-fixtures.txt`.

`generate-slides.py` reproduces the CC0 geometry fixtures using Python 3's
standard library (`--check` compares the checked-in bytes). `mixed-slides.pdf`
has six pages: 320 × 180 landscape, 120 × 200 portrait, and four 240 × 135
CropBoxes starting at (20,30), with intrinsic rotations 0/90/180/270 degrees.
Each page has asymmetric red/green/blue/yellow corner landmarks, blank paper
in the center, and magenta artwork outside its CropBox. `truncated.pdf` ends inside
the catalog dictionary. `password-required.pdf` is a standard revision-2
encrypted, blank single-page document (user password `slides`, owner `owner`).
It exists solely to exercise rejection of password-required documents.
The headless `pdf-document-open` test validates metadata, page bounds and
preservation of the active document through unsuccessful replacements.

`content-slides.pdf` is a separate three-page deck for content fidelity and
the later installed example: landscape 320 × 180, portrait 180 × 320, and
landscape 400 × 225. Distinct red/green/blue bottom-right swatches identify
first/middle/last pages. Each includes embedded JPEG quadrants, a lossless cyan
image with a four-level soft mask, an orange vector overlay crossing the JPEG,
and `HI` rendered from an embedded DejaVu Sans TrueType program. The PDF is
about 376 KiB and has no external assets. Original artwork is CC0; the embedded
font's separate license and all source assets are retained under `assets/`.

Reproduce the exact PDF with `python3 tests/pdf/generate-content.py`; use
`--check` for a byte comparison. This needs only Python 3's standard library
and checked assets. Optional JPEG regeneration requires FFmpeg as described
in `assets/README.md`; no font/image encoder is required at test runtime.

`pdf-slide-content` runs on wide and tall target canvases. Its Python launcher
copies only the PDF to an isolated temporary directory and supplies an empty
fontconfig search configuration. The C++ test verifies the font is embedded,
then samples JPEG quadrant interiors (8-channel-level tolerance), exact vector
swatches, soft-mask blending over white (2-level tolerance), and embedded text
strokes and counter (20-level tolerance for raster edges). All content types
are checked on all three pages at both aspect ratios. No presentation software,
network access or runtime source-asset paths are involved.

`pdf-slide-raster` checks these six pages on 640 × 360, 181 × 321 and
319 × 181 targets, plus odd-width red/blue pages from `two-pages.pdf`.
It checks all corner orientations, crop exclusion, white paper, transparent
centered padding, native ARGB words and retained-frame ownership. With Poppler
C++ 25.03.0, `page_rect(crop_box)` reports the unrotated crop coordinates;
`render_page` applies crop origin and intrinsic rotation automatically, so the
renderer passes `rotate_0` and slices in oriented output pixel coordinates.
This behavior is covered by the fixture tests; other Poppler versions have not
been qualified here.

The internal frame owns top-down `uint32_t` words (`0xAARRGGBB`) with byte
stride `width * 4`. Its shared const result remains usable after page changes
or document close. RGB24 Splash output is explicitly requested and checked;
conversion uses the actual returned dimensions and padded row stride.
Fit uses a uniform DPI, with fitted dimensions rounded within one pixel.
Targets must have positive dimensions at most 16383 per axis and no more than
128 MiB of native pixels. The temporary Splash pixel buffer is independently
bounded to 128 MiB before rendering and checked again afterward. These are
pixel-buffer limits; document parsing and image/font decoder allocations are
additional. Allocation failures return a static error code without a partial
frame. No cache or worker is part of this synchronous renderer.

The private per-layer `PdfPageController` adds a 64 MiB pixel-budgeted LRU.
Keys contain document generation, one-based page and target width/height.
Paper color, contain fit, native format and antialiasing are fixed by the
renderer; any future configurable settings must also join the key. A successful
open always starts a new generation, including when a file at the same path
has changed. Failed replacement preserves the previous document and cache.
Frames are immutable shared allocations; a cache hit returns the same buffer.
Charge is actual byte stride times height, including padding. A valid frame
larger than the cache budget is displayed uncached, up to the renderer's
128 MiB single-frame limit. A zero cache budget is supported.

`memory()` reports cache storage, displayed storage, their overlap and unique
retained pixel bytes; it does not count a shared buffer twice. With cache
budget B and single-frame limit S, cache pixels are at most B and a displayed
frame outside the cache adds at most S. During rendering a new
owned result and Splash raster each add at most S, so peak pixel storage is
at most B + 3S (448 MiB at the default B=64 MiB and S=128 MiB). For full-HD
1920x1080 native frames, S is actually 8,294,400 bytes, and RGB24 Splash storage
is at most 6,220,800 bytes; conservatively counting a full cache and a separate
old displayed frame, peak pixels are at most 89,918,464 bytes (about 85.8 MiB).
When the old displayed frame belongs to the cache, subtract its storage from
that peak. The controller does not yet own a filter buffer; a host's mutable
filter copy adds its actual stride times height (another 8,294,400 bytes at
full HD). Metadata, parsed PDF,
Poppler decoder/font allocations and frame references retained by callers are
additional; the controller cannot bound a caller that retains arbitrary old
frames. Drop caller references when feed completes. A pending request contains
only settings and document/completion references, with no pixel buffer.

`pdf-frame-cache` injects a tiny budget and counts real renders for A/B/A,
eviction, target resize and same-path document replacement. It also checks
failed-open preservation, uncached/zero-budget output, retained immutable pixels,
request limits and padded-stride accounting with a controlled renderer.

Each controller has one lazily started worker and at most one replaceable
pending request. Only the worker accesses a document's selected-page state
and renderer. `requestLive()` validates and queues a cold page without waiting;
a hit publishes the cached allocation immediately. `readyFrame()` only copies
the last immutable ready reference under the state mutex. Rendering, staging a
replacement document, releasing a retired document and joining the worker run
outside that mutex. Feed therefore performs no PDF I/O or render wait.

Every request captures generation and sequence. A completion publishes only
if both still match, including after a newer cache hit or document replacement;
stale frames are discarded rather than cached. Live misses and render errors
preserve the last ready frame. `status()` distinguishes Closed, Idle, Rendering,
Ready and Failed, with requested/ready pages, error, generation, sequence and
running/pending flags. A newer cached page can be Ready while an older render
is still running. Failed opens preserve the complete active request state.

`selectExact()` waits on its own completion and must be called outside layer
locks. It returns that request's exact frame or error; a newer request, reopen
or close yields `Cancelled` instead of substituting the last ready page.
`close()` cancels pending requests and exact waiters, invalidates the generation,
clears frames, and joins outside the state mutex. Poppler has no render interrupt
hook: close/destruction must wait for the single active renderer to return.
Repeated close, reopen after close and normal owning destruction are supported;
the host must finish outstanding member calls before destroying the controller.
Successful reopen stages a separate document and can supersede an old render
without waiting for it. The old request retains its document until it settles.
At most one old rendering document and the current document remain owned;
staging another replacement can temporarily add a third document. Parsed and
decoder allocations have no pixel-budget bound. There is no prefetch.

`pdf-page-worker` uses held fake renders to test pending-page replacement,
continued feed, newer cache hits, generation fences, errors, exact-request
cancellation, close during work and two separate owning destruction lifetimes.
Every deliberate gate/operation wait has a deadline; renderer gates have a
three-second safety timeout. Harness cleanup first releases every gate, then
joins/closes and settles all owned operations even after assertion failure.
Each case reports held/active/unsettled counts, gate timeouts and maximum
concurrent renderer calls; successful cleanup requires 0/0/0/0 and at most one
renderer. The outer CTest timeout is 45 seconds. The accompanying cache test
continues to use real Poppler renders.

The headless probe was tested with Poppler C++ 25.03.0 (Debian amd64 packages
25.03.0-5+deb13u4), whose public `page_renderer` uses the Splash raster backend.
It prints the runtime and header versions, verifies missing-file and invalid-page
results before dereferencing, selects both pages, and checks geometry, RGB24
format, stride and distinct expected central colors through `const_data()`.

With `B` set to the PDF-enabled compatibility build directory:

```sh
cmake --build "$B" --target pdf-renderer-link
ctest --test-dir "$B" --output-on-failure --no-tests=error -R '^pdf-renderer-link$'
```

`PDFLayer` is the concrete native source, registered as `PDFLayer`/`poppler`.
The normal `Context::open` dispatch recognizes `.pdf` case-insensitively and
uses the requested size or selected viewport size. Call `init(width,height)`
before `open`; a successful open stages and renders page 1, then publishes a
normal immutable layer frame before returning. Failed replacements preserve
the active source. Successful replacement quiesces the layer producer and
filters, publishes the staged source, then restarts a previously running layer.
`pageCount`, `requestedPage`, `readyPage`, `setPage` (live), `setPageSync`
(exact), and `lastError` expose the controller without public Poppler types.
Selection waits never hold the Layer lock. Live selection updates ready source
pixels for the next ordinary feed. Exact selection quiesces the producer and
publishes the selected filtered frame before returning, then resumes a producer
that was running. This also works when replay/export has stopped the producer.
Publication and retirement share a short lifecycle gate; exact render waits
remain outside that gate so close can cancel them.

Each feed copies immutable native cache pixels into reusable writable filter
storage. The filter copy adds at most one frame S; the ordinary Layer frame
store adds its current and reusable output frames (up to 2S), in addition to
the controller's bound above. External retained frame leases can add further
storage. `close` first joins the layer/filter producer, then clears the published
frame, cancels and joins the controller without holding layer/state locks.
`stop` preserves the document for resuming. Geometry can change only after
close and detach, as with the retained SVG source.

`pdf-layer-native` exercises the real factory, ordinary lowercase/uppercase
file dispatch, synchronous first publication, repeated worker feeds, live/exact
selection, transparent letterboxing over an ordinary layer, viewport opacity,
in-place filter writes and cache survival. A held filter verifies that close
waits without changing its input; cleanup reports released/settled/pending
state. The test also checks retained snapshots, bounds, failed replacements,
close/reopen and detached resize. Its wrapper checks the public SDK header
set and dynamic symbols for accidental backend API or Poppler exposure.
GNU libstdc++ may retain implementation RTTI/vtables naming a private worker
lambda; those are not exported backend functions or Poppler types.

`pdf-js-show` runs a real classic-script show in the native headless harness.
It uses two distinct decks and a colored GeometryLayer, selects pages 1,last,1
inside native frame callbacks, and compares the same-tick pixels and full frame
bytes on forward/reverse replay. It validates dimensions, page bounds and
fractional/nonfinite/non-number inputs before conversion, receiver types,
read-only properties, preserved documents after errors, and the generic
`new Layer(path)` wrapper. A large real content render is observed cold/pending
before explicit close/reopen, then again before GC and show unload. Show
retirement restores realm and attached-layer counts; ordinary close clears the
native producers and published frames. This is an observed real-render overlap,
not an injected worker gate; the controlled worker race cases remain in
`pdf-page-worker`. The PDF-off harness asserts constructor/factory absence.
`pdf-config` additionally rejects PDF-on WASI configuration and verifies that
the separate WASI reactor source list and bindings contain no native PDF path.
