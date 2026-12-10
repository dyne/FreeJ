# Retained SVG layer and element API

The native FreeJ compatibility and static profiles expose `SVGLayer` and
`LunaSvgLayer` when built with LunaSVG. The FreeJ WASI package exposes
`SvgAsset` inside the same scene JavaScript in browsers and Node.

## Author artwork

| What you want to move | What to export |
| --- | --- |
| The whole bolt | One `<g id="bolt">` containing its washer and shank. Transform the group to move both. |
| The washer with a hole | One `<path id="washer" fill-rule="evenodd">` with outer and inner contours. The hole shows the layer below. |
| The shank on its own | A second path under the group. The example uses an anonymous `<path class="shank">` and finds it with `query("#bolt > .shank")`. |

Set unique XML `id` attributes in your editor and check the exported SVG.
Editor layer names and labels can export as metadata or disappear. The script
matches the exact XML ID, with case preserved. Keep authored groups on export.
Flattening a group into one compound path leaves one transformable part.
Independent paths stay independent even when their colors or outlines match.
Choose an ID for each part you want to keep addressing across artwork revisions.

The bundled artwork has a 100 × 50 user-unit viewBox and a 200 × 100 intrinsic
viewport. Its bolt is translated to `(30, 25)` in viewBox units. The example
captures the group's authored matrix, then applies an absolute pose for each
elapsed time. The shank starts at `(10, 0)` in the bolt's local axes. It resets
to its authored pose before rotating around that pivot. The washer's center
renders transparently and its bounds can still register a hit.

### Run the bolt and washer

In the extracted static package, change to `freej/examples/svg` and run
`../../bin/freej -s 320x192 -j bolt-washer.js`. For a CMake installation,
use the directory `share/doc/freej/examples/svg` under the install prefix and
put that installation's `freej` on PATH. The show runs for two seconds, changes
the square's paint, then quits. Copy `bolt-washer.js` and `bolt-washer.svg`
together when starting a show. The compatibility build needs its configured
runtime libraries on the loader path.

Serve the extracted WASI package on local HTTP or HTTPS and open
`examples/svg.html`. Play the scene and click the square to recolor it. Use
`node examples/render-node.mjs examples/retained-svg.js svg-frame.rgba 0.5`
from the package root to render the same scene at 0.5 seconds in Node 24.
The packaged scene includes the XML from `examples/bolt-washer.svg`.

## Layer and asset

“Both” means native FreeJ and the WASI scene (browser and Node). Coordinates
and dimensions use finite numbers. Lookups and edits expect strings wherever
a path, ID, selector, name, or CSS value is specified.

| API | Host | Result and failure behavior |
| --- | --- | --- |
| `new SVGLayer(width, height)` | Native | Empty Layer using the default SVG backend. Positive integer layer pixels, up to 16383 wide and 32767 high. Throws on invalid size, unavailable renderer, or initialization failure when registered. |
| `new LunaSvgLayer(width, height)` | Native | Same interface and dimensions, explicitly selects LunaSVG. |
| `layer.open(path)`, `layer.loadSVG(xml)` | Native | Replace from a file path relative to the working directory or an XML string. Returns `true` for success and `false` for an unreadable file or rejected artwork. Invalid arguments throw. A failed replacement preserves the previous document and its parts. |
| `layer.close()` | Native | Releases the document, returns `undefined`, and invalidates every part. The layer can load again. |
| `new SvgAsset(xml)` | WASI | Parses a string or a non-shared `Uint8Array` of SVG XML. Throws for wrong arguments, rejected artwork, or limits. A scene can load 16 assets and up to 2 MiB of XML across those assets. |
| `frame.svg(asset)` | WASI | A layer handle for compositing in the current frame. The asset must belong to this scene. The frame dimensions are multiples of 8 in 8–1024 pixels. A frame accepts up to 16 layers, effects, and composites in total. Invalid assets or render failures throw. |
| `asset.stats()` | WASI | Returns cumulative `{parses, layouts, frameRasters, elementRasters}`. An unchanged asset at the same target can reuse its last raster. Bounds, picking, and composed matrices can trigger pending layout. |
| `root` | Both | The document root, or `null` on an empty native layer. |
| `byId(id)` | Both | Part with the exact ID or `null`. Throws if more than one authored element has the ID. |
| `query(selector)`, `queryAll(selector)` | Both | First authored match or `null`, and all matches in authored order or `[]`, respectively. LunaSVG evaluates the CSS selector. Invalid argument types throw. |
| `applyStyleSheet(css)` | Both | Applies supported CSS to the retained document. Returns `true` and throws for rejected CSS or an empty native layer. |
| `viewportPoint(x, y)` | Both | Maps layer or scene-frame pixels to intrinsic SVG viewport coordinates as `{x, y}`. Returns `null` outside the viewport, including the transparent margins. |
| `hitTest(x, y)` | Both | Topmost part whose paint bounds contain the point in intrinsic SVG viewport coordinates, or `null`. The transparent center of a washer and the corners of a round part can hit. |
| `hitTestPixels(x, y)` | Both | Combines `viewportPoint` and `hitTest`, returning a part or `null`. |

Native SVG layers inherit the ordinary Layer controls used by `add_layer`,
`start`, screen placement, and filters. After attaching the SVG layer, use
`layer.set_blit("SRCALPHA")` to composite its transparent pixels over the layers
below. Generic still-image opening remains
available for artwork you only need as a picture. Each successful native load
creates a document generation. Accessing a part from a replaced or closed
document throws. A WASI asset lasts for its scene runtime. To use other artwork,
construct another asset within the scene limits or load a fresh runtime.
Keep an asset and its parts across frames. Acquire a new frame layer with
`frame.svg(asset)` every time.

Whole-document rendering centers the intrinsic viewport in the target with
`contain` fit. For native picking, use layer-local pixels before screen
placement or filters. For WASI use `frame.pointerEvents` canvas pixels with
`hitTestPixels`, or convert to intrinsic viewport coordinates first. In the
320 × 192 example, artwork occupies the center 320 × 160 pixels and the
washer center is at `(96, 96)`. The center maps to `(60, 50)` in the
intrinsic viewport and to `(30, 25)` in the viewBox.

## Part properties and paint

Selection returns a stable JavaScript part object for the same authored
node within one current layer or asset. Retain the handle after lookup.
Arrays returned by traversal and selection are snapshots of authored order.

| Part API | Host | Result and failure behavior |
| --- | --- | --- |
| `parent`, `children` | Both | Parent part or `null`, and an array of authored child parts. |
| `kind`, `id` | Both | Tag name or `"#text"`, and authored ID string or `null`. |
| `data` | Both | Reads or assigns a valid string on a `#text` child. Only native text handles expose the property. WASI exposes the accessor on all parts and throws for an element. |
| `supportsAttribute(name)`, `hasAttribute(name)` | Both | Booleans for whether an edit is supported and whether the renderer exposes a value, respectively. |
| `getAttribute(name)` | Both | Value string or `null` when unavailable. The value comes from LunaSVG's supported attribute model. |
| `setAttribute(name, value)`, `setAttributes(map)` | Both | Accept strings or finite numbers. Use a plain object with own enumerable string data properties for a portable batch. All names and values are validated before mutating the document. |
| `setFill(paint)`, `setStroke(paint)` | Both | Accept SVG colors, `none`, `currentColor`, `inherit`, or a bare `url(#id)` into this SVG. |
| `setStrokeWidth(width)` | Both | Nonnegative width in SVG user units. |
| `setOpacity(opacity)` | Both | Number in `[0, 1]`. The low-level attribute accepts SVG opacity percentages too. |
| `setVisible(visible)` | Both | Takes a boolean and writes `visibility="visible"` or `visibility="hidden"`. |

Mutation methods return `true` and throw on invalid arguments, unsupported
attributes for the part, or rejected values. Use `supportsAttribute` to check
individual capabilities. Editable presentation attributes are `fill`,
`stroke`, `stroke-width`, `opacity`, `fill-opacity`, `stroke-opacity`,
`visibility`, `display`, and `fill-rule`. Geometry edits include path `d`,
rectangle dimensions, circle and ellipse centers and radii, line endpoints,
and placement on supported elements. Editing `d` preserves the fill rule.
Edit XML and reload to change IDs, classes, references, or the tree structure.

The exposed element kinds are `circle`, `clipPath`, `defs`, `ellipse`,
`g`, `image`, `line`, `linearGradient`, `marker`, `mask`, `path`,
`pattern`, `polygon`, `polyline`, `radialGradient`, `rect`, `stop`,
`style`, `svg`, `symbol`, `text`, `tspan`, and `use`. LunaSVG treats
`a` as `g`. Export for the LunaSVG subset and preview on the show host.
For reproducible lettering across hosts, convert text to paths during export.
The scripting API has no browser DOM, font registration, or SVG animation clock.

Runtime stylesheets accept the editable presentation properties and type,
universal, ID and class selectors, including selector lists, combinations
and combinators. LunaSVG resolves precedence among authored styles,
stylesheets, inline declarations, and direct edits. Check the artwork's CSS
if a successful direct paint edit produces no visible change. A `use` is one
authored part in the API, and picks on its generated content resolve to that
part. Replace the SVG to rebuild the generated copies after editing their
definition or reference.

## Transforms, bounds and snapshots

Matrices are objects `{a, b, c, d, e, f}` for the SVG map
`(a*x + c*y + e, b*x + d*y + f)`. A product `A * B` applies `B` first.
Relative operations post-multiply the current local matrix. For independent
poses, calculate from `authoredMatrix()` and time, then call `setMatrix`.

| API | Host | Result and failure behavior |
| --- | --- | --- |
| `localMatrix()`, `authoredMatrix()` | Both | Current transform attribute and original authored transform, respectively. Identity when the transform attribute is allowed and absent. `null` when unsupported. |
| `parentMatrix()`, `globalMatrix()` | Both | Renderer placement into parent coordinates, and composed placement into the intrinsic viewport including ancestors and root viewBox. `null` on text nodes. |
| `setMatrix(a, b, c, d, e, f)` | Both | Replaces the local transform. Translation coefficients use local units in the parent coordinate system. |
| `translate(x, y)` | Both | Post-multiplies a translation in local SVG user units. |
| `rotate(degrees[, cx, cy])` | Both | Post-multiplies a rotation in degrees about a local SVG pivot. Omit both pivot coordinates for `(0, 0)`. Native requires both or neither. WASI also accepts a single pivot coordinate `cx` with `cy = 0`. |
| `scale(x, y)` | Both | Post-multiplies unitless axis factors around the local origin. |
| `shear(x, y)` | Both | Post-multiplies unitless factors `c = x`, `b = y` around the local origin. |
| `resetToAuthoredTransform()` | Both | Restores the transform from load. |
| `bounds([space])` | Both | Returns `{x, y, width, height}` or `null` for text. `"element"` (default) reports untransformed paint bounds, `"parent"` includes local placement, `"global"` includes ancestors and the viewBox into the intrinsic viewport. Any other name throws. |
| `renderElement(width, height[, fit])` | Both | Renders one element and subtree, fitted to parent-space paint bounds. `"contain"` (default) centers with transparent margins. `"stretch"` fills the target. Returns `{width, height, stride, alpha: "straight", pixels}`. |
| `SVGLayer.rotationMatrix(degrees[, cx, cy])` | Native | Rotation matrix with the same units and default pivot as `rotate`. Also on `LunaSvgLayer`. |
| `SVGLayer.multiplyMatrices(A, B)`, `SVGLayer.invertMatrix(M)` | Native | Returns product `A * B` or the inverse of `M`, respectively. Inversion returns `null` on a singular matrix. Also on `LunaSvgLayer`. |

Transform methods return `true` and throw on unsupported parts or invalid
values. Invalid matrix helper arguments throw. Snapshot dimensions are positive
integer pixels. WASI accepts 1–1024 on either axis. Native accepts up to 32767 on
either axis subject to the raster byte limit and available storage. Invalid fit,
unsupported parts, and failed allocations throw. Each snapshot contains a
separate `Uint8Array` of top-to-bottom RGBA bytes with `stride = width * 4`.
Changing those bytes leaves the artwork intact.
