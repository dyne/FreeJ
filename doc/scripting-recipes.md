# Reusable picture recipes

Include `lib/picture.js` and `lib/recipes.js` from the installed JavaScript
directory. `PictureRecipes.describe()` publishes the shared graph table,
defaults, ranges and contexts. `expand(name, controls)` returns that graph with
validated controls; `build(expansion, inputs)` executes it live. The wrappers
below use precisely those functions. Each instance owns its plugin placements;
`dispose()` releases the whole recipe without disposing caller-owned inputs.

| Wrapper | Defaults and ranges | Expansion and required catalog IDs |
|---|---|---|
| `dipToColor(A,B,color,progress)` | RGB `[0,0,0]`, progress `0`; components and progress `[0,1]` | Four `builtin:curves` maps make an opaque solid; two `builtin:blend` segments A→solid→B. Progress may be a number, live function or linear numeric keys. |
| `softBackdrop(background,foreground,softness,dim)` | softness `.05`, dim `.35`; both `[0,1]` | `builtin:squareblur` p1=softness → `builtin:brightness` p1=(1−dim)/2 on background → `builtin:cairoblend` normal, opacity 1 with foreground as input 2. |
| `duotonePrint(target,ink,paper,contrast)` | ink `[.08,.12,.2]`, paper `[.95,.9,.75]`, contrast `.5`; all components/contrast `[0,1]` | `builtin:luminance` → `builtin:contrast0r` → three `builtin:curves` channel maps from ink to paper. `.5` is neutral contrast. |

Curves disable their graph overlay with p2=false and use two points, p4=.2,
(p7,p8)=(0,low), (p9,p10)=(1,high),
with channel p1=0/.1/.2 for R/G/B, .3 for alpha. Solid maps have equal low/high;
the alpha map sets both to 1. This supplies exact opaque midpoint color without
an external generator asset. Blend uses its native `/255` arithmetic and exact
endpoints. Its midpoint quantizes the factor to 127/255. The print recipe is a
real two-color map; no monochrome fallback is needed. Native luminance weights
are 30/59/11, and curves round each mapped byte. RGB colors are normalized values
in the existing effect working space. Alpha passes through the print chain.

Background blur is a square box kernel proportional to the larger dimension,
with the plugin's clipped-edge averaging. Zero softness bypasses its averaging.
Dim 0 preserves brightness and 1 makes the background black. Only the background
enters that chain. Foreground alpha and sharp opaque boundary pixels are
composited afterward through Cairo's straight-alpha adapter. Supply aligned,
full-canvas inputs; create the desired foreground crop/scale/matte upstream.

`examples/javascript/dip-to-color.js`, `examples/javascript/soft-backdrop.js`,
and `examples/javascript/duotone-print.js` are runnable live shows in the static
archive. The shipped transition cards provide aligned inputs and bounded
wrappers. From the extracted package root:

```sh
cd examples/transitions
../../bin/freej -c -s 32x16 -j dip.js
../../bin/freej -c -s 32x16 -j backdrop.js
../../bin/freej -c -s 32x16 -j print.js
```

The wrappers include the sibling `examples/lib` helpers and use the local
`A.png`, `B.png` and `foreground.png`. They each finish after 25 frames, printing
`RECIPE_EXAMPLE_COMPLETE:NAME` (startup quit exits 1). In a regular SDK install,
the original examples and libraries are under `share/doc/freej/scripts/javascript`;
the cards and wrappers are under `share/doc/freej/editor/transitions`. Copy the
cards into a working directory with the matching libraries, or use the static
archive layout above. A calling
show can set `recipeExampleOptions` before including the example, supplying `A`,
`B`, controls and an optional bounded `frames` count. The dip show exposes
`dipShow.controls.progress` for a live fader. Dispose the show when replacing it.

## Saved authoring

`lower(expansion, sequence, bindings, {id,firstFrame,frames})` returns a new L4
sequence document. The original document and audio records are preserved.
Bindings name explicit video clip occurrences. Inputs must span the same whole
time-range interval; mixers require one shared video track. Existing mixers
consuming those occurrences are rejected. The convenience lowering accepts
unprocessed clip templates without clip effects or animated transforms. Place
existing treatment explicitly using L4's scope chains instead of silently
changing a local clock. The native sequence validator remains authoritative for
IDs, media handles, geometry and capability limits.

Backdrop lowering places its two filters on the background clip and emits one
normal Cairo composite with ordered background/foreground inputs. The foreground
clip's static transform is retained. Print lowering emits an ordered clip chain.
`filters(expansion,inputName,outputNode,prefix,clock)` also returns a linear L4
filter chain for explicit clip, track or before/after-title placement. All saved
parameters use the same graph table and one-based pN mapping as the live graph.

For a timed dip, set progress with
`timedProgress(firstFrame,frames,sequence.cadence)` before expanding. Use an odd
frame count of at least three, so an exact solid midpoint is sampled. Sources
must be unfaded full-canvas `fill` templates without transformed bounds. Lowering
splits their explicit source ranges into two nonoverlapping mixer segments and
creates separate opaque-solid clip occurrences with the shared curves chain.
At inactive endpoints the live graph's second/first blend is an exact identity;
the saved segments therefore use the same pixel law. Timed progress inserts its
exact rational midpoint knot in both live stages; use frame clocks for saved
replay, including fractional cadence and nonzero frame origins. No implicit matte, audio
fade or new audio cut is introduced. Existing template ranges must cover the
requested interval; invalid saved documents fail the ordinary atomic validator.

```js
var ramp = PictureRecipes.timedProgress(0, 5, sequence.cadence);
var graph = PictureRecipes.expand("dipToColor", {color: [.2,.4,.6], progress: ramp});
var saved = PictureRecipes.lower(graph, sequence, {A: "shot-a", B: "shot-b"},
    {id: "dip", firstFrame: 0, frames: 5});
// Serialize saved as JSON, then use freej edit validate/render normally.
```

Serialized expansions can be reopened through `build`, which rechecks all
dependencies and rejects a graph that differs from the shared table. A changed
table requires intentional regeneration rather than silently changing a saved
graph's meaning. Missing dependencies report their
exact ID. History/determinism metadata remains the catalog's own classification;
the recipe does not promise random-access reproducibility for unclassified
upstream implementations beyond the tested locked bundle.
