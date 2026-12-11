// The show owns the transport. Its two local PCM streams include one silent
// stream and one timestamped soundtrack with a two-second media offset.
function check(ok, message) { if (!ok) throw Error(message); }
function equal(a, b) { return JSON.stringify(a) === JSON.stringify(b); }
function rejects(fn) { try { fn(); } catch (_) { return true; } return false; }

function exercise() {
    const source = new BeatSource("streams.mov", 1);
    const silent = new BeatSource("streams.mov", 0);
    const start = source.getBeatState(), rate = start.sampleRate;
    const time = frame => ({num: frame, den: rate});
    check(source.stateAt({num:Number.MAX_SAFE_INTEGER, den:Number.MAX_SAFE_INTEGER}).time === 1,
          "large rational timestamp");
    const all = source.eventsBetween(0, start.duration);
    const beats = all.filter(s => s.type === "beat");
    const oracle = JSON.parse(read_file("oracle.json"));
    check(start.duration === 30 && start.mediaOrigin === 2 && rate === 22050, "selected stream clock");
    check(silent.getBeatState().mediaOrigin === 0 && !silent.eventsBetween(0, 1000).length,
          "independent silent stream");
    check(beats.length > 35 && equal(beats.map(s => s.frame), oracle.map(b => b.sample)),
          "source and sequence beat samples");
    check(beats.every((s, i) => Math.abs(s.bpm - oracle[i].bpm) < 1e-8), "source and sequence BPM");
    check(all.every((s,i) => Object.isFrozen(s) && (!i || s.frame >= all[i-1].frame)),
          "ordered immutable queries");
    const gap = source.stateAt(15);
    check(gap.bpm === null && gap.phase === null && gap.status === "warming", "silent file gap");

    const layer = new GeometryLayer(8,8);
    check(add_layer(layer), "register beat-controlled layer");
    layer.start();
    const calls = [];
    let consistent = true, color = 0;
    function flash(event) {
        color = event.beatCount % 2 ? 0xd63377ff : 0x339955ff;
        layer.draw(g => g.clear(color));
    }
    function receive(event) {
        consistent = consistent && source.getBeatState() === event &&
            rejects(() => source.seek(0)) && rejects(() => source.advanceTo(0));
        if (event.type === "beat") flash(event);
        calls.push(event);
    }
    source.onBeat(receive);
    source.onTempoChange(receive);
    source.onOnset(receive);
    const anchor = beats[7], last = beats[14];
    const expected = all.filter(s => s.frame > anchor.frame && s.frame <= last.frame);
    check(expected.filter(s => s.type === "beat").length === 7, "catch-up interval");
    const halfEarlier = {num: anchor.frame*2-1, den: rate*2};
    const sameHop = source.eventsBetween(halfEarlier, anchor.time);
    check(sameHop.some(s => s.type === "beat") && sameHop.every(s => s.frame === anchor.frame) &&
          source.eventsBetween(anchor.time, time(anchor.frame)).length === 0, "exact endpoints");
    check(source.stateAt(halfEarlier).beatCount === anchor.beatCount - 1 &&
          source.stateAt(anchor.time).phase === 0, "fractional sample rounding");
    const quarter = source.stateAt(anchor.time + anchor.interval / 4);
    check(Math.abs(quarter.phase - 0.25) < 0.001 && quarter.lastBeat === anchor.time, "phase at lookup");
    check(calls.length === 0 && equal(source.getBeatState(), start), "silent random access");

    const at = source.seek(time(anchor.frame));
    check(at.frame === anchor.frame && at.beatCount === anchor.beatCount &&
          equal(at, source.stateAt(at.time)) && equal(at, source.getBeatState()), "seek onto beat");
    source.advanceTo(anchor.time);
    run(0);
    check(calls.length === 0 && equal(source.getBeatState(), at), "paused transport");
    let late = 0;
    source.onBeat(() => { ++late; });
    check(source.advanceTo(last.time).frame === last.frame &&
          consistent && equal(calls, expected) && late === 7, "late update and callback snapshots");
    source.dispatch();
    run(0);
    source.advanceTo(last.time);
    check(equal(calls, expected) && equal(source.eventsBetween(anchor.time,last.time), expected),
          "paused frame or query repeated an event");
    check(rejects(() => source.advanceTo(0)) && source.getBeatState().frame === last.frame,
          "backward advance must use seek");
    for (const bad of [NaN, Infinity, -1, "1", {}, {num:1,den:0}, {num:1.5,den:3},
                       {num:0,den:1e30}]) check(rejects(() => source.seek(bad)), "bad time accepted");
    check(rejects(() => source.eventsBetween(12,9)), "reversed interval");

    source.seek(anchor.time);
    check(equal(source.getBeatState(), at) && calls.length === expected.length, "quiet rewind");
    source.advanceTo(last.time);
    check(equal(calls, expected.concat(expected)) && late === 14, "loop replay");
    source.seek(0);
    source.advanceTo(last.time);
    check(late === 14 + last.beatCount, "listener registered partway missed replayed prefix");
    const tail = calls.length;
    const eof = source.advanceTo(1e9);
    check(eof.eof && eof.status === "ended" && eof.time === start.duration && eof.nextBeat === null &&
          equal(calls.slice(tail), source.eventsBetween(last.time, 1e9)), "EOF events or state");
    source.advanceTo({num:Number.MAX_SAFE_INTEGER, den:1});
    check(equal(eof, source.getBeatState()) && equal(eof, source.stateAt(1e12)), "EOF clamp");
    const afterEnd = calls.length;
    source.advanceTo(start.duration);
    check(calls.length === afterEnd && consistent, "duplicate EOF callback");
    echo("transport " + JSON.stringify({beats:beats.length, events:all.length, catchUp:expected.length,
                                        mediaOrigin:start.mediaOrigin, rate, color}));
}

try {
    exercise();
} finally {
    quit();
}
