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
function traceLayoutBorder(layer, progress, {color = [193, 224, 120], spark = true} = {}) {
    if (!Number.isFinite(progress)) throw new TypeError("expected finite border progress");
    const w = layer.w, h = layer.h;
    layer.color(0, 0, 0, 0);
    layer.clear();
    if (progress <= 0 || w < 5 || h < 5) return;
    const points = [[2,2], [w-3,2], [w-3,h-3], [2,h-3], [2,2]];
    const perimeter = 2*(w+h-10);
    if (!perimeter) return;
    let remaining = Math.min(1, progress)*perimeter;
    let head = points[0];
    layer.color(...color, 255);
    for (let i=1; i<points.length && remaining>0; ++i) {
        const [ax,ay] = points[i-1], [bx,by] = points[i];
        const length = Math.abs(bx-ax) + Math.abs(by-ay);
        if (!length) continue;
        const t = Math.min(1, remaining/length);
        head = [Math.round(ax+(bx-ax)*t), Math.round(ay+(by-ay)*t)];
        layer.line(ax,ay,...head);
        remaining -= length;
    }
    if (spark && progress < 1) {
        layer.color(...color, 140);
        layer.circle_fill(...head, 2);
        layer.color(255,255,255,255);
        layer.pixel(...head);
    }
}
