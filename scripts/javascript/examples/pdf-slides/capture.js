// Exact portrait-page capture: freej -s 640x360 -j capture.js > portrait.ppm
// Keep stdout for the portable PPM image; normal engine messages use stderr.
var PDF_SLIDES_SILENT = true;
try {
include("show.js");
if (pdfSlides) {
    const page = 2; // One-based; choose 1, 2 or 3 for this bundled deck.
    const frame = pdfSlides.exactFrame(page);
    const rows = ["P3", "# FreeJ PDF exact page " + page,
                  frame.width + " " + frame.height, "255"];
    for (let y = 0; y < frame.height; ++y) {
        const row = [];
        for (let x = 0; x < frame.width; ++x) {
            const word = frame.pixels[y * frame.width + x] >>> 0;
            const alpha = word >>> 24;
            // PPM is RGB: transparent contain-padding becomes black.
            for (const shift of [16, 8, 0])
                row.push(Math.round(((word >>> shift) & 255) * alpha / 255));
        }
        rows.push(row.join(" "));
    }
    echo(rows.join("\n"));
    pdfSlides.close();
}
} catch (error) { echo("PDF capture failed: " + String(error)); }
quit();
