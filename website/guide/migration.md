# Moving a show to v2

Keep the original script, media, fonts and effects together. Try a copy of the show with the new runtime before taking it on stage. For sets that load third-party frei0r modules, use the compatibility build. Leave the old executable and its libraries in a separate prefix so the original set remains playable.

## Reading the old manuals

The tutorials and capability ledger span several generations. This guide follows the current CMake targets and script registrations, the Linux release package, and the editor recipes. The following differences matter when reviving a show.

| Earlier instructions | What to use in v2 |
| --- | --- |
| S-Lang console menus and Emacs/Vi hotkeys | Launch a show with `freej -j show.js`. Put performer controls in the show script. |
| Flash/SWF layer | Flash support was removed. Prepare the visual as a movie or image before loading it. |
| FreeFrame effects | Use frei0r. Choose the compatibility build for external modules and check that each effect used by the set is available. |
| Cocoa application and SWIG Python/Ruby bindings | The maintained Linux route is the native CLI. JavaScript runs inside the live engine. The Python interview recipe invokes the CLI. |
| JACK setup for `AudioJack` | Select a PipeWire source and check routing on the performance machine. |
| Autotools, old distribution packages and PPA instructions | Use the Linux amd64 release or the documented CMake build profiles. |
| The 1.x ledger reports a missing movie factory | The current engine registers the FFmpeg movie layer. Use a local movie for the first replay. |

Hardware-dependent capture, MIDI and audio routing need a check on the actual rig. For exact output from a saved project use `freej edit render`; the timeline scheduler selects frames and audio intervals for the requested sequence. [Native profiles](https://github.com/dyne/FreeJ/blob/master/doc/native-profiles.md) · [Native source targets](https://github.com/dyne/FreeJ/blob/master/src/CMakeLists.txt) · [1.x reference ledger](https://github.com/dyne/FreeJ/blob/master/doc/capabilities.md)
