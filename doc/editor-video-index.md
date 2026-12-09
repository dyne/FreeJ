# Disposable source video index

The binary format preserves the complete result of `scan_video`, including
the preceding-GOP `seek_pts` anchor that is absent from public frame JSON.
It is a disposable optimization. A miss or rejected entry requires the normal
scanner. The format does not replace source verification or approval-time hashing.

Entries live outside the project at `$XDG_CACHE_HOME/freej/video-index/v1`
when XDG_CACHE_HOME is absolute, otherwise `$HOME/.cache/freej/video-index/v1`.
An absent/invalid HOME falls back to the login user's home directory. If no
user cache location is available, caching is unavailable. Merely choosing a
location does not create it.

The filename contains the verified full source SHA-256, absolute container
stream index and compatibility digest. Compatibility includes format/scanner
version 1 and runtime libavcodec, libavformat and libavutil versions and build
configurations. Changes to index-building or seek-anchor semantics require a
version change. Public frame JSON is independent of this format.

All integers use little-endian 64-bit encoding; signed values use two's
complement. The layout is:

| Offset | Bytes | Value |
| --- | --- | --- |
| 0 | 8 | `FJVIDX\r\n` |
| 8 | 8 | Unsigned format version, 1 |
| 16 | 64 | Compatibility SHA-256, lowercase ASCII hex |
| 80 | 64 | Verified source SHA-256, lowercase ASCII hex |
| 144 | 8 | Unsigned absolute stream index |
| 152 | 8 | Unsigned complete frame count |
| 160 | count × 88 | Frame records |
| end − 64 | 64 | SHA-256 of all preceding bytes, lowercase ASCII hex |

Each frame record has eleven 64-bit values, in order: index, PTS, duration,
time-base numerator/denominator, begin numerator/denominator, end
numerator/denominator, key flag (0 or 1), and seek PTS. Every field is preserved,
including the final frame's duration and end. There are no trailing bytes.

Entries are limited to 2,000,000 frames (176,000,224 encoded bytes). Larger
sources can still use their normal in-memory scan; they are not encodable in
this disposable format. The reader bounds the file length and count before
allocating records and verifies exact length and checksum before parsing them.
It validates canonical signed-64-bit rationals, a positive FFmpeg time base,
strictly increasing presentation times, contiguous intervals, final duration
when positive, sequential indices, key flags and every preceding-GOP anchor.
Malformed integers, overflow, incompatible versions, incomplete data and cache
I/O failures are ordinary misses.

The checksum detects damaged cache bytes; it does not authenticate a source.
The caller supplies a digest verified from its opened source and remains
responsible for continuity throughout lookup, construction and publication.

Watched sequence loads use this cache for the shared interactive player and
review path. Ordinary offline sequence loading keeps its existing scanner.
A fresh watched open hashes the pinned `ReviewInput` in full. After a cache
lookup, or after staging a complete scanned entry, it hashes that same opened
source again and checks continuity. Cache hits therefore still read the full
source; the optimization removes video scanning, not source verification.
Approval-time hashing remains unchanged.

On a miss the source/stream is scanned once per load, including when several
clips or verified asset aliases use it. A writer creates a unique same-directory
temporary file, writes and syncs the entire entry, verifies the source again,
then atomically renames the temporary file. Concurrent writers can race safely:
readers see a complete valid entry or rescan. Cache open/read/write/sync/rename
failures fall back to the verified in-memory result. Source changes propagate
the existing review-input error and do not publish a mixed scan.

Cache reads open without following symlinks or blocking on FIFOs and verify the
opened object is a bounded regular file before reading. An interrupted writer
may leave a uniquely named temporary file; readers ignore these files. Normal
completion or unwinding removes the writer's pending file.

Each active or staged watched project owns a collection keyed by verified
source digest, absolute stream and compatibility identity. Clips share its
immutable frame vectors. Reload first checks the active project's collection,
then the persistent store, then the scanner. A memory hit still verifies the
newly opened source in full; project revision, clip trim, effects, titles and
layout do not enter the key.

Staging reads the active collection without mutating it and collects only the
candidate's used media. A failed candidate releases its new indexes. The player
keeps its previous project, open inputs and playhead until picture, audio and
device staging succeed; the existing swap commits the candidate collection
with the composition. After success, removed media indexes are released once
old readers settle. Retained memory is bounded by active and staged media,
without a history of prior revisions. Ordinary offline clips also share their
per-load immutable frame vectors and keep the original scan path.

`--timings` distinguishes startup/reload memory hits, disk hits, builds and
retained indexes while preserving earlier scan-frame and hash-byte counters.
Reload result counters cover failed staging too, without marking a failed
reload as a new successful presentation.
