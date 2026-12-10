function scene(frame, seconds) {
  const size = 56
  const x = (frame.width - size) * (0.5 + 0.5 * Math.sin(seconds * 2))
  const y = (frame.height - size) / 2
  const background = frame.generator('onecol0r', { p1: [0.05, 0.08, 0.11] })
  const mark = frame.vector(g => {
    g.color(0x20b0a0ff)
    g.fillRect(x, y, size, size)
  })
  const filtered = Math.floor(seconds) % 2 ? frame.filter(mark, 'invert0r') : mark
  return frame.over(background, filtered)
}
