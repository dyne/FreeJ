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
