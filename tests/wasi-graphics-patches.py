"""Apply the small cross-build corrections to the locked graphics sources."""
from pathlib import Path
import sys


def replace(path, original, fixed):
    source = path.read_text()
    if source.count(original) != 1:
        raise ValueError(f"WASI patch does not match {path}")
    path.write_text(source.replace(original, fixed))


if len(sys.argv) == 2:
    # Colgate uses only C/math. NDVI uses Cairo for the text. The locked
    # registry misclassifies both as dynamically loaded dependencies.
    rules = Path(sys.argv[1]) / "cmake/Frei0rBundlePlugin.cmake"
    source = rules.read_text()
    cairo_entry = 'target STREQUAL "cairoaffineblend" OR target STREQUAL "cairoblend")'
    assert source.count(cairo_entry) == 2
    source = source.replace(cairo_entry, cairo_entry[:-1] + ' OR target STREQUAL "ndvi")')
    lines = source.splitlines(keepends=True)
    for offset in reversed([i for i, line in enumerate(lines)
                            if 'elseif(target STREQUAL "colgate" OR target STREQUAL "ndvi")' in line]):
        assert "unsupported-dynamic-loading" in lines[offset + 1]
        assert "uses dynamic loading" in lines[offset + 2]
        del lines[offset:offset + 3]
    rules.write_text("".join(lines))
    sys.exit(0)

cairo, gavl = map(Path, sys.argv[1:])
# WASI uses Cairo's fallback atomics with a single-thread owner. Match the
# declared pointer storage type and preserve the original pointer value.
replace(cairo / "src/cairo-atomic.c",
        """_cairo_atomic_ptr_get (void **x)
{
    void *ret;

    CAIRO_MUTEX_LOCK (_cairo_atomic_mutex);
    ret = *x;""",
        """_cairo_atomic_ptr_get (cairo_atomic_intptr_t *x)
{
    void *ret;

    CAIRO_MUTEX_LOCK (_cairo_atomic_mutex);
    ret = (void *) *x;""")
replace(cairo / "src/cairo-atomic-private.h",
        "_cairo_atomic_ptr_cmpxchg_return_old_impl (x, oldv, newv)",
        "_cairo_atomic_ptr_cmpxchg_return_old_impl ((cairo_atomic_intptr_t *) (x), oldv, newv)")

# A WASI clock has CLOCK_MONOTONIC, but configure cannot execute a target
# program on the producer. Leave the upstream native test unchanged.
configure = gavl / "configure"
source = configure.read_text()
start = source.index('if test "$cross_compiling" = yes; then :',
                     source.index("checking for CLOCK_MONOTONIC"))
end = source.index("\nelse\n", start)
configure.write_text(source[:start] + 'if test "$cross_compiling" = yes; then\n'
                     '    HAVE_CLOCK_MONOTONIC=true' + source[end:])
replace(gavl / "gavl/timer.c", "clockgettime(CLOCK_REALTIME", "clock_gettime(CLOCK_REALTIME")
