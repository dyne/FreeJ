// Qualification of the packaged CLI; the installed live example is separate.
function insist(value, reason) { if (!value) throw Error(reason); }
function color(actual, expected, tolerance, reason) {
    actual >>>= 0; expected >>>= 0;
    insist((actual >>> 24) === 255, reason + " alpha");
    for (const shift of [0, 8, 16])
        insist(Math.abs(((actual >>> shift) & 255) - ((expected >>> shift) & 255)) <= tolerance,
               reason + ": " + actual.toString(16));
}
try {
var checks = 0, timings = [], pages = [];
var output = new Screen();
for (const target of [[640, 360], [360, 640]]) {
    const [width, height] = target;
    const deck = new PDFLayer(width, height);
    insist(deck.open("content-slides.pdf") && deck.pageCount === 3, "embedded deck opens");
    insist(add_layer(deck), "attach PDF source for Picture sampling");
    for (const page of [2, 3, 1]) {
        const start = Date.now();
        insist(deck.setPageSync(page) && deck.readyPage === page, "exact page");
        const coldMs = Date.now() - start;
        const frame = picture_sample(deck, 0);
        insist(frame.width === width && frame.height === height, "frame geometry");
        const pageWidth = page === 2 ? 180 : page === 1 ? 320 : 400;
        const pageHeight = page === 2 ? 320 : page === 1 ? 180 : 225;
        const scale = Math.min(width / pageWidth, height / pageHeight);
        const fitWidth = Math.round(pageWidth * scale), fitHeight = Math.round(pageHeight * scale);
        const left = Math.floor((width - fitWidth) / 2), top = Math.floor((height - fitHeight) / 2);
        const sample = (x, y) => frame.pixels[(top + Math.floor((1-y)*fitHeight)) * width + left + Math.floor(x*fitWidth)];
        for (const [x, y, expected, tolerance, name] of [
            [.15,.8,0xfff01010,8,"JPEG red"], [.4,.8,0xff10f010,8,"JPEG green"],
            [.15,.54,0xff1010f0,8,"JPEG blue"], [.4,.54,0xfff0f010,8,"JPEG yellow"],
            [.32,.63,0xffff8000,2,"vector overlay"], [.59375,.7,0xffffffff,2,"zero mask"],
            [.68125,.7,0xffbfdfff,2,"quarter mask"], [.76875,.7,0xff7fbfff,2,"half mask"],
            [.85625,.7,0xff0080ff,2,"opaque lossless image"],
            [31.5/320,39/180,0xff000000,20,"embedded H stem"],
            [40/320,39/180,0xffffffff,20,"embedded H counter"],
            [58/320,39/180,0xff000000,20,"embedded I stem"],
            [.83,.2,[0xffff0000,0xff00ff00,0xff0000ff][page-1],0,"page swatch"]]) {
            color(sample(x,y),expected,tolerance,name); ++checks;
        }
        if (left || top) { insist(frame.pixels[0] === 0, "transparent contain padding"); ++checks; }
        const hitStart = Date.now();
        for (let hit = 0; hit < 50; ++hit) insist(deck.setPageSync(page), "cache hit");
        timings.push({width, height, page, firstSelectionMs:coldMs, firstSelectionCached:page===1,
                      meanCacheHitMs:(Date.now()-hitStart)/50, cacheHits:50});
        pages.push(page);
    }
    deck.close();
    output.rem_layer(deck);
}
echo("PDF_RELEASE_PROOF=" + JSON.stringify({checks, pages, timings}));
} catch (error) { echo("PDF_RELEASE_FAILURE=" + String(error)); }
quit();
