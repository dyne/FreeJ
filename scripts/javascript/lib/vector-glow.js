/* Compile one stroke into two tinted alpha halos and a sharp Cairo core. */
var VectorGlow = (function () {
    "use strict";

    const geometry = new Set([
        "moveTo", "lineTo", "quadraticCurveTo", "bezierCurveTo", "closePath", "rect", "arc",
    ]);

    function stroke(path, {
        width = 2,
        wideRadius = 9, wideTint = 0x4488ffff, wideGain = 0.8,
        narrowRadius = 3, narrowTint = 0x99ccffff, narrowGain = 0.9,
        coreColor = 0xffffffff, coreOpacity = 1,
    } = {}) {
        if (!Array.isArray(path) || !path.length || path.length > 20000 ||
            [...path].some(command => !Array.isArray(command) || !geometry.has(command[0])))
            throw Error("glow requires a bounded list of Cairo path commands");
        if (!Number.isFinite(width) || width <= 0 || width > 32767)
            throw Error("glow stroke width is out of range");
        for (const radius of [narrowRadius, wideRadius])
            if (!Number.isInteger(radius) || radius < 0 || radius > 128)
                throw Error("glow blur radius must be an integer from 0 to 128");
        for (const tint of [narrowTint, wideTint, coreColor])
            if (!Number.isInteger(tint) || tint < 0 || tint > 0xffffffff)
                throw Error("glow colors must be packed RGBA");
        for (const gain of [narrowGain, wideGain, coreOpacity])
            if (!Number.isFinite(gain) || gain < 0 || gain > 1)
                throw Error("glow gains must be between zero and one");

        const stroke = [["beginPath"], ...path, ["setLineWidth", width],
                        ["setLineCap", "round"], ["setLineJoin", "round"], ["stroke"]];
        const commands = [];
        for (const [radius, tint, gain] of [[wideRadius, wideTint, wideGain],
                                             [narrowRadius, narrowTint, narrowGain]]) {
            if (gain === 0) continue;
            commands.push(["beginGroup"], ["clear", tint], ["beginMask"], ["color", 0xffffffff],
                          ...stroke, ["blurMask", radius], ["endMask"], ["endGroup", gain]);
        }
        if (coreOpacity > 0)
            commands.push(["beginGroup"], ["color", coreColor], ...stroke, ["endGroup", coreOpacity]);
        return commands;
    }

    return Object.freeze({stroke});
}());
