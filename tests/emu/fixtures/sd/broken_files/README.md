A card with deliberately broken content, for error-path regression tests.

- `/SAMPLES` — a plain file, not a folder, so creating `SAMPLES/RESAMPLE/...` fails
  with a non-"no path" error (used to make `createFile` loop forever).
- `/SONGS/BAD.XML` — a corrupt song file (loading it must not wipe the current song).
- `/SONGS/REFAUDIO.XML` — an instrument clip whose pre-V2 `<instrument referToTrackId>` points at an audio clip
  (used to reach `__builtin_unreachable()`; must now fail to load as corrupted).
