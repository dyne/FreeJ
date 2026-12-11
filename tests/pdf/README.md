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
