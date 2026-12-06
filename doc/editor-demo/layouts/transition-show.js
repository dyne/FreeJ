// Run from the installed layouts directory. Set reducedMotion for a static
// reveal with the same cue timings and the caption fade.
include("motion.js");
const reducedMotion = false;
const W = get_width(), H = get_height(), portrait = H > W;
const px = n => Math.max(1, Math.round(n * Math.min(W,H)/360));
const view = {width:W, height:H};
const boxes = measure_layout({...view, root:{id:"stage", direction:portrait?"column":"row", children:[
    {id:"first", height:"grow"}, {id:"second", height:"grow"},
    {id:"credit", width:Math.min(W-2*px(18),px(272)), height:px(96),
     overlay:{anchor:"bottom-right", x:-px(18), y:-px(18)}}
]}}).boxes;
function attach(layer) {
    add_layer(layer);
    layer.start();
    return layer;
}
const photo = attach(new ImageLayer("freej-at-piksel2005.jpg"));
photo.place(boxes.stage, "cover");
function plate(box, label, title, background, ink) {
    const layer = new ImageLayer();
    layer.layout({width:Math.round(box.width), height:Math.round(box.height), font:"DejaVuSans.ttf",
        root:{id:"card", background, padding:px(14), gap:px(4), vertical:"center", children:[
            {id:"label", text:label, size:px(12), foreground:ink},
            {id:"title", text:title, size:px(24), foreground:ink}
        ]}});
    return attach(layer);
}
const first = plate(boxes.first,"FREEJ ARCHIVE","Field notes","#19221FFF","#F4F0E6FF");
const second = plate(boxes.second,"NORWAY  /  2005","Piksel","#C1E078FF","#19221FFF");
const credit = plate(boxes.credit,"LIVE VISUALS  /  PIKSEL","Making pictures live","#19221FFF","#F4F0E6FF");
const border = attach(new GeometryLayer(Math.round(boxes.credit.width), Math.round(boxes.credit.height)));
border.set_blit("SRCALPHA");
const shutter = (box, edge) => layoutTransition(view, box, {
    hold:8, exit:{frames:22, edge, ease:"ease-in-out"}, reducedMotion
});
const firstAt = shutter(boxes.first, portrait?"top":"left");
const secondAt = shutter(boxes.second, portrait?"bottom":"right");
const creditAt = layoutTransition(view, boxes.credit, {
    at:26, enter:{frames:15, edge:"right", fade:true}, hold:50,
    exit:{frames:15, edge:"bottom", fade:true}, reducedMotion
});
set_clear_all();
set_fps(25);
for (let frame=0; frame<=144; ++frame) {
    const shutterFrame = Math.min(frame,144-frame);
    first.place(firstAt(shutterFrame));
    second.place(secondAt(shutterFrame));
    const box = creditAt(frame);
    credit.place(box);
    border.place(box);
    const trace = (frame-40)/30;
    if (frame>=40 && frame<=70)
        traceLayoutBorder(border, reducedMotion ? 1 : trace, {spark:!reducedMotion});
    run();
}
quit();
