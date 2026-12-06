// Run from the installed layouts folder. The inset is a separate live drawing.
const picture = new ImageLayer("dyne-at-wintercamp.jpg");
const scope = new GeometryLayer(160, 64);
add_layer(picture);
add_layer(scope);
const w = get_width(), h = get_height();
const insetWidth = Math.round(Math.min(w, h) * 0.56);
const margin = Math.round(Math.min(w, h) * 0.04);
const slots = measure_layout({width:w, height:h, root:{id:"stage", children:[
    {id:"picture", height:"grow"},
    {id:"scope", width:insetWidth, height:Math.round(insetWidth * 0.4),
     overlay:{anchor:"bottom-right", x:-margin, y:-margin}}
]}}).boxes;
picture.place(slots.picture, "cover");
scope.place(slots.scope);
picture.start();
scope.start();
set_fps(25);
set_clear_all();
for (let frame = 0; frame < 150; ++frame) {
    scope.color(25, 28, 26, 255);
    scope.clear();
    scope.color(171, 214, 95, 255);
    for (let x = 0; x < 160; x += 5) {
        const height = 25 + Math.round(18 * Math.sin((x + frame * 3) / 23));
        scope.rectangle_fill(x, 60 - height, x + 2, 60);
    }
    run();
}
quit();
