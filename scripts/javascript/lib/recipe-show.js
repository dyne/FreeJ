/* Shared runnable-show setup. Optional recipeExampleOptions supplies input paths,
 * controls and a bounded frame count for recording/replay. */
function recipeShow(name) {
    var settings = typeof recipeExampleOptions === "object" ? recipeExampleOptions : {};
    var output = new Screen(), owned = [], ticks = 0;
    function source(path) {
        var layer = new ImageLayer(); layer.open(path); output.add_layer(layer); owned.push(layer);
        var deadline = Date.now() + 3000;
        for (;;) {
            try { picture_sample(layer, 0); break; }
            catch (e) { if (String(e).indexOf("no published frame") < 0 || Date.now() >= deadline) throw e; }
            run(0);
        }
        return layer;
    }
    var a = source(settings.A || "A.png"), node;
    if (name === "dipToColor") {
        if (settings.progress === undefined) settings.progress = .5;
        node = PictureRecipes.dipToColor(a, source(settings.B || "B.png"), settings.color,
            function () { return settings.progress; });
    } else if (name === "softBackdrop") {
        node = PictureRecipes.softBackdrop(a, source(settings.B || "foreground.png"), settings.softness, settings.dim);
    } else node = PictureRecipes.duotonePrint(a, settings.ink, settings.paper, settings.contrast);
    var trigger = new TriggerController();
    trigger.frame = function () {
        node.render(output, {frame: ticks++, cadence: {num: 25, den: 1}});
        if (settings.frames && ticks >= settings.frames) {
            echo("RECIPE_EXAMPLE_COMPLETE:" + name); quit();
        }
    };
    set_fps(25); register_controller(trigger);
    if (settings.frames) while (ticks < settings.frames) run(0);
    return {controls: settings, picture: node, dispose: function () {
        rem_controller(trigger); node.dispose();
        owned.forEach(function (layer) { output.rem_layer(layer); });
    }};
}
