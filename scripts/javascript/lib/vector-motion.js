/* Frame-independent authoring helpers. The output is ordinary VectorLayer cue commands. */
var VectorMotion = (function () {
    "use strict";

    function finite(value, name) {
        if (typeof value !== "number" || !Number.isFinite(value))
            throw Error(name + " must be finite");
        return value;
    }

    function clamp(value) { return Math.min(1, Math.max(0, value)); }

    function ease(progress, style = "ease-in-out") {
        const t = clamp(finite(progress, "progress"));
        if (style === "linear") return t;
        if (style === "ease-in") return t * t * t;
        if (style === "ease-out") return 1 - (1 - t) ** 3;
        if (style === "ease-in-out") return t * t * (3 - 2 * t);
        throw Error("unknown easing style");
    }

    function spring(seconds, frequency = 2.5, damping = 0.45) {
        const time = Math.max(0, finite(seconds, "time"));
        if (!(finite(frequency, "frequency") > 0) || frequency > 1000 ||
            finite(damping, "damping") < 0 || damping > 10)
            throw Error("spring requires a positive frequency up to 1000 Hz and damping between 0 and 10");
        if (!time) return 0;
        const w = 2 * Math.PI * frequency;
        if (damping === 0) return 1 - Math.cos(w * (time % (1 / frequency)));
        if (Math.abs(damping - 1) < 1e-8) {
            const x = w * time;
            return x > 750 ? 1 : 1 - (1 + x) * Math.exp(-x);
        }
        if (damping < 1) {
            const envelope = Math.exp(-damping * w * time);
            if (!envelope) return 1;
            const ratio = Math.sqrt(1 - damping * damping);
            const phase = w * ratio * (time % (1 / (frequency * ratio)));
            return 1 - envelope * (Math.cos(phase) + damping / ratio * Math.sin(phase));
        }
        const spread = damping + Math.sqrt(damping * damping - 1);
        const slow = -w / spread, fast = -w * spread;
        return 1 - (fast * Math.exp(slow * time) - slow * Math.exp(fast * time)) / (fast - slow);
    }

    function time(seconds, {start = 0, duration = 1, rate = 1, offset = 0,
                            index = 0, stagger = 0, mode = "clamp"} = {}) {
        if (!(finite(duration, "duration") > 0) || !Number.isSafeInteger(index) || index < 0)
            throw Error("time requires positive duration and a nonnegative integer index");
        const local = finite(seconds, "time") - finite(start, "start") - index * finite(stagger, "stagger");
        const phase = finite((local * finite(rate, "rate") + finite(offset, "offset")) / duration, "phase");
        if (mode === "clamp") return clamp(phase);
        if (mode === "repeat") return phase - Math.floor(phase);
        if (mode === "pingpong") return 1 - Math.abs(phase - 2 * Math.floor(phase / 2) - 1);
        throw Error("unknown time remapping mode");
    }

    function pivot(x, y, {angle = 0, sx = 1, sy = sx, dx = 0, dy = 0} = {}) {
        finite(x, "pivot x");
        finite(y, "pivot y");
        const c = Math.cos(finite(angle, "angle")), s = Math.sin(angle);
        const a = c * finite(sx, "scale x"), b = s * sx;
        const d = c * finite(sy, "scale y"), k = -s * sy;
        return [a, b, k, d, x - a * x - k * y + finite(dx, "translate x"),
                y - b * x - d * y + finite(dy, "translate y")];
    }

    function compose(left, right) {
        const [a,b,c,d,x,y] = left, [e,f,g,h,u,v] = right;
        return [a*e+c*f, b*e+d*f, a*g+c*h, b*g+d*h, a*u+c*v+x, b*u+d*v+y];
    }

    function repeat(commands, copies, step) {
        if (!Array.isArray(commands) || !Number.isSafeInteger(copies) || copies < 0 || copies > 256 ||
            copies * (commands.length + 3) > 65536 ||
            !Array.isArray(step) || step.length !== 6 || [...step].some(x => !Number.isFinite(x)))
            throw Error("repeater requires a bounded command list, count and affine step");
        let matrix = [1,0,0,1,0,0];
        const out = [];
        for (let i = 0; i < copies; ++i) {
            if (matrix.some(x => !Number.isFinite(x))) throw Error("repeater transform overflow");
            out.push(["save"], ["transform", ...matrix]);
            for (const command of commands) out.push(command);
            out.push(["restore"]);
            if (i + 1 < copies) matrix = compose(matrix, step);
        }
        return out;
    }

    const arity = new Map([
        ["beginPath", 1], ["moveTo", 3], ["lineTo", 3],
        ["quadraticCurveTo", 5], ["bezierCurveTo", 7], ["closePath", 1],
    ]);

    function morph(from, to, progress) {
        const t = finite(progress, "morph progress");
        if (!Array.isArray(from) || !Array.isArray(to) || !from.length ||
            from.length !== to.length || from.length > 65536)
            throw Error("morph needs matching ordered path commands");
        if (!["beginPath", "moveTo"].includes(from[0]?.[0]))
            throw Error("start the morph with a path or contour");
        let contour = false;
        return Array.from(from, (a, i) => {
            const b = to[i];
            if (!Array.isArray(a) || !Array.isArray(b) || a[0] !== b[0] ||
                arity.get(a[0]) !== a.length || a.length !== b.length)
                throw Error("morph contours must have corresponding commands");
            if (a[0] === "beginPath") contour = false;
            else if (a[0] === "moveTo") contour = true;
            else if (!contour) throw Error("start each morph contour with moveTo");
            else if (a[0] === "closePath") contour = false;
            return [a[0], ...Array.from(a.slice(1), (v, n) => {
                const x = finite(v, "from coordinate"), y = finite(b[n + 1], "to coordinate");
                return finite(x + (y - x) * t, "morphed coordinate");
            })];
        });
    }

    function sampleOpen(path, steps, callback) {
        if (!path || typeof path.contourCount !== "function" || path.contourCount() !== 1 || path.isClosed() ||
            !Number.isSafeInteger(steps) || steps < 2 || steps > 2048)
            throw Error("expected one open contour and 2 to 2048 samples");
        const length = path.length();
        for (let i = 0; i <= steps; ++i) {
            const distance = length * i / steps;
            const [x,y] = path.pointAtDistance(distance), [dx,dy] = path.tangentAtDistance(distance);
            callback(x, y, -dy, dx, distance, i / steps);
        }
    }

    function offset(path, distance, steps = 64) {
        finite(distance, "offset");
        const out = [["beginPath"]];
        sampleOpen(path, steps, (x, y, nx, ny, _, fraction) => {
            out.push([fraction === 0 ? "moveTo" : "lineTo", x + nx * distance, y + ny * distance]);
        });
        return out;
    }

    function ribbon(path, width, steps = 64) {
        const first = [], second = [];
        sampleOpen(path, steps, (x, y, nx, ny, distance, fraction) => {
            const half = finite(typeof width === "function" ? width(distance, fraction) : width, "width") / 2;
            if (half < 0 || half > 32767) throw Error("width is out of range");
            first.push([x + nx * half, y + ny * half]);
            second.push([x - nx * half, y - ny * half]);
        });
        return [["beginPath"], ...first.concat(second.reverse()).map(([x,y], i) =>
            [i ? "lineTo" : "moveTo", x, y]), ["closePath"]];
    }

    return Object.freeze({ease, spring, time, pivot, repeat, morph, offset, ribbon});
}());
