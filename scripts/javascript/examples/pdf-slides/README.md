# PDF slide show

This example needs a native PDF-enabled FreeJ. The stock static archive and
installer keep PDF disabled. Check a running build in JavaScript with
`typeof PDFLayer !== "undefined"`; its startup capability list also includes
`pdf`. An unsupported build prints an explanation when you run `show.js`.

After extracting the opt-in `freej-linux-amd64-static-pdf.tar.gz`:

```bash
prefix="$PWD/freej"
cd "$prefix/examples/javascript/pdf-slides"
"$prefix/bin/freej" -s 640x360 -j show.js
```

For a CMake installation, use
`PREFIX/share/doc/freej/scripts/javascript/examples/pdf-slides` as the working
directory and `PREFIX/bin/freej` as the executable. Keep `show.js`, `capture.js`,
`content-slides.pdf`, and both license texts together.
The scripts resolve the deck relative to that working directory; no checkout
or presentation software is needed. Original slide artwork is CC0. The embedded
DejaVu Sans font has its own license in `LICENSE-DejaVu.txt`.

Press **N** or **PageDown** for the next page, **P** or **PageUp** for the
previous page, **Home/End** for the first/last page, and **Esc** to close.
Navigation stops at the deck's ends. The bundled pages are landscape red,
portrait green, and landscape blue, identified by their lower-right swatches.
Every page also contains JPEG artwork, a lossless image with transparency,
an overlapping vector shape and embedded-font text.

To capture page 2 exactly into a standard RGB PPM image:

```bash
"$prefix/bin/freej" -s 640x360 -j capture.js > portrait.ppm
```

`capture.js` chooses page 2 explicitly; edit its `page` constant to select a
different page. The engine writes its diagnostics to stderr. Its existing
startup-script `quit()` convention returns status **1**, including after a
successful capture; check that stdout starts with `P3` before using the file.
The capture waits for its own exact page and samples that published frame.
Transparent padding becomes black in RGB PPM. No image converter or encoder
is needed to write it.

Pages are **one-based**. `pageCount` and `readyPage` are read-only.
Assigning `layer.page` requests a live change without waiting for a cold render;
`readyPage` can lag behind, and the previous slide remains visible. The example
prints readiness after each completed page change. Use `setPageSync(page)`
before deterministic capture/replay; it waits outside the layer locks and
publishes that exact page before returning. `pdfSlides.exactFrame(page)` shows
that pattern using `picture_sample`.

Slides keep their aspect ratio within the requested dimensions, honor CropBox
and intrinsic rotation, use opaque white paper and transparent letterboxing.
The initial per-layer cache budget is 64 MiB with LRU eviction and no prefetch.
An owned native frame is limited to 128 MiB; document parsing and decoder/font
allocations are additional. See `pdf-builds.md` for qualified build flags,
binary/package cost and portable font/decoder limits. The compatible native
build uses public `poppler-cpp` and Splash; browser/WASI builds have no PDFLayer.

A missing or malformed file, password-protected deck or invalid page raises a
JavaScript error. Page numbers must be positive integers within `pageCount`.
A failed replacement preserves the previous usable deck. Run from this
directory if `content-slides.pdf` cannot be found. For missing text or images,
rehearse the actual deck with its fonts/encoding data: the portable build
qualifies embedded fonts and JPEG/lossless images, and excludes JPEG 2000.
