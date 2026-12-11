# Live beat sync

Start a rhythmic signal on a PipeWire output, such as a microphone near the
music or a monitor port for an application you are already using. Run
`pw-link -o` to list the outputs. Copy the full `node:port` name of one
channel, including the port after the colon. Save it as the single line of
`beat-sync-port.txt` in your working directory. For example, if
`pw-link -o` lists `my_source:capture_FL`, use
`printf '%s\n' 'my_source:capture_FL' > beat-sync-port.txt`.

From that working directory, launch the show with FreeJ.

```sh
freej -c -s 320x240 -f 40 -j /path/to/beat-sync.js
```

In a checkout the script is at `scripts/javascript/examples/beat-sync.js`.
A standard CMake install puts it under
`share/doc/freej/scripts/javascript/examples/` within the install prefix.
In the extracted static runtime it is at `examples/javascript/beat-sync.js`.
Use the native FreeJ build with PipeWire support.

The amber panel and parked cursor indicate tempo acquisition. Given a steady
rhythm, the panel switches between pink and blue on confirmed beats, FreeJ
logs the BPM, and the mint cursor sweeps left to right with the estimated
beat phase. The panel turns gray and the cursor parks when the input is
disconnected. Check the port name or graph link, then restart the show if
you need to choose a different port. Press Ctrl-C to stop the show.

The example uses a 48 kHz capture rate. Set the last argument to `AudioJack`
to match your input if the graph uses a different rate.
