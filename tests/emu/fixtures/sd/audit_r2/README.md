Fixture SD card for Round 2 audit regression checks (`tests/emu/checks/audit_r2_*.emu`):

- `SONGS/TRUNC.XML`: 16-byte XML truncated mid-tag (`<firmwareVersion`), which used to trigger an unconditional `FREEZE_WITH_ERROR("BBBB")` in Release and Debug builds when previewed via `LOAD`.
- `SETTINGS/MIDIFollow.XML`: out-of-range CC index (`268435456`), which used to trigger a boot-time Data Abort in `MidiFollow::readDefaultMappingsFromFile()`.
- `SAMPLES/WT8.WAV` + `SYNTHS/WT8.XML`: valid 8-sample 16-bit mono wavetable preset, which used to delete band 0 in `WaveTable::setup()` and Data Abort on `bands[-1]` in `WaveTable::render()`.
