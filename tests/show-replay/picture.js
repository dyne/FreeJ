// Loaded by test-picture.py after the helper and fixture setup.
function insist(ok, message) { if (!ok) throw new Error(message); }
function awaitFrame(layer) {
    var deadline = Date.now() + 3000;
    for (;;) {
        try { picture_sample(layer, 0); return; }
        catch (e) {
            if (String(e).indexOf("no published frame") < 0 || Date.now() >= deadline) throw e;
        }
        run(0);
    }
}
function rejects(label, text, work) {
    try { work(); } catch (e) {
        insist(String(e).indexOf(text) >= 0, label + ": " + e);
        evidence.errors.push(label); return;
    }
    throw new Error("accepted " + label);
}
var evidence = {samples: [], errors: [], placements: [], styles: []};
var output = new Screen();
var emptySoft = new Screen("soft");
if (!emptySoft.initialized) emptySoft.init(32, 16);
var emptyGrade = Picture.filter(emptySoft, "builtin:invert0r", {});
var emptyFirst = emptyGrade.sample(0); emptyGrade.render(emptySoft, 0);
insist(JSON.stringify(emptyFirst) === JSON.stringify(emptyGrade.sample(0)), "empty soft screen feedback");
evidence.emptySoft = emptyFirst; emptyGrade.dispose();
var partial = new ImageLayer(); partial.open("alpha.png"); emptySoft.add_layer(partial);
partial.set_position(8, 4);
var partialDeadline = Date.now() + 3000;
while (partial.x !== 8 || partial.y !== 4) {
    insist(Date.now() < partialDeadline, "partial source position did not settle"); run(0);
}
awaitFrame(partial); partial.stop(); partial.activate();
var partialGrade = Picture.filter(emptySoft, "builtin:invert0r", {});
var partialFirst = partialGrade.sample(0); partialGrade.render(emptySoft, 0);
insist(JSON.stringify(partialFirst) === JSON.stringify(partialGrade.sample(0)), "partial transparent soft screen feedback");
evidence.partialSoft = partialFirst; partialGrade.dispose();
evidence.partialOrdinary = picture_sample(emptySoft, 0); emptySoft.rem_layer(partial);
var a = new ImageLayer(), b = new ImageLayer(), c = new ImageLayer();
a.open("a.png"); b.open("b.png"); c.open("alpha.png");
output.add_layer(a); output.add_layer(b); output.add_layer(c);
set_fps(100); [a, b, c].forEach(awaitFrame);
// Freeze source worker generations; manual fader evaluation remains independent.
a.stop(); b.stop(); c.stop();
insist(Picture.catalog().frei0r_inventory.plugins.length === 169, "complete bundled catalog");
insist(JSON.stringify(Picture.catalog()) === JSON.stringify(picture_catalog()), "stable catalog discovery");
var manual = .5;
var join = Picture.transition(a, b, {style: "wipe-left", progress: function () { return manual; }});
[0, .25, .5, .5, 1, .75, .5, .25, 0, 0, 1/3, 2/3, 1].forEach(function (p, index) {
    manual = p;
    evidence.samples.push({p: p, frame: join.sample({frame: index, cadence: {num: 25, den: 1}})});
});
var reversed = Picture.transition(b, a, {style: "wipe-left", progress: .5});
evidence.reversed = reversed.sample(0); reversed.dispose();
var invert = Picture.filter(join, "builtin:invert0r", {});
manual = .5; evidence.filtered = invert.sample(0);
var outgoingGrade = Picture.filter(a, "builtin:invert0r", {});
var gradedJoin = Picture.transition(outgoingGrade, b, {style: "wipe-left", progress: .5});
evidence.prefiltered = gradedJoin.sample(0); gradedJoin.dispose(); outgoingGrade.dispose();
var other = Picture.transition(a, b, {style: "wipe-left", progress: 0});
insist(JSON.stringify(other.sample(0)) === JSON.stringify(evidence.samples[0].frame), "independent instances");
other.progress(1); insist(JSON.stringify(other.sample(0)) === JSON.stringify(evidence.samples[4].frame), "manual replacement");
other.dispose();
["dissolve", "wipe-left", "wipe-right", "wipe-up", "wipe-down", "push-left", "push-right", "push-up", "push-down"].forEach(function (style) {
    var node = Picture.transition(a, b, {style: style, progress: .5});
    var middle = node.sample(0);
    evidence.styles.push({style: style, frame: middle, first: node.progress(0).sample(0), last: node.progress(1).sample(0)}); node.dispose();
});
var keys = {value: 0, interpolation: "linear", keys: [{at: {num: 0, den: 1}, value: 0}, {at: {num: 2, den: 1}, value: 1}]};
var keyed = Picture.transition(a, b, {style: "wipe-left", progress: keys});
insist(JSON.stringify(keyed.sample(1)) === JSON.stringify(evidence.samples[2].frame), "keyframe midpoint");
keyed.reset(); insist(JSON.stringify(keyed.sample(1)) === JSON.stringify(evidence.samples[2].frame), "reset reentry"); keyed.dispose();
var faderCalls = 0;
var frameFader = Picture.transition(a, b, {style: "wipe-left", progress: function (seconds, clock) {
    ++faderCalls;
    insist(seconds === .5, "fader seconds");
    return clock.frame / clock.cadence.num;
}});
insist(faderCalls === 0, "construction does not sample the fader");
var midpointClock = {frame: 1, cadence: {num: 2, den: 1}};
insist(JSON.stringify(frameFader.sample(midpointClock)) === JSON.stringify(evidence.samples[2].frame) && faderCalls === 1,
       "fader receives the requested frame clock");
frameFader.dispose();
var frameGrade = Picture.filter(c, "builtin:brightness", {p1: function (seconds, clock) { return clock.frame / 2; }});
var alpha = Picture.filter(c, "builtin:brightness", {p1: .5}); evidence.alpha = alpha.sample(0); alpha.dispose();
insist(JSON.stringify(frameGrade.sample(midpointClock)) === JSON.stringify(evidence.alpha), "filter receives the frame clock");
frameGrade.dispose();
var closeA = {num: 9007199254740989, den: 9007199254740990};
var closeB = {num: 9007199254740990, den: 9007199254740991};
insist(closeA.num / closeA.den === closeB.num / closeB.den, "fixture keys round to the same seconds");
["hold", "linear", "ease-in-out"].forEach(function (interpolation) {
    var close = {value: 0, interpolation: interpolation, keys: [{at: closeA, value: 1}, {at: closeB, value: 2}]};
    insist(Picture.valueAt(close, {frame: closeA.num, cadence: {num: closeA.den, den: 1}}) === 1, "exact earlier key");
    insist(Picture.valueAt(close, {frame: closeB.num, cadence: {num: closeB.den, den: 1}}) === 2, "exact later key");
});
var defaults = Picture.filter(a, "builtin:brightness", {p1: .75}); defaults.sample(0);
defaults.set({}); insist(JSON.stringify(defaults.sample(0)) === JSON.stringify(evidence.samples[0].frame), "omitted controls restore defaults"); defaults.dispose();
var rgb = Picture.mix("builtin:RGB", [a, b, c], {}); evidence.rgb = rgb.sample(0); rgb.dispose();
var text = Picture.filter(a, "builtin:colortap", {p1: "esses"}); text.sample(0); text.set({p1: "butter"}); text.sample(0); text.dispose();
var chroma = Picture.filter(a, "builtin:bluescreen0r", {p1: [160/255, 20/255, 30/255], p2: .01, p3: false});
insist((chroma.sample(0).pixels[0] >>> 24) === 0, "typed color components");
chroma.set({p1: [160/255, 20/255, 30/255], p2: .01, p3: true});
insist((chroma.sample(0).pixels[0] >>> 24) === 255, "typed boolean"); chroma.dispose();
var positions = Picture.filter(a, "builtin:perspective", {p1: [0,0], p2: [1,0], p3: [0,1], p4: [1,1]});
insist(JSON.stringify(positions.sample(0)) === JSON.stringify(evidence.samples[0].frame), "typed positions"); positions.dispose();
rejects("native-unknown", "unknown stable plugin ID", function () { picture_create("builtin:absent", "{}", [a]); });
rejects("native-arity", "wrong arity", function () { picture_create("builtin:sleid0r_wipe-left", "{}", [a]); });
rejects("native-source", "wrong arity", function () { picture_create("builtin:onecol0r", "{}", [a]); });
rejects("native-parameter", "unknown stable parameter ID", function () { picture_create("builtin:invert0r", '{"p9":0}', [a]); });
rejects("native-type", "expected number", function () { picture_create("builtin:brightness", '{"p1":"bad"}', [a]); });
rejects("native-clock", "finite number", function () { picture_sample(join.native, NaN); });
rejects("fader-domain", "progress must", function () { join.progress(1.1).sample(0); }); join.progress(.5);
rejects("frame-clock", "frame clock requires", function () { join.sample({frame: 0, cadence: {num: 0, den: 1}}); });
var detached = new ImageLayer(); detached.open("a.png");
rejects("native-detached", "detached layer", function () { picture_create("builtin:invert0r", "{}", [detached]); });
var wasAttached = Picture.filter(c, "builtin:invert0r", {}); output.rem_layer(c);
rejects("detached-after-create", "detached layer", function () { wasAttached.sample(0); }); wasAttached.dispose();
// Screen targets read the ordinary stack, never the previous Picture override.
output.rem_layer(b);
a.activate();
var finalScreen = Picture.filter(output, "builtin:invert0r", {});
evidence.screen = finalScreen.sample(0); finalScreen.render(output, 0);
insist(JSON.stringify(finalScreen.sample(0)) === JSON.stringify(evidence.screen), "no screen feedback");
finalScreen.dispose(); output.add_layer(b); awaitFrame(b); b.stop();
evidence.join = Picture.savedTransition("join", "out", "in", {style: "wipe-left", overlap: {num: 4, den: 25}});
[undefined, "local", "project"].forEach(function (clock, n) {
    evidence.placements.push(Picture.placement("grade-" + n, "builtin:invert0r", {}, clock));
});
evidence.keyedPlacement = Picture.placement("keyed", "builtin:brightness", {p1: keys}, "local");
invert.render(output, 0); invert.dispose(); join.dispose();
rejects("disposed", "disposed picture operation", function () { join.sample(0); });
// A second independent transition can take the screen immediately after disposal.
var next = Picture.transition(a, b, {style: "wipe-left", progress: .5});
var stale = Picture.filter(a, "builtin:invert0r", {}); stale.render(output, 0);
var final = Picture.filter(next, "builtin:invert0r", {}); final.render(output, 0); stale.dispose();
var ticks = 0, trigger = new TriggerController();
trigger.frame = function () {
    next.progress([0, .5, 1, .5][ticks % 4]);
    final.render(output, {frame: ticks++, cadence: {num: 25, den: 1}});
};
register_controller(trigger);
for (var tick = 0; tick < 4; ++tick) run(0);
rem_controller(trigger);
evidence.live_ticks = ticks; insist(ticks === 4, "live fader callback ticks");
echo("PICTURE:" + JSON.stringify(evidence)); quit();
