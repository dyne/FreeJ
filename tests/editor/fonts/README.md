DejaVuSans.ttf is the unmodified DejaVu Sans 2.37 fixture from Debian
`fonts-dejavu-core` version `2.37-8`, file
`/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf`.

SHA-256: `57f73e11f51999432bf7ab22ce55b6f945d5eca1bf824404cfa9ec2e3718c84e`.
Its MD5 `94d8e21951bb4eb050c779a4318f3dc0` was independently checked against
the installed Debian package manifest. Upstream: <https://dejavu-fonts.github.io/>;
Debian source: <https://sources.debian.org/src/fonts-dejavu/2.37-8/>.
The accompanying `LICENSE-DejaVu.txt` retains the package copyright and the
Bitstream Vera redistribution permission; DejaVu changes are public domain.
This font is test data, never an implicit runtime fallback.

The replacement regression also uses unmodified `DejaVuSansMono.ttf` from
Debian `fonts-dejavu-mono` version `2.37-8`, under the same accompanying license.
SHA-256: `54bf827eb99404e8f430c330ad30f063334f637eba0109b6a18d4f566a8e9dd8`.
MD5 `47852cb12bb09cb3454cb96b728e1384` matches its installed package manifest.
It supplies different glyph advances/raster pixels for the deterministic font
path replacement test; it is never a runtime fallback.

Pinned reference (2026-12-05): direct SDL_ttf 3.2.2 rendering of
`Été à Zürich\nÀ bientôt, garçon!`, size 48, wrap width 600, centered,
produces the 600×112 binary PGM (including `P5\n600 112\n255\n` header)
SHA-256 `352a5b99ecc57702c73278ad65adb36a3c2d660e10eb52674f7132b4b94876cb`.
The independent `text-oracle.cpp` calls SDL_ttf directly and links no FreeJ
helpers. Compatibility and static pinned SDKs were checked separately against
this reference. `test_text.py` compares normal renderer exports to that alpha
reference with independent color, placement, rotation, scaling and timing math.
