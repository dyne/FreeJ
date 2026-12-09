// Run beside join.json and the two MOV files. See the editing guide for commands.
include("../lib/picture.js");
include("../lib/recipes.js");

var template = JSON.parse(read_file("join.json"));
template.id = "two-shot-dip";
delete template.transitions;
var frames = 5;
template.clips.forEach(function (clip) {
    clip.at = {num: 0, den: 1};
    clip.range = {unit: "time", start: {num: 5, den: 25}, end: {num: 10, den: 25}};
});

var progress = PictureRecipes.timedProgress(0, frames, template.cadence);
var graph = PictureRecipes.expand("dipToColor", {color: [.2, .4, .6], progress: progress});
var saved = PictureRecipes.lower(graph, template, {A: "shot-a", B: "shot-b"}, {id: "dip", frames: frames});
echo("FREEJ_PROJECT " + JSON.stringify(saved));
quit();
