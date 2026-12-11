function check(value, message) { if (!value) throw Error(message); }
function throws(callback, pattern) {
    try { callback(); } catch (error) {
        check(pattern.test(String(error)), String(error));
        return;
    }
    throw Error("expected error matching " + pattern);
}
var background = new GeometryLayer(128, 48);
background.draw(g => g.clear(0x286cb0ff));
check(add_layer(background), "attach colored background");
background.start();
var deck = new PDFLayer(64, 48), other = new PDFLayer(64, 48);
check(deck instanceof Layer && deck instanceof PDFLayer, "PDF inherits normal Layer");
check(deck.pageCount === 0 && deck.page === 0 && deck.readyPage === 0, "closed state");
throws(() => deck.setPageSync(1), /No PDF document/);
throws(() => { deck.page = 1; }, /No PDF document/);
for (const value of [0, -1, 0.5, 1e100, NaN, Infinity, "64", {}, 1n, Symbol()])
    throws(() => new PDFLayer(value, 48), /dimensions|number|integer|range/);
throws(() => new PDFLayer(64, 0), /dimensions|integer/);
throws(() => new PDFLayer(16384, 48), /dimensions/);
check(deck.open("two-pages.pdf") && other.open("mixed-slides.pdf"), "open two distinct decks");
check(deck.pageCount === 2 && other.pageCount === 6 && deck.readyPage === 1 && other.readyPage === 1,
      "independent counts and synchronous first pages");
deck.name = "pdf-primary";
other.name = "pdf-secondary";
other.set_position(64, 0);
check(add_layer(deck) && add_layer(other), "normal layer attachment");
deck.set_blit("SRCALPHA"); other.set_blit("SRCALPHA");
check(deck.get_blit() === "SRCALPHA" && other.get_blit() === "SRCALPHA", "ordinary source alpha");
deck.start(); other.start();
for (const value of [0, -1, 1.5, 3, 4294967297, Number.MAX_SAFE_INTEGER, NaN, Infinity, "1", {}, 1n]) {
    throws(() => { deck.page = value; }, /number|integer|range/);
    throws(() => deck.setPageSync(value), /number|integer|range/);
}
check(deck.page === 1 && deck.readyPage === 1, "invalid values do not change page");
for (const field of ["pageCount", "readyPage"]) {
    check(Object.getOwnPropertyDescriptor(PDFLayer.prototype, field).set === undefined, "read-only " + field);
    throws(() => { "use strict"; deck[field] = 9; }, /getter|read.only|setting/);
}
throws(() => deck.open(8), /string/);
throws(() => deck.open("two-pages.pdf\0ignored"), /null character/);
throws(() => deck.open("missing.pdf"), /does not exist/);
throws(() => deck.open("truncated.pdf"), /unreadable or malformed/);
throws(() => deck.open("password-required.pdf"), /requires a password/);
check(deck.pageCount === 2 && deck.readyPage === 1, "failed open preserves deck");
throws(() => deck.setPageSync.call({}, 1), /PDFLayer/);
throws(() => deck.open.call(background, "two-pages.pdf"), /PDFLayer/);
throws(() => Object.getOwnPropertyDescriptor(PDFLayer.prototype, "page").get.call(background), /PDFLayer/);
// The generic file constructor must preserve the concrete class and controls.
var automatic = new Layer("two-pages.pdf");
check(automatic instanceof PDFLayer && automatic.pageCount === 2 && automatic.readyPage === 1,
      "normal generic file constructor keeps the PDF wrapper");
automatic.close();
var elapsedSeconds = 0, replay = [];
var controller = new TriggerController();
controller.frame = function () {
    const page = elapsedSeconds === 1 ? deck.pageCount : 1;
    const otherPage = elapsedSeconds === 1 ? other.pageCount : 1;
    check(deck.setPageSync(page) && other.setPageSync(otherPage), "exact callback rendering");
    check(deck.page === page && deck.readyPage === page && other.readyPage === otherPage,
          "callback observes exact selected pages");
    replay.push([elapsedSeconds, deck.page, other.page]);
    return true;
};
check(register_controller(controller), "register real show callback");
function verifyReplay() {
    check(replay.map(x => x.join(":" )).join(",") === "0:1:1,1:2:6,2:1:1,2:1:1,1:2:6,0:1:1",
          "deterministic 1,last,1 replay through engine callback");
}
