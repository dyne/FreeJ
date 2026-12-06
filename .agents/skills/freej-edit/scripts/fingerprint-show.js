// A two-ink performance for the classic FreeJ host. See references/drawing.md.
const live = false;
const seed = 1207;
const accentPixels = 9;
const reducedMotion = false;
const moviePath = "";
const palette = {
    key: 0x182b31ff,
    accent: 0xbc4628ff,
    tip: 0xfbb550ff,
    paper: 0xe8dbc4ff,
    tide: 0xc3cbc0ff,
    shoal: 0xd4d8c6ff
};

const scoreFrames = 80;
const clamp = (value, low, high) => Math.min(high, Math.max(low, value));

function makeFingerprint(overlay, width, height) {
    if (!Number.isFinite(accentPixels)) throw new Error("Use a finite number of accent pixels");
    const scale = Math.min(width, height) / 280;
    const centerX = width * 0.5;
    const centerY = height * (height > width ? 0.46 : 0.5);
    const count = 16;
    const ridges = [];
    let state = seed >>> 0;
    for (let index = 0; index < count; ++index) {
        state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
        const variation = state / 0x100000000 - 0.5;
        const radius = 9 + index * 6 + variation * 1.6;
        const start = 1.38 - index * 0.042 + variation * 0.09;
        const sweep = 2 * Math.PI - (0.46 + variation * 0.16);
        const path = overlay.path();
        for (let step = 0; step <= 64; ++step) {
            const angle = start + sweep * step / 64;
            const across = Math.cos(angle), along = Math.sin(angle);
            const x = centerX + scale * (radius * (0.81 * across + 0.22 * along)
                + radius * 0.07 * Math.sin(2 * angle) + 10 - index * 1.3);
            const y = centerY + scale * (radius * (1.05 * along - 0.12 * across)
                + radius * 0.08 * Math.cos(2 * angle) - 7);
            if (step === 0) path.moveTo(x, y);
            else path.lineTo(x, y);
        }
        ridges.push(path);
    }

    const maxSlip = Math.min(16, Math.floor(Math.min(width, height) / 25));
    const throwPixels = clamp(Math.round(accentPixels), 0, maxSlip);
    function draw(reveal, displacement) {
        const travel = (reducedMotion ? 1 : clamp(reveal, 0, 1)) * ridges.length;
        const slip = reducedMotion ? 0 : clamp(Math.round(displacement), -maxSlip, maxSlip);
        const offset = [slip, 0];
        const tipRadius = Math.max(2, Math.round(2.6 * scale));
        overlay.draw(ink => {
            ink.clear(0);
            // Both plates share the same coordinates on the overprinted ridges.
            for (let i = 0; i < travel; ++i) {
                if (i % 2 === 0 || i === 5)
                    ink.stroke(ridges[i], {end: Math.min(1, travel - i), color: palette.accent, offset});
            }
            for (let i = 0; i < travel; ++i) {
                // Leave two ridges in the warm ink when the plates register.
                if (i !== 0 && i !== 5)
                    ink.stroke(ridges[i], {end: Math.min(1, travel - i), color: palette.key});
            }
            if (travel > 0 && travel < ridges.length) {
                const index = Math.ceil(travel) - 1;
                const point = ridges[index].pointAt(travel - index);
                const tipX = point[0] + (index === 0 || index === 5 ? slip : 0);
                ink.circle_fill(Math.round(tipX), Math.round(point[1]), tipRadius, palette.tip);
            }
        });
    }
    return {draw, throwPixels};
}

function fingerprintCue(frame, throwPixels) {
    const reveal = clamp((frame - 6) / 32, 0, 1);
    const pulse = clamp(1 - Math.abs(frame - 50) / 5, 0, 1);
    return {reveal, displacement: throwPixels * pulse};
}

function bindFingerprintKeys(input, throwPixels) {
    const keyboard = new KeyboardController();
    const steps = 20;
    function scrub(step) {
        input.reveal = clamp(step, 0, steps) / steps;
    }
    keyboard.pressed_left = () => scrub(Math.round(input.reveal * steps) - 1);
    keyboard.pressed_right = () => scrub(Math.round(input.reveal * steps) + 1);
    keyboard.pressed_home = () => scrub(0);
    keyboard.pressed_end = () => scrub(steps);
    let leftSlip = false, rightSlip = false;
    function registerPlates() {
        input.displacement = throwPixels * (Number(rightSlip) - Number(leftSlip));
    }
    keyboard.pressed_j = () => { leftSlip = true; registerPlates(); };
    keyboard.released_j = () => { leftSlip = false; registerPlates(); };
    keyboard.pressed_l = () => { rightSlip = true; registerPlates(); };
    keyboard.released_l = () => { rightSlip = false; registerPlates(); };
    keyboard.pressed_esc = () => { input.finished = true; };
    if (!register_controller(keyboard)) throw new Error("Could not register the fingerprint keyboard");
}

function drawPaper(paper, width, height, frame) {
    const side = Math.min(width, height);
    const phase = frame / 26;
    paper.draw(ink => {
        ink.clear(palette.paper);
        ink.circle_fill(Math.round(width * 0.18 + side * 0.32 * Math.sin(phase)),
            Math.round(height * 0.02), Math.round(side * 0.70), palette.tide);
        ink.circle_fill(Math.round(width * 0.90 + side * 0.24 * Math.sin(phase + 2.2)),
            Math.round(height * 0.96), Math.round(side * 0.64), palette.shoal);
    });
}

function playFingerprint() {
    const width = get_width(), height = get_height();
    const screen = new Screen();
    const underlay = moviePath ? new MovieLayer(moviePath) : new GeometryLayer(width, height);
    const overlay = new GeometryLayer(width, height);
    const fingerprint = makeFingerprint(overlay, width, height);
    const input = {reveal: 0, displacement: 0, finished: false};
    if (live) {
        bindFingerprintKeys(input, fingerprint.throwPixels);
        echo("Fingerprint keys: Left/Right scrub, Home/End jump, J/L slip, Esc quits");
    }
    set_clear_all();
    set_fps(24);
    let frame = 0;
    while (live ? !input.finished : frame < scoreFrames) {
        const cue = live ? input : fingerprintCue(frame, fingerprint.throwPixels);
        if (!moviePath && (frame === 0 || !reducedMotion)) drawPaper(underlay, width, height, frame);
        fingerprint.draw(cue.reveal, cue.displacement);
        if (frame === 0) {
            screen.add_layer(underlay);
            screen.add_layer(overlay);
            if (moviePath) underlay.place({x: 0, y: 0, width, height}, "cover");
            overlay.set_blit("SRCALPHA");
        }
        run();
        ++frame;
    }
    if (!live) echo(`Fingerprint show rendered ${frame} frames`);
    quit();
}

playFingerprint();
