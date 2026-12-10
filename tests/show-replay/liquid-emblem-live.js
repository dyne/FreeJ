// Run live: freej -c -s 640x640 -j tests/show-replay/liquid-emblem-live.js
function liquidEmblem(width, height) {
    const size = Math.min(width, height);
    const units = 16;
    const tau = Math.PI * 2;
    const angles = Array.from({length: 192}, (_, i) => tau * i / 192);
    const background = [13, 20, 29, 255];
    const smooth = value => {
        const x = Math.min(1, Math.max(0, value));
        return x * x * (3 - 2 * x);
    };
    const xy = (x, y) => [
        Math.round((width / 2 + x * size) * units),
        Math.round((height / 2 + y * size) * units)
    ];
    // Each radius uses the same angular origin at the top of the emblem.
    const silhouettes = [
        a => 0.239 + 0.119 * Math.exp(-2.9 * Math.abs(Math.sin(a / 2))) - 0.033 * Math.cos(2 * a),
        a => 0.309 / (Math.abs(Math.cos(a)) ** 1.24 + Math.abs(Math.sin(a)) ** 1.24) ** (1 / 1.24),
        a => 0.255 + 0.065 * Math.cos(3 * a) - 0.009 * Math.cos(6 * a)
    ];
    const coats = Array.from({length: 37}, (_, i) => {
        const f = i / 36;
        return {
            scale: 1 - 0.52 * f, dx: -0.035 * f, dy: -0.058 * f,
            color: [Math.round(15 + 24 * f), Math.round(76 + 105 * f),
                    Math.round(92 + 91 * f), 255]
        };
    });

    function contour(from, to, blend) {
        const ripple = 0.019 * Math.sin(Math.PI * blend) ** 2;
        return angles.map(a => {
            const r = from(a) * (1 - blend) + to(a) * blend +
                ripple * Math.sin(5 * a - tau * blend);
            return {x: r * Math.sin(a), y: -r * Math.cos(a)};
        });
    }

    function trace(g, points, scale, dx, dy, first = 0, last = points.length - 1) {
        g.beginPath();
        for (let i = first; i <= last; i++) {
            const p = points[i];
            const at = xy(p.x * scale + dx, p.y * scale + dy);
            if (i === first) g.moveTo(...at);
            else g.lineTo(...at);
        }
        if (first === 0 && last === points.length - 1) g.closePath();
    }

    return (g, elapsed) => {
        const t = elapsed % 9;
        const stage = Math.floor(t / 3);
        const blend = smooth((t - stage * 3 - 0.55) / 2.45);
        const points = contour(silhouettes[stage], silhouettes[(stage + 1) % 3], blend);
        g.clear();
        g.scale(1 / units, 1 / units);
        g.setLineCap("round");
        g.color(...background);
        g.fillRect(0, 0, width * units, height * units);
        for (const coat of coats) {
            trace(g, points, coat.scale, coat.dx, coat.dy);
            g.fill(...coat.color);
        }
        trace(g, points, 1, 0, 0);
        g.setLineWidth(0.0023 * size * units);
        g.stroke(85, 213, 216, 220);
        trace(g, points, 0.82, -0.015, -0.025, 156, 186);
        g.setLineWidth(0.012 * size * units);
        g.stroke(154, 255, 239, 55);
        trace(g, points, 0.82, -0.015, -0.025, 161, 181);
        g.setLineWidth(0.0046 * size * units);
        g.stroke(203, 255, 244, 218);
    };
}

if (typeof LIQUID_EMBLEM_REPLAY === "undefined") {
    const width = get_width(), height = get_height();
    const screen = new Screen();
    const layer = new VectorLayer(width, height);
    const keyboard = new KeyboardController();
    const paint = liquidEmblem(width, height);
    const filters = [new Filter("Invert0r"), new Filter("Invert0r")];
    let finished = false, passes = 0;
    keyboard.pressed_esc = keyboard.pressed_q = () => { finished = true; };
    if (!register_controller(keyboard)) throw Error("Could not register quit keys");
    set_clear_all();
    set_fps(25);
    screen.add_layer(layer);
    layer.activate();
    echo("Liquid emblem: 9-second loop. Focus the window and press Esc or Q to quit.");
    const start = Date.now();
    while (!finished) {
        const t = ((Date.now() - start) % 9000) / 1000;
        const count = t < 3 ? 0 : t < 6 ? 1 : 2;
        while (passes < count) layer.add_filter(filters[passes++]);
        while (passes > count) layer.rem_filter(filters[--passes]);
        layer.draw(g => paint(g, t));
        run();
    }
    while (passes) layer.rem_filter(filters[--passes]);
    quit();
}
