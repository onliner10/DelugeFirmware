/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "dsp/stereo_sample.h"
#include <cstdint>
#include <span>

class Output;

/// Skipback: the Deluge keeps the last few seconds of what it played - the audio, and the notes played live on
/// melodic instruments - in RAM, so a good moment can be kept after it happened, without having pressed record.
///
/// The audio is that of the selected clip's track (Community Features > Skipback Source: Selected clip, the default) -
/// after its own FX, before the song's. Selecting another track's clip starts the keeping of the track's audio over,
/// for that one. Or it's the master output (Master). And while something's plugged into the line input (or the mic
/// input), that's kept too, as it comes in, heard through the Deluge or not - a guitar, say - in a ring of its own, so
/// the line input costs as much RAM again.
///
/// It keeps all the time, or (Skipback Record: While playing) only while the transport plays: each play starts it
/// over, and what a play kept stays after Stop, until the next.
///
/// The Community Features setting picks how many seconds (Off / 30 / 60 / 120 / 240 s). Off by default, and while
/// it's off nothing is allocated and nothing is done. Where it's kept is Skipback Storage:
/// - RAM (the default, until the SD ring's been proven on hardware): 16-bit stereo rings in SDRAM, taken from the
///   sample cache, at most 60 s.
/// - SD card: a small RAM tail (about 1.8 MB with the waveform peaks at 240 s) feeding a preallocated circular file,
///   SETTINGS/SKIPBACK.BIN, written in small chunks from the main thread while yielding to sample streaming. The file
///   holds the main pair only until something's plugged into the line input, then all four channels; it's deleted
///   when the setting stops using it. If the card is busy for longer than the tail lasts, what didn't fit is silence
///   in what's kept, the rest still in time.
///
/// Record + Select opens the skipback screen (gui/ui/skipback_ui.h), which freezes what's kept, so the user can pick
/// and audition a range. Saving it writes the audio to SAMPLES/SKIPBACK and puts it in a new audio clip, and puts the
/// notes played in that range into a new clip next to the clip of each instrument they were played on.
namespace deluge::skipback {

/// Allocates or frees the buffers (and preallocates/reuses the SD ring file) to match the setting. Not from the audio
/// routine; if called while the card is busy, defers SD work to cardRoutine().
void applySetting();

/// Background SD card maintenance (flushing completed RAM tail chunks to the ring file and refilling the preview
/// cache). Must run on the main thread with RESOURCE_SD | RESOURCE_SD_ROUTINE, never from the audio routine.
void cardRoutine();

/// ISR-safe notification from sdCardEjected(); cardRoutine() performs the actual teardown on the main thread.
void onCardEjected();
/// ISR-safe notification from sdCardInserted(); cardRoutine() sets the SD ring up again if an error had stopped it.
void onCardInserted();

/// Prints diagnostic counters (max write duration, max tail fill, overflows, streaming yields, late clusters) via
/// D_PRINTLN.
void logDiagnostics(char const* tag = "stats");

bool isOn();

/// The track whose audio is being kept, or nullptr while it's the master's (or skipback is off). Only compared with,
/// never read through: it may have been deleted since.
extern Output* trackSource;

/// From the audio routine, before the song renders: picks up a newly opened clip's track.
void beginRender();

/// From Song::renderAudio(), for trackSource: an empty buffer to render it into, instead of the mix
std::span<StereoSample> trackBuffer(size_t numSamples);
/// Then adds what it rendered into the mix
void mixTrack(std::span<StereoSample> mix);
/// And the song's volume the mix then gets ((x * gain) >> 32) << 5, so the track's audio gets it too
void setSongGain(int32_t gain);

/// From the audio routine: what just went to the codec - frames renderOffset on of the render - and the master gain
/// it went with, which the track's audio gets too (with the master compressor's), so it's kept as loud as it's heard.
/// lineIn is where the line input for those frames starts, in its ring.
void feedOutput(std::span<StereoSample const> output, size_t renderOffset, int32_t gainL, int32_t gainR,
                int32_t const* lineIn);

/// A note played live (keyboard screen, audition pads, MIDI in) on a melodic instrument.
void noteOn(Output* output, int32_t note, int32_t velocity);
void noteOff(Output* output, int32_t note);

/// A fixed look at what's kept, while the skipback screen is open. Frames count from the oldest kept, so frame
/// numFrames - 1 is the newest. A Range may reach past either end, which is silence - so a range snapped to bars
/// still lines up with them.
struct Capture {
	int64_t numFrames;
	uint32_t newestTime;  ///< AudioEngine::audioSampleTimer at the newest frame
	bool playing;         ///< The transport was playing, so ranges go by the song's grid
	int64_t newestTick;   ///< The song's tick at the newest frame, while playing
	float samplesPerTick; ///< At the tempo when frozen
	int64_t barLength;    ///< In ticks
	int32_t maxPeak;      ///< Loudest value kept, to scale the waveform to
	char sourceName[24];  ///< Whose audio: the track's name or "Master", and "+ Line in" if it has any
};

struct Range {
	int64_t first;
	int64_t end; ///< One past the last frame
	[[nodiscard]] int64_t length() const { return end - first; }
};

/// Stops the rings, so the screen and the save see one fixed picture, and works out what the screen needs. Returns
/// false, with a popup saying why, if there's nothing to show.
bool freeze(Capture& capture);
void unfreeze();

/// The loudest absolute value (16-bit) of the frames in [first, end); 0 for any outside what's kept.
int32_t peak(int64_t first, int64_t end);

/// The last phrase played: sound (or notes) back to the first gap of two seconds. Snapped out to whole bars if the
/// transport was playing, otherwise with a little room before and after.
Range suggest(Capture const& capture);

/// While playing, the frame on the song's grid (gridTicks apart) nearest frame, or the one before (direction < 0) or
/// after (direction > 0). Otherwise frame unchanged.
int64_t snap(Capture const& capture, int64_t frame, int64_t gridTicks, int32_t direction);

/// How many notes were started in the range.
int32_t countNotes(Capture const& capture, Range range);

/// Plays the range in place of the output, until it ends or stopPreview().
void startPreview(Range range);
void stopPreview();
bool isPreviewing();
int64_t previewFrame();

/// From the audio routine, per output sample while previewing: the next frame of the preview, as the 32-bit values
/// that go to the codec. Silence once it's over.
void nextPreviewFrame(int32_t& l, int32_t& r);

struct Saved {
	int32_t fileNumber = -1;     ///< The track's (or master's) WAV's number, or -1 if no sound to write or it failed
	int32_t lineFileNumber = -1; ///< The line input's, likewise
	int32_t numAudioClips = 0;
	int32_t numNoteClips = 0;
};

/// Writes the range to a WAV and an audio clip - one for the track's (or master's) audio, one for the line input's,
/// each if it has sound in it - and its notes to clips. From the UI, not in the card routine.
Saved save(Capture const& capture, Range range);

} // namespace deluge::skipback
