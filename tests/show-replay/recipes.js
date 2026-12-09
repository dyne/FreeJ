function insist(ok, message) { if (!ok) throw new Error(message); }
function equal(a, b, message) { insist(JSON.stringify(a) === JSON.stringify(b), message); }
function source(path) {
    var layer = new ImageLayer(); layer.open(path); output.add_layer(layer);
    var deadline = Date.now() + 3000;
    for (;;) {
        try { picture_sample(layer, 0); break; }
        catch (e) { if (String(e).indexOf("no published frame") < 0 || Date.now() >= deadline) throw e; }
        run(0);
    }
    layer.stop(); return layer;
}
var output = new Screen(), A = source("A.png"), B = source("B.png");
var foreground = source("foreground.png"), ramp = source("ramp.png");
var evidence = {dips: [], dependencies: [], expansions: {}, saved: {}};
var color = [.2,.4,.6], ink = [.1,.2,.3], paper = [.9,.8,.6], fader = 0;
var dip = PictureRecipes.dipToColor(A, B, color, function () { return fader; });
var dipGraph = PictureRecipes.expand("dipToColor", {color: color, progress: function () { return fader; }});
var expandedDip = PictureRecipes.build(dipGraph, {A: A, B: B});
[0,.25,.5,.75,1].forEach(function (p) {
    fader = p; var actual = dip.sample(0); equal(actual, expandedDip.sample(0), "dip expansion equivalence");
    evidence.dips.push({p: p, frame: actual});
});
dip.progress(.5); equal(dip.sample(0), evidence.dips[2].frame, "manual recipe fader");
var frameFader = function (seconds, clock) { return clock.frame / clock.cadence.num; };
var midpoint = {frame: 1, cadence: {num: 2, den: 1}};
var frameDip = PictureRecipes.dipToColor(A, B, color, frameFader);
equal(frameDip.sample(midpoint), evidence.dips[2].frame, "frame-aware recipe fader");
dip.progress(frameFader);
equal(dip.sample(midpoint), evidence.dips[2].frame, "frame-aware replacement recipe fader");
frameDip.dispose();
dip.dispose(); dip.dispose(); expandedDip.dispose();
var beforeForeground = picture_sample(foreground, 0);
var backdrop = PictureRecipes.softBackdrop(A, foreground, .125, .4);
var backdropGraph = PictureRecipes.expand("softBackdrop", {softness: .125, dim: .4});
var expandedBackdrop = PictureRecipes.build(backdropGraph, {background: A, foreground: foreground});
evidence.backdrop = backdrop.sample(0); equal(evidence.backdrop, expandedBackdrop.sample(0), "backdrop expansion equivalence");
evidence.backdropEndpoints = [0,1].map(function (value) {
    var endpoint = PictureRecipes.softBackdrop(A, foreground, value, value);
    var frame = endpoint.sample(0); endpoint.dispose(); return frame;
});
equal(beforeForeground, picture_sample(foreground, 0), "foreground source remains untouched");
var blur = Picture.filter(A, "builtin:squareblur", {p1: .125});
var dim = Picture.filter(blur, "builtin:brightness", {p1: .3}); evidence.background = dim.sample(0);
dim.dispose(); blur.dispose(); backdrop.dispose(); expandedBackdrop.dispose();
var printGraph = PictureRecipes.expand("duotonePrint", {ink: ink, paper: paper, contrast: .5});
var print = PictureRecipes.duotonePrint(ramp, ink, paper, .5);
var expandedPrint = PictureRecipes.build(JSON.parse(JSON.stringify(printGraph)), {target: ramp});
evidence.print = print.sample(0); equal(evidence.print, expandedPrint.sample(0), "print expansion equivalence");
var contrasted = PictureRecipes.duotonePrint(ramp, ink, paper, .75);
evidence.contrast = contrasted.sample(0); contrasted.dispose();
var independent = PictureRecipes.duotonePrint(ramp, [0,0,0], [1,1,1], .5);
equal(independent.sample(0), picture_sample(ramp, 0), "independent print palette"); independent.dispose();
equal(evidence.print, print.sample(0), "other recipe disposal leaves print state independent");
expandedPrint.dispose();
evidence.expansions.backdrop = backdropGraph; evidence.expansions.print = printGraph;
var timed = PictureRecipes.timedProgress(0, 5, dipDocument.cadence);
var timedDip = PictureRecipes.expand("dipToColor", {color: color, progress: timed});
var drifted = JSON.parse(JSON.stringify(printGraph)); drifted.nodes[0].plugin = "builtin:invert0r";
try { PictureRecipes.build(drifted, {target: ramp}); throw new Error("accepted recipe drift"); }
catch(e) { insist(String(e).indexOf("differs from the shared table") >= 0, "recipe expansion drift rejection"); }
evidence.expansions.dip = timedDip;
var fractionalCadence = {num: 30000, den: 1001};
var fractionalProgress = PictureRecipes.timedProgress(1, 7, fractionalCadence);
var fractional = PictureRecipes.dipToColor(A, B, color, fractionalProgress);
evidence.fractionSamples = [];
for (var index = 0; index < 7; ++index)
    evidence.fractionSamples.push(fractional.sample({frame: index + 1, cadence: fractionalCadence}));
var fractionalFiltered = Picture.filter(fractional, "builtin:invert0r", {});
evidence.fractionFiltered = fractionalFiltered.sample({frame: 4, cadence: fractionalCadence});
fractionalFiltered.dispose(); fractional.dispose();
var fractionalDocument = JSON.parse(JSON.stringify(dipDocument)); fractionalDocument.cadence = fractionalCadence;
fractionalDocument.clips.forEach(function (clip) {
    if (clip.track === "video") {clip.at = {num: 1001, den: 30000}; clip.range.end = {num: 7007, den: 30000};}
});
evidence.saved.fractionalDip = PictureRecipes.lower(PictureRecipes.expand("dipToColor", {color: color, progress: fractionalProgress}),
    fractionalDocument, {A: "a", B: "b"}, {id: "fractional-dip", firstFrame: 1, frames: 7});
evidence.saved.dip = PictureRecipes.lower(timedDip, dipDocument, {A: "a", B: "b"}, {id: "dip", frames: 5});
evidence.saved.backdrop = PictureRecipes.lower(backdropGraph, backdropDocument,
    {background: "a", foreground: "foreground"}, {id: "back", frames: 5});
evidence.saved.print = PictureRecipes.lower(printGraph, printDocument, {target: "ramp"}, {id: "print", frames: 5});
equal(dipDocument.clips[0].id, "a", "lowering does not mutate input document");
Object.keys(evidence.saved).forEach(function (name) {
    var doc = evidence.saved[name];
    equal(doc.clips.filter(function (c) { return c.id === "audio"; }), dipDocument.clips.filter(function (c) { return c.id === "audio"; }), "audio clips unchanged");
});
Object.keys(PictureRecipes.describe()).forEach(function (name) {
    var descriptor = PictureRecipes.describe()[name], id = descriptor.nodes[0].plugin;
    var catalog = JSON.parse(JSON.stringify(Picture.catalog()));
    catalog.effects = catalog.effects.filter(function (row) { return row.id !== id; });
    try { PictureRecipes.expand(name, {}, catalog); throw new Error("accepted missing dependency"); }
    catch (e) { insist(String(e).indexOf(id) >= 0, "dependency must identify " + id); evidence.dependencies.push(id); }
});
var invalid = JSON.parse(JSON.stringify(dipDocument));
invalid.clips[0].effects = [Picture.placement("old-grade", "builtin:invert0r", {}, "local")];
try { PictureRecipes.lower(timedDip, invalid, {A: "a", B: "b"}, {id: "bad", frames: 5}); throw new Error("accepted existing clock"); }
catch (e) { insist(String(e).indexOf("unautomated source templates") >= 0, "reject silent local clock change"); }
try { PictureRecipes.lower(timedDip, dipDocument, {A: "audio", B: "b"}, {id: "bad-audio", frames: 5}); throw new Error("accepted audio target"); }
catch (e) { insist(String(e).indexOf("must be a video occurrence") >= 0, "reject audio recipe target"); }
print.render(output, 0);
echo("RECIPES:" + JSON.stringify(evidence)); quit();
