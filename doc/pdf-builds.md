# Optional PDF builds and measured cost

`FREEJ_WITH_PDF` defaults to `OFF`, including the stock musl release and
installer. No default change is implied by these measurements. Native
compatibility builds can select `-DFREEJ_WITH_PDF=ON` with `poppler-cpp`
development libraries and Splash. The qualified portable variant uses the
separate `FREEJ_PDF_SDK` overlay described below. WASI remains PDF-free.

## Qualification snapshot

Measured on Linux x86-64 on 2026-12-11, from `feat/pdf-layer` starting at
`ab3db47a72b37fb1f99ef5222f76cac7fef581a7` plus the PDF archive integration.
Each pair uses the same native source, compiler, profile, optimization flags,
SpiderMonkey archive and frei0r selection. All executables and the compatibility
engine libraries were stripped. These retained qualification packages precede
the installed slide-show example; they are measurements, not published assets.
They were created before this report and the later installation-documentation
edits. This report is absent from those frozen archives; correcting its compiler
attribution does not change their measured binaries or package bytes.

| Bytes | PDF off | PDF on | Increase |
|---|---:|---:|---:|
| Compatibility executable | 76,760 | 76,760 | 0 |
| Compatibility executable + libfreej | 5,907,176 | 5,961,064 | 53,888 |
| Compatibility installed-prefix `.tar.gz` | 32,907,186 | 32,928,535 | 21,349 |
| Musl executable | 104,603,064 | 108,728,088 | 4,125,024 |
| Musl runtime `.tar.gz` | 49,173,357 | 50,851,881 | 1,678,524 |

Compatibility uses GCC 14.2.0 (Debian 14.2.0-19), `Release` (`-O3 -DNDEBUG`), shared
SpiderMonkey 161.0.1 and the existing SDL/FFmpeg/PipeWire SDK environment.
Its archive is the **installed prefix**, including headers and documentation;
its external Debian/SDK dependency closure is not bundled. The enabled engine
adds `libpoppler-cpp.so.2` and Poppler 25.03.0 `libpoppler.so.147`, whose
distribution closure includes JPEG, OpenJPEG, LCMS, fontconfig and FreeType.
The small compatibility archive delta must not be interpreted as the total
cost of installing those system packages.

Musl uses the locked dyne SDK v4.0.0, target `x86_64-linux-musl`, with source-built
SpiderMonkey 161.0.1 and the locked portable frei0r bundle. Both FreeJ builds use:

```text
-static -g0 -O2 -march=x86-64 -mtune=generic -fstack-protector-all
-D_FORTIFY_SOURCE=2 -fno-strict-overflow
```

`Release` adds `-DNDEBUG`. The PDF/JPEG overlay additionally uses
`-ffunction-sections -fdata-sections`. The CLI uses the established static
archive RESCAN group; both ELF files have no interpreter and no `DT_NEEDED`
entries. Archive packaging uses `.github/scripts/package-static-runtime.sh`.
The normal filename stays `freej-linux-amd64-static.tar.gz`; the enabled
variant is `freej-linux-amd64-static-pdf.tar.gz` and is not selected by the
stock installer. Its new archive inputs are `libpoppler-cpp.a`, `libpoppler.a`
and `libjpeg.a`. The existing target FreeType, PNG, zlib and LCMS archives
complete the renderer closure; host shared objects cannot satisfy it.

## Build the portable opt-in variant

Prepare the pinned native compiler, source-built musl SpiderMonkey stage and
portable frei0r stage using the ordinary native CI recipes. Keep the
`MUSL_VERSION` and `MUSL_SHA256` values from the locked SDK, and export its
`CC` and `CXX`. Use a new work directory outside the checkout. The PDF recipe
downloads only the two checksum-pinned sources in `tests/pdf-musl.lock`;
`--download-cache DIRECTORY` may supply those exact archive bytes offline.

```bash
python3 tests/pdf-musl-sdk.py build "$work/pdf-sdk" --jobs 4
```

The recipe builds only static libjpeg and Poppler's public C++ wrapper with
Splash. It disables Qt/GLib wrappers, utilities, tests, network retrieval,
signature backends, TIFF output and JPEG 2000. It uses generic font
configuration, libjpeg decoding and LCMS color management. Upstream has no
switch for removing all core PDF writer code; this recipe does not patch its
source to remove that code. No private Poppler headers enter the FreeJ SDK.

With `sdk` set to the locked SDK's `dyne/` directory, `engine` to the prepared
musl engine work directory and `bundle` to the portable frei0r stage:

```bash
cmake -S . -B "$work/pdf-on" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$sdk/gcc-musl/settings.cmake" \
  -DTOOLCHAIN_PREFIX="$sdk/gcc-musl" -DTARGET_PREFIX="$sdk/x86_64-linux-musl" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib \
  -DFREEJ_NATIVE_PROFILE=static -DFREEJ_NATIVE_SDK="$sdk/x86_64-linux-musl" \
  -DFREEJ_MOZJS_STAGE="$engine/stage" -DFREEJ_FREI0R_BUNDLE="$bundle" \
  -DFREEJ_WITH_PDF=ON -DFREEJ_PDF_SDK="$work/pdf-sdk/stage" \
  -DBUILD_TESTING=OFF
cmake --build "$work/pdf-on" --parallel 4 --target freej
```

For a versioned archive also pass `-DFREEJ_BUILD_VERSION=X.Y.Z`, strip the
result with the target `strip`, install into a fresh prefix, and use the
ordinary runtime packaging/check recipes. Configure validates overlay hashes,
target compiler bytes, SDK identity, toolchain settings and dependency archive
bytes. An absent, changed or foreign overlay fails rather than falling back
to host pkg-config. The overlay never modifies the underlying SDK.

Poppler 25.03.0 source SHA-256 is
`97da4ff88517a6bbd729529f195f85c8d7a0c3bb4a3d57cb0c685cbb052fe837`,
cross-checked against Debian's source descriptor. libjpeg-turbo 3.1.1 SHA-256 is
`aadc97ea91f6ef078b0ae3a62bba69e008d9a7db19b34e4ac973b19b71b4217c`,
matching the official release asset digest. URLs are retained in the lock.
The stage includes Poppler's GPL texts, JPEG's combined license and IJG notice,
and target dependency notices. Enabled runtime archives retain these under
`freej/licenses/pdf/`, including the source lock and hash manifest.

## Rendering and timing evidence

The extracted enabled musl CLI opened only the copied, licensed
`tests/pdf/content-slides.pdf` and test script in a fresh directory, with an
empty fontconfig search and no external programs on `PATH`. It passed
81 pixel-region checks across all three pages on 640×360 and 360×640 canvases,
including JPEG quadrants, soft-mask blending, vector overlaps, embedded-font
stems/counter, page swatches and transparent padding. It then completed
300 cached exact selections. The installed compatibility CLI passed the same
check. No external PDF, font or image assets are needed for this fixture.

On that run, first selections of previously unrendered pages 2 and 3 took
9–10 ms for musl and 7 ms for compatibility. Fifty repeated exact selections
per page averaged 0.04–0.06 ms for musl and 0.02–0.04 ms for compatibility.
These are wall-clock observations using JavaScript's millisecond clock,
including native layer publication. They exclude document open, pixel
inspection and video composition, and are not latency guarantees. Page 1 was
already cached by open and is excluded from the cold-page range.

The optional portable configuration qualifies embedded fonts, JPEG and
lossless images; it does not support JPEG 2000. Generic font configuration
does not search system fonts. Nonembedded fonts may substitute poorly or be
missing. The embedded Latin fixture requires no Poppler encoding/font data;
broader CJK/font-substitution coverage and relocatable `poppler-data` have not
been qualified. Use the compatibility profile with the appropriate system
font and encoding data for such documents, and rehearse the real deck.

Both runtime archives passed the existing static ELF, installed SDK/link
origin, offline editing and notice/manifest checks. The default archive also
retains constructor/capability absence. The separate current-source WASI
reactor builds and passes its scene API checks and three SVG runtime tests.
Publication regression tests cover distinct enabled archive naming and
retained notices while preserving the original stock package bytes.

## Installed slide show

The native install now includes the licensed deck, live page controls and an
exact portrait-page PPM capture under
`share/doc/freej/scripts/javascript/examples/pdf-slides`. Runtime archives put
the same example under `freej/examples/javascript/pdf-slides`. Its README
documents working-directory selection, one-based pages, readiness, cache limits
and error handling. The accompanying source is
`scripts/javascript/examples/pdf-slides`; `capture.js` uses `setPageSync(2)`
before reading the published pixels. The stock PDF-off package retains the
example and prints a capability explanation instead of creating a PDF layer.
These later example/documentation additions change package contents and are
separate from the frozen build-cost snapshot above.
