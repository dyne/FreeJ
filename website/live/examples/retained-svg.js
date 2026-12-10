const art = new SvgAsset(`
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 100 50">
  <g id="bolt" transform="translate(30 25)">
    <path fill="#f3b84b" d="M10 -3H24V3H10Z"/>
    <path fill="#39c0b9" fill-rule="evenodd"
          d="M-11 0A11 11 0 1 0 11 0A11 11 0 1 0 -11 0Z
             M-5 0A5 5 0 1 0 5 0A5 5 0 1 0 -5 0Z"/>
  </g>
  <path id="square" fill="#6271d9" d="M76 18H92V32H76Z"/>
</svg>`)

const bolt = art.byId('bolt')
const rest = bolt.localMatrix()
const square = art.byId('square')
let selected = false

function scene(frame, seconds) {
  const theta = seconds * Math.PI
  const cos = Math.cos(theta), sin = Math.sin(theta)
  // Post-multiply the authored pose by a rotation around the bolt's local origin.
  bolt.setMatrix(rest.a * cos + rest.c * sin, rest.b * cos + rest.d * sin,
    rest.c * cos - rest.a * sin, rest.d * cos - rest.b * sin, rest.e, rest.f)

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
