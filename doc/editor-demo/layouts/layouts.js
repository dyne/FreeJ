// FreeJ archive layouts. Pass media paths and the actual delivery dimensions.
// Each return value is plain JSON, usable by ImageLayer.layout or freej edit layout.
function archiveLayout(template, width, height, assets) {
    const portrait = height > width;
    const unit = Math.min(width, height) / 360;
    const px = n => Math.max(1, Math.round(n * unit));
    const margin = px(21);
    const design = {
        colors: {paper: "#F3EEDFFF", ink: "#191C1AFF", accent: "#ABD65FFF", muted: "#545951FF"},
        roles: {
            headline: {size: px(36), foreground: "$ink"},
            label: {size: px(13), foreground: "$muted"},
            body: {size: px(17), foreground: "$ink"}
        },
        formats: {portrait: {headline: {size: px(32)}}}
    };
    const type = (id, role, text, style = {}) => ({id, role, text, ...style});
    const group = (id, children, style = {}) => ({id, children, ...style});
    const photo = (id, image, style = {}) => ({id, image, height: "grow", ...style});
    let root;
    if (template === "split") {
        // Image and story share a horizontal track. Stack them for the narrow measure.
        const story = group("story", [
            type("section", "label", "PIKSEL  /  2005"),
            type("title", "headline", "Making pictures live"),
            type("caption", "body", "Kysucix, Mr.Goil and Jaromil at Piksel in Norway.")
        ], {padding: margin, gap: px(12), vertical: "center",
            width: portrait ? "grow" : Math.round(width * 0.43),
            height: portrait ? "fit" : "grow"});
        root = group("page", [photo("portrait", assets.piksel), story],
                     {direction: portrait ? "column" : "row", background: "$paper"});
    } else if (template === "cover") {
        // Anchor an opaque text plate over a full-bleed photograph.
        const plate = group("plate", [
            type("section", "label", "FIELD NOTES  /  AMSTERDAM", {foreground: "$ink"}),
            type("title", "headline", "Wintercamp")
        ], {width: Math.min(width - 2 * margin, px(280)), background: "$accent",
            gap: px(5), padding: px(15), overlay: {anchor: "bottom-left", x: margin, y: -margin}});
        root = group("page", [photo("hero", assets.wintercamp), plate]);
    } else if (template === "contact-sheet") {
        const card = (id, path, caption) => group(id, [
            photo(id + "-photo", path), type(id + "-caption", "label", caption)
        ], {gap: px(6), height: "grow"});
        root = group("page", [
            type("title", "headline", "From the FreeJ archive"),
            group("plates", [card("piksel", assets.piksel, "Piksel, Norway  /  2005"),
                             card("wintercamp", assets.wintercamp, "Wintercamp, Amsterdam  /  2009")],
                  {direction: portrait ? "column" : "row", gap: px(12), height: "grow"})
        ], {padding: margin, gap: px(14), background: "$paper"});
    } else if (template === "lower-third") {
        // Leave the canvas transparent so moving footage can show through it.
        const credit = group("credit", [
            type("speaker", "headline", "Jaromil", {foreground: "$paper"}),
            type("affiliation", "body", "FreeJ  /  Piksel 2005", {foreground: "$accent"})
        ], {padding: px(12), gap: px(2), background: "#191C1AEA"});
        root = group("page", [group("strap", [
            {id: "rule", width: px(5), height: "grow", background: "$accent"}, credit
        ], {direction: "row", width: Math.min(width - 2 * margin, px(275)),
            overlay: {anchor: "bottom-left", x: margin, y: -margin}})]);
    } else {
        throw new Error("Unknown archive layout: " + template);
    }
    return {width, height, font: assets.font, design, root};
}
