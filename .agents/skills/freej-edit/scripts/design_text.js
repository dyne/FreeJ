// FreeJ classic script. Load once with include(path), then supply the same design
// and cue objects used in an edit sequence. Call from the project directory.
function applyDesignText(layer, design, cue, width, height) {
    const format = width === height ? "square" : width > height ? "landscape" : "portrait";
    const style = resolve_title_style(JSON.stringify(design), JSON.stringify(cue), format);
    const differences = [];
    if (!layer.font(style.font.path)) throw new Error("Cannot open font " + style.font.path);
    layer.size(style.size);
    if (!/^#[a-fA-F0-9]{8}$/.test(style.foreground)) throw new Error("Expected #RRGGBBAA foreground");
    const rgba = style.foreground.slice(1).match(/../g).map(channel => parseInt(channel, 16));
    layer.color(rgba[0], rgba[1], rgba[2]);
    if (rgba[3] !== 255) differences.push("foreground alpha");
    if (style.background.toLowerCase() !== "#000000ff") differences.push("shaded black background");
    if (style.outline.width) differences.push("outline");
    if (style.padding) differences.push("padding");
    if (style.align !== "left") differences.push("text alignment");
    const [w, h] = layer.calculate_size(style.text);
    if (style.text.includes("\n") || w > style.wrap_width) differences.push("line wrapping");
    if (style.transform.scale.num !== style.transform.scale.den || style.transform.rotation)
        differences.push("title transform scale/rotation");
    let {x, y} = style.transform;
    if (style.anchor) {
        const {left, top, right, bottom} = style.safe;
        const dx = width - left - right - w, dy = height - top - bottom - h;
        x += left + (style.anchor.endsWith("left") ? 0 : style.anchor.endsWith("right") ? dx : Math.trunc(dx / 2));
        y += top + (style.anchor.startsWith("top") ? 0 : style.anchor.startsWith("bottom") ? dy : Math.trunc(dy / 2));
    }
    layer.print(style.text);
    layer.set_position(x, y);
    return {format, x, y, differences};
}
