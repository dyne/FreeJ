# Pinned LunaSVG renderer contract

The probe exercises LunaSVG 3.5.0 at commit `83c58df8103dc7dca423dfd824992af94d49bed6` with its bundled PlutoVG 1.3.1 through the public header. The shared fixtures in `tests/svg/` cover a named bolt group, a compound washer, anonymous sibling paths, fixtures for duplicate IDs and malformed XML, and paint and text behavior. Run `ctest --test-dir BUILD -R '^svg-upstream-contract$' --no-tests=error --output-on-failure` in a renderer-enabled build. [Pinned public header](https://github.com/sammycage/lunasvg/blob/83c58df8103dc7dca423dfd824992af94d49bed6/include/lunasvg.h)

| Public operation | Observed behavior | FreeJ boundary |
| --- | --- | --- |
| `documentElement`, `children`, `parentElement`, node comparisons | The root has a null parent. The bolt group has three children in authored order. Its two anonymous sibling paths have distinct handles, and the two washer contours occupy one path handle. | Keep borrowed handles scoped to the owning document generation. Use authored groups for moving parts together. |
| `isElement`, `isTextNode`, `toElement`, `toTextNode` | Element and text handles have distinct kinds. CSS tag selectors distinguish the two element types in the duplicate-ID fixture. An arbitrary `data-part` attribute is discarded on load. | Derive precise tag names and arbitrary metadata from the authored XML. |
| `getElementById`, `querySelectorAll` | ID lookup is case-sensitive and yields null on a miss. Selectors return unique matches in traversal order, even when the selector list names a later element first. The ID cache returns the first parsed element for a duplicate ID. CSS finds both authored duplicates. | Track authored ID uniqueness separately from renderer traversal and reject ambiguous singular lookup. |
| `setAttribute("id", …)` | A changed ID appears in the stored attribute and CSS matching. The ID cache continues to resolve the original ID, and a cache lookup with the new ID returns null. | Treat authored IDs as immutable identities during a document generation. |
| `hasAttribute`, `getAttribute`, `setAttribute` | A change to a recognized attribute can affect paint or layout. Editing path `d` updates bounds and pixels. A rectangle width edit changes paint, while the same name is only stored on the washer path. Unsupported `data-part` stays absent. | Validate edit names for the element type and report unsupported edits. |
| `applyStyleSheet` and direct fill edits | An ordinary class rule leaves inline fill in effect. Direct fill replaces inline fill. An ordinary ID rule leaves the direct fill in effect. In the probe, a following `!important` ID rule wins, then a later direct write wins again. | Describe the renderer's precedence when exposing stylesheet and presentation edits together. |
| `getBoundingBox`, `getLocalBoundingBox`, `getGlobalBoundingBox` | The washer's respective `(x, y, w, h)` results are `(0, 0, 12, 12)` in element space, `(1, 1, 12, 12)` in parent space, and `(22, 16, 24, 24)` in the document viewport. | Name the space of each result. The global box includes ancestor transforms and the root viewBox mapping. |
| `getLocalMatrix`, `getGlobalMatrix`, `Matrix` multiplication and inversion | Local translation is `(1, 1)`. The composed matrix scales both axes by two and translates by `(22, 16)`. A translate times scale product maps through scale first. Inversion restores the sample box. An absolute matrix edit on the bolt moves both anonymous paths with it. | Specify the composition order and use a retained rest matrix for absolute animation. |
| `elementFromPoint` | A hit at viewport `(34, 28)` returns the washer even though its hole pixel is transparent. The corresponding viewBox point `(17, 14)` misses. The upper element wins the overlap probe. A half-size bitmap keeps the same intrinsic hit coordinates. | Convert layer pixels into the intrinsic viewport before picking. Treat the hit as a paint-bounds result. |
| Document and element `renderToBitmap` | The default document bitmap is 240 × 120. An explicit 120 × 60 render scales the document. An element-only 24 × 12 render fits the selected washer and preserves its transparent hole. The separate nonzero winding washer fills its center. The document probe also verifies translucent overlap in premultiplied ARGB32 and a gradient under a clip. | Keep requested bitmap dimensions and coordinate conversion explicit. Preserve the authored fill rule when editing contours. |
| Definitions and `use` | The definition only paints through its instance. Traversal exposes a distinct generated child under `use` carrying the source ID. CSS sees both handles, while cached ID lookup resolves the authored definition. Changing the definition or the stored `href` leaves the existing instance pixels intact. Editing the generated child changes instance pixels. | Distinguish authored IDs from generated instance identity. Treat fragment reference changes as a document replacement operation. |
| `TextNode::data`, `TextNode::setData` | An explicit registration of the repository's DejaVu Sans fixture gives the label paint bounds. Its text child retains a parent link. Changing `K` to `WWW` widens the paint bounds. | Keep font registration explicit across render hosts and expose text data through the text handle. |
| `loadFromFile` | The duplicate-ID file loads, and the malformed fixture with an unterminated quoted attribute returns null. | Validate authored IDs independently and keep the previous generation until replacement succeeds. |

The implementations of property assignment, ID caching, instance creation, hit testing, and selector traversal explain the measured differences. [Pinned element implementation](https://github.com/sammycage/lunasvg/blob/83c58df8103dc7dca423dfd824992af94d49bed6/source/svgelement.cpp) · [Pinned parser and CSS implementation](https://github.com/sammycage/lunasvg/blob/83c58df8103dc7dca423dfd824992af94d49bed6/source/svgparser.cpp)

## Retained document API

`freej::SvgDocument` takes SVG bytes and keeps the parsed document for editing and rendering. Handles identify a generation and a slot within that document. A successful replacement starts a new generation and a parser failure preserves the current document and cached frame. Register deterministic font faces with LunaSVG before loading and observing text.

The index exposes the element types supported by the pinned LunaSVG parser and `#text` children. LunaSVG treats `a` as `g`. Queries use its CSS selector behavior and preserve authored order. `duplicateIds()` reports ambiguous names, which remain selectable as distinct parts by CSS. A `use` stays one authored part even when the renderer paints and picks through its generated copy. Use a replacement SVG to change the reference or rebuild copies from updated definitions.

Check `supportsAttribute` before editing. The component accepts presentation edits for supported elements, path `d`, geometry lengths for supported shapes and viewports, and transforms on elements that honor the transform attribute. Fill and stroke accept SVG colors, `none`, `currentColor`, `inherit`, and bare local `url(#id)` references. Opacity uses the range 0–1 or 0–100%. Editing a path's contours preserves its fill rule. Text edits operate on the text child. ID, class, and reference edits require replacement. A batch validates all names and values before applying edits. Runtime stylesheets accept the editable presentation properties and type, universal, ID and class selectors with combinations, selector lists and combinators. LunaSVG determines precedence among authored styles, stylesheets and direct edits.

Matrices use the six SVG affine coefficients. `localMatrix` reads the transform attribute and `setMatrix` replaces its value. Relative operations post-multiply that matrix. In a product `A * B`, `B` acts first. Translation and pivot coordinates are in local SVG user units, rotation is in degrees, and scale and shear use unitless factors. `authoredMatrix` preserves the rest pose for absolute animation. `parentMatrix` includes local placement from the renderer, such as a `use` element's position. `globalMatrix` composes that placement with its ancestors and the root viewBox mapping.

Bounds are available in element, parent, or intrinsic viewport coordinates. Picking uses the intrinsic viewport and returns the topmost element whose paint bounds hit, so a transparent hole can still pick that element. Stretch fills the target and contain centers the viewport with transparent margins. Pixel hit testing inverts that fit and excludes the margins. An element snapshot fits the part's parent-space paint bounds and paints the selected element or subtree in isolation.

Snapshots are immutable, target-sized straight RGBA with a byte stride of four times the width. Layout is deferred until a geometry observation or raster needs it. A whole-frame read at the cached size and fit shares the previous snapshot until a successful edit or replacement. The parse, layout and raster counters expose this behavior independently of snapshot lifetime.

## Native JavaScript animation

The native `SVGLayer` and `LunaSvgLayer` constructors share the Layer interface. `open(path)` and `loadSVG(xml)` return a boolean. Selection and traversal preserve authored order and return the same wrapper for a part within the layer's current document generation. A missing singular lookup yields `null`. An ambiguous `byId` and any access to a node after document replacement or close throw.

`hasAttribute`, `getAttribute`, and `supportsAttribute` let a script inspect an element before editing it. `getAttribute` returns the renderer's string value or `null`. `setAttribute(name, value)` and `setAttributes(attributes)` accept strings and finite numbers, with numbers interpreted in SVG user units where applicable. A batch takes a plain object with own enumerable data properties and applies only after validating every entry. `setFill`, `setStroke`, `setStrokeWidth`, `setOpacity`, and `setVisible` edit presentation attributes. The opacity helper takes a number from 0 to 1. Set `data` on a `#text` child to change its text. `applyStyleSheet(css)` uses the renderer's CSS precedence. Mutation methods return `true` on success and throw for unsupported or invalid edits.

The matrix getters return plain objects with numeric `a`, `b`, `c`, `d`, `e`, and `f` fields, or `null` where the node has no matrix in that space. `setMatrix(a, b, c, d, e, f)` replaces the transform. Relative `translate(x, y)`, `rotate(degrees[, cx, cy])`, `scale(x, y)`, and `shear(x, y)` post-multiply it. The pivot defaults to the local origin. `resetToAuthoredTransform()` restores the loaded pose. Both constructors provide `rotationMatrix`, `multiplyMatrices`, and `invertMatrix` helpers. Inversion returns `null` for a singular matrix.

`bounds("element")` reports untransformed paint bounds and is the default. `bounds("parent")` includes the renderer's local placement. `bounds("global")` includes ancestor transforms and the root viewBox mapping into the intrinsic viewport. Bounds are plain objects with `x`, `y`, `width`, and `height`. `hitTest(x, y)` takes intrinsic viewport coordinates and tests paint bounds, including transparent holes. The topmost matching element wins. `viewportPoint(x, y)` maps layer pixels through the layer's contain fit and returns `{x, y}` or `null` outside the artwork viewport. `hitTestPixels(x, y)` combines the two operations. Pixel coordinates are relative to the SVG layer before any screen placement.

`node.renderElement(width, height[, fit])` renders only that element and its subtree, fitted to its parent-space paint bounds. Fit defaults to `"contain"` and also accepts `"stretch"`. The snapshot has `width`, `height`, `stride`, `alpha: "straight"`, and a separate `Uint8Array` named `pixels`. Rows run from top to bottom. Editing the array leaves the artwork intact.

Capture the authored transform once and compose a fresh rotation each frame. Multiplying `rest` by `rotation` applies the local rotation first, then the authored transform. Changing the callback's elapsed time directly produces the same pose for that time, even when frames are replayed in reverse.

```js
const layer = new SVGLayer(640, 360);
if (!layer.open("artwork.svg") || !add_layer(layer)) throw Error("Cannot open artwork");

const bolt = layer.byId("bolt");
const rest = bolt.authoredMatrix();

function pose(elapsedSeconds) {
    const rotation = SVGLayer.rotationMatrix(45 * elapsedSeconds, 6, 4);
    const {a, b, c, d, e, f} = SVGLayer.multiplyMatrices(rest, rotation);
    bolt.setMatrix(a, b, c, d, e, f);
}

const trigger = new TriggerController();
const started = Date.now();
trigger.frame = function () {
    pose((Date.now() - started) / 1000);
    return true;
};
register_controller(trigger);
```
