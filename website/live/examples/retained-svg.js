// The web package prepends the XML from bolt-washer.svg as artwork.
const art = new SvgAsset(artwork)
const bolt = art.byId('bolt')
const rest = bolt.authoredMatrix()
const shank = art.query('#bolt > .shank')
const washer = art.byId('washer')
const square = art.byId('square')
const bounds = washer.bounds('global')
const washerHit = art.hitTest(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2)
if (!shank || shank.id !== null || shank.parent !== bolt || washerHit !== washer) {
  throw Error('Expected the anonymous shank and a bounding-box hit on the washer')
}
let selected = false

function scene(frame, seconds) {
  const theta = seconds * Math.PI
  const cos = Math.cos(theta), sin = Math.sin(theta)
  // Post-multiply the authored pose by a rotation around the bolt's local origin.
  bolt.setMatrix(rest.a * cos + rest.c * sin, rest.b * cos + rest.d * sin,
    rest.c * cos - rest.a * sin, rest.d * cos - rest.b * sin, rest.e, rest.f)
  // The shank hinges at its left edge in its own local user units.
  shank.resetToAuthoredTransform()
  shank.rotate(12 * Math.sin(seconds * 2 * Math.PI), 10, 0)

  for (const { type, x, y } of frame.pointerEvents) {
    if (type !== 'click') continue
    // Canvas pixels include the letterbox; hitTest uses SVG viewport coordinates.
    const point = art.viewportPoint(x, y)
    if (point && art.hitTest(point.x, point.y) === square) {
      selected = !selected
      square.setFill(selected ? '#f2776b' : '#6271d9')
    }
  }
  return frame.svg(art)
}
