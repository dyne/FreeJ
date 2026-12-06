// Run from the installed demo folder: freej -s 960x540 -j layout-show.js
include("layouts.js");
const assets = {font: "DejaVuSans.ttf", piksel: "freej-at-piksel2005.jpg",
                wintercamp: "dyne-at-wintercamp.jpg"};
const panel = new ImageLayer();
const overlay = new ImageLayer();
function compose(layer, template) {
    layer.layout(archiveLayout(template, get_width(), get_height(), assets));
}
compose(panel, "split");
add_layer(panel);
panel.start();
set_clear_all();
set_fps(25);
for (const template of ["split", "cover", "contact-sheet"]) {
    compose(panel, template);
    for (let frame = 0; frame < 60; ++frame) run();
}
panel.layout({width: get_width(), height: get_height(),
              root: {id: "footage", image: assets.piksel}});
compose(overlay, "lower-third");
add_layer(overlay);
overlay.set_blit("SRCALPHA");
overlay.start();
for (let frame = 0; frame < 75; ++frame) run();
quit();
