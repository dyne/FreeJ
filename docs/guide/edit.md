# Edit, mix and title

*River at dawn* is a complete post-production exercise. A field recordist speaks over an illustrated scene. A picture cut takes the viewer away from the speaker, while the voice and a ducked music bed continue through the join.

![A frame rendered from the first revision of River at dawn](../assets/river.webp)

## Render the interview

Use Python 3.11 or newer. From the directory containing the [extracted static package](/guide/start), run the bundled recipe with a fresh output directory.

```sh
python3 freej/examples/interview/interview.py --output ./review --cache ./review-cache
```

Open `review/contact-sheet.html`. Play the exit and return windows for each revision. The second edit moves the exit from frame 64 to frame 66 at 25 fps and increases the brightness response to bass. Listen for continuity across the cut. The recipe saves both project files, decisions and verification results alongside the videos. [Recipe and media credits](https://github.com/dyne/FreeJ/blob/master/doc/editor-demo/README.md)

## Inspect a frame and a cut

From the same working directory, inspect the saved first revision. The last command creates a new directory containing boundary stills and a short lossless A/V preview.

```sh
./freej/bin/freej edit validate review/revision-1.json --json
./freej/bin/freej edit explain review/revision-1.json --frame 64 --json
./freej/bin/freej edit preview review/revision-1.json --around return -o return-window --json
```

A version-2 sequence stores clips, transforms, audio and titles. A patch refers to a clip by ID and checks the project revision before applying a move, trim or split. You can try it with `--dry-run` and inspect the inverse patch before changing a project.

## Time a title

Titles sit above the video tracks in array order. A title beginning at 1/25 second and ending at 3/25 second appears on frames 1 and 2 at 25 fps. The project pins the font file by SHA-256 so the same revision uses the same glyphs on another machine. Declare named colours and title roles to share typography between landscape and portrait versions. Safe-area anchors place the title box, and the frame explanation reports clipped edges.

For subtitle imports, source-relative captions, individual cue corrections, audio taps and export verification, see the [editor reference](https://github.com/dyne/FreeJ/blob/master/doc/editor.md). The installed binary exposes its project formats with `freej edit schema --json` and its available commands with `freej edit --help`.
