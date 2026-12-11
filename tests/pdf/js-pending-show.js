// A large real content render leaves time to observe the cold page request
// before GC and realm teardown. No JS callback or rooted value enters Poppler.
var retiring = new PDFLayer(3072, 2048);
if (!retiring.open("content-slides.pdf") || !add_layer(retiring)) throw Error("pending show open");
retiring.name = "pdf-retiring";
retiring.start();
retiring.page = retiring.pageCount;
if (retiring.page !== 3 || retiring.readyPage !== 1) throw Error("cold request not observed pending");
retiring.close();
if (retiring.pageCount !== 0 || retiring.readyPage !== 0) throw Error("explicit pending close failed");
if (!retiring.open("content-slides.pdf")) throw Error("pending show reopen");
retiring.start();
retiring.page = 3;
if (retiring.page !== 3 || retiring.readyPage !== 1) throw Error("second cold request not observed pending");
