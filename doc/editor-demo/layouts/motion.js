// Move between two measured slots (for example a monitor inset and full bleed).
function interpolateLayoutBox(from, to, progress) {
    if (!Number.isFinite(progress)) throw new TypeError("expected finite layout progress");
    const t = Math.max(0, Math.min(1, progress));
    const lerp = (a,b) => a+(b-a)*t;
    return {x:lerp(from.x,to.x), y:lerp(from.y,to.y),
            width:lerp(from.width,to.width), height:lerp(from.height,to.height),
            opacity:lerp(from.opacity ?? 1,to.opacity ?? 1)};
}

// Compile a cue once. Sample it at an absolute show frame for playback, seeks,
// reverse playback, or synchronization to an external transport.
function layoutTransition(viewport, box, options = {}) {
    function frames(value, name) {
        if (!Number.isSafeInteger(value) || value < 0)
            throw new RangeError(name + " must be a nonnegative frame count");
        return value;
    }
    const {x, y, width, height, opacity = 1} = box;
    if (![x, y, width, height, viewport.width, viewport.height, opacity].every(Number.isFinite) ||
        width < 0 || height < 0 || viewport.width <= 0 || viewport.height <= 0 ||
        opacity < 0 || opacity > 1)
        throw new RangeError("invalid transition geometry or opacity");
    const at = frames(options.at ?? 0, "at");
    const hold = options.hold === undefined && !options.exit ? Infinity : frames(options.hold, "hold");
    const easings = new Map([
        ["linear", t => t], ["ease-in", t => t*t*t],
        ["ease-out", t => 1-(1-t)**3], ["ease-in-out", t => t*t*(3-2*t)]
    ]);
    function phase(spec, defaultEase) {
        const duration = frames(spec?.frames ?? 0, "frames");
        const ease = easings.get(spec?.ease ?? defaultEase);
        if (!ease) throw new RangeError("unknown transition easing");
        let dx = 0, dy = 0;
        switch (spec?.edge) {
        case undefined: break;
        case "left": dx = -width-x; break;
        case "right": dx = viewport.width-x; break;
        case "top": dy = -height-y; break;
        case "bottom": dy = viewport.height-y; break;
        default: throw new RangeError("unknown viewport edge");
        }
        if (options.reducedMotion) { dx = 0; dy = 0; }
        return {duration, ease, outside:{x:x+dx,y:y+dy,width,height,opacity:spec?.fade ? 0 : opacity}};
    }
    const rest = {x, y, width, height, opacity};
    const enter = phase(options.enter, "ease-out");
    const exit = phase(options.exit, "ease-in");
    function sample(phase, away, hidden = false) {
        const current = interpolateLayoutBox(rest, phase.outside, away);
        if (hidden) current.opacity = 0;
        return current;
    }
    return function(frame) {
        if (!Number.isSafeInteger(frame)) throw new TypeError("expected an integer show frame");
        const t = frame-at;
        if (t < 0) return sample(enter, 1, true);
        if (t < enter.duration) return sample(enter, 1-enter.ease(t/enter.duration));
        const elapsed = t-enter.duration-hold;
        if (elapsed < 0) return sample(enter, 0);
        if (elapsed < exit.duration) return sample(exit, exit.ease(elapsed/exit.duration));
        return sample(exit, 1, true);
    };
}

// Draw into a dedicated transparent GeometryLayer. Progress 0..1 walks the
// perimeter clockwise at constant distance per unit of progress.
var traceLayoutBorder = (() => {
    const borders = new WeakMap();
    return function traceLayoutBorder(layer, progress, {color = [193, 224, 120], spark = true} = {}) {
        if (!Number.isFinite(progress)) throw new TypeError("expected finite border progress");
        const w = layer.w, h = layer.h;
        let border = borders.get(layer);
        if (border && (border.w !== w || border.h !== h)) {
            borders.delete(layer);
            border = undefined;
        }
        layer.draw(g => {
            g.clear(0);
            if (progress <= 0 || w < 5 || h < 5 || (w === 5 && h === 5)) return;
            if (!border) {
                const path = layer.path().moveTo(2, 2).lineTo(w-3, 2)
                    .lineTo(w-3, h-3).lineTo(2, h-3).closePath();
                border = {w, h, path};
                borders.set(layer, border);
            }
            const [red, green, blue] = color;
            const rgb = ((red & 255) << 24) | ((green & 255) << 16) | ((blue & 255) << 8);
            g.stroke(border.path, {end:progress, color:rgb | 255});
            if (spark && progress < 1) {
                const head = border.path.pointAt(progress).map(Math.round);
                g.circle_fill(...head, 2, rgb | 140);
                g.pixel(...head, 0xffffffff);
            }
        });
    };
})();
