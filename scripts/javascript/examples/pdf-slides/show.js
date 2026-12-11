// Run from this installed example directory: freej -s 640x360 -j show.js
// Set PDF_SLIDES_SILENT before include("show.js") when capturing stdout.
var pdfSlides = null;
function openPdfSlides() {
    if (typeof PDFLayer === "undefined") {
        echo("PDFLayer unavailable: use a PDF-enabled compatibility build or the opt-in static-pdf archive.");
        quit();
        return null;
    }
    const silent = typeof PDF_SLIDES_SILENT !== "undefined" && PDF_SLIDES_SILENT;
    const deck = new PDFLayer(get_width(), get_height());
    deck.open("content-slides.pdf");
    if (!add_layer(deck)) throw Error("Could not attach the PDF deck");
    deck.set_blit("SRCALPHA");
    deck.start();
    set_clear_all();

    function move(delta) {
        // Live requests return while a cold page renders. Bounds stop at either end.
        deck.page = Math.max(1, Math.min(deck.pageCount, deck.page + delta));
        return deck.page;
    }
    const controls = new KeyboardController();
    controls.pressed_pagedown = controls.pressed_n = () => move(1);
    controls.pressed_pageup = controls.pressed_p = () => move(-1);
    controls.pressed_home = () => { deck.page = 1; };
    controls.pressed_end = () => { deck.page = deck.pageCount; };
    controls.pressed_esc = () => { deck.close(); quit(); };
    register_controller(controls);
    if (!silent) {
        let lastReady = 0;
        const status = new TriggerController();
        status.frame = () => {
            if (deck.readyPage !== lastReady) {
                lastReady = deck.readyPage;
                echo("PDF ready " + lastReady + "/" + deck.pageCount + "; requested " + deck.page);
            }
            return true;
        };
        register_controller(status);
        echo("PDF slides: N/PageDown next, P/PageUp previous, Home/End, Esc to close.");
    }
    return {
        layer: deck,
        next: controls.pressed_pagedown,
        previous: controls.pressed_pageup,
        exactFrame(page) {
            // Exact selection publishes the requested page before Picture reads it.
            deck.setPageSync(page);
            return picture_sample(deck, 0);
        },
        close() { deck.close(); }
    };
}
pdfSlides = openPdfSlides();
