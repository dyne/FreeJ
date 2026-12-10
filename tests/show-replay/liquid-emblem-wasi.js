// Append to liquid-emblem-live.js in the WASI vector replay probe.
const paint = liquidEmblem(160, 120);
const effects = [];
const operations = ["clear", "scale", "setLineCap", "color", "fillRect", "beginPath",
                    "moveTo", "lineTo", "closePath", "fill", "setLineWidth", "stroke"];

function render(time) {
    const commands = [];
    const target = Object.fromEntries(operations.map(name => [
        name, (...args) => commands.push([name, ...args])
    ]));
    paint(target, time);
    return renderVector(commands, effects, time);
}
function same(actual, expected, mask = 0) {
    return actual.length === expected.length &&
        actual.every((pixel, i) => (pixel >>> 0) === ((expected[i] ^ mask) >>> 0));
}
function check(value, reason) {
    if (!value) throw Error(reason);
}

const first = render(1.7);
check(first[0] === 0xff0d141d && first[9600 + 80] !== first[0], "missing emblem");
effects.push("invert0r");
check(same(render(1.7), first, 0x00ffffff), "single filter pixels differ");
effects.push("invert0r");
check(same(render(1.7), first), "two filters did not compose");
effects.shift();
const inverse = render(4.5);
effects.pop();
const second = render(4.5);
check(same(inverse, second, 0x00ffffff), "removing one filter changed the remaining effect");
check(!same(second, first) && !same(render(7.5), second), "emblem did not morph");
check(same(render(10.7), first), "emblem did not loop");
