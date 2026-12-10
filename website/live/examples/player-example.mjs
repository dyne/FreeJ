import { playFreej } from '../player.mjs'

for (const button of document.querySelectorAll('[data-play]')) {
  const id = button.dataset.play
  const label = button.textContent
  const output = document.getElementById(id + '-status')
  let player
  button.onclick = () => {
    if (player) {
      player.stop()
      player = undefined
      button.textContent = label
      output.textContent = 'Stopped'
      return
    }
    output.textContent = 'Loading'
    button.textContent = 'Stop'
    player = playFreej(document.getElementById(id + '-output'), document.getElementById(id), {
      onFrame() { if (output.textContent !== 'Playing') output.textContent = 'Playing' },
      onError(error) {
        output.textContent = error.message
        player = undefined
        button.textContent = label
      }
    })
  }
}
