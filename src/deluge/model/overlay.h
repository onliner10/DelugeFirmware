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

#include "definitions_cxx.hpp"
#include <cstdint>

class Clip;
class Output;

namespace deluge::overlay {

enum class OverlayMode : uint8_t {
	OCTAVES = 0, // Fold chord tones across all octaves (harmony mode)
	EXACT = 1,   // Show exact MIDI note pitches only
	kNumModes = 2,
};

enum class OverlayNoteKind : uint8_t {
	NONE = 0,
	CHORD_TONE = 1,
	BASS = 2,
};

/// Reference to an overlay source: either Follow Track (output != nullptr, clip == nullptr)
/// or Pin Clip (output != nullptr, clip != nullptr with clip->output == output).
struct OverlayTarget {
	Output* output = nullptr;
	Clip* clip = nullptr;

	[[nodiscard]] bool empty() const { return output == nullptr; }
	[[nodiscard]] bool isPinnedClip() const { return output != nullptr && clip != nullptr; }
	void clear() {
		output = nullptr;
		clip = nullptr;
	}
	bool operator==(OverlayTarget const&) const = default;
};

[[nodiscard]] constexpr bool isEligibleOutputType(OutputType type) {
	return type == OutputType::SYNTH || type == OutputType::MIDI_OUT || type == OutputType::CV;
}

[[nodiscard]] constexpr int32_t pitchClass(int32_t midiNote) {
	int32_t pc = midiNote % kOctaveSize;
	return (pc < 0) ? (pc + kOctaveSize) : pc;
}

/// Snapshot of which notes from an overlay clip are active at a point in time (for KeyboardScreen live highlighting).
struct OverlayChordState {
	uint16_t pitchClassMask = 0; // Bits 0..11: active pitch classes
	int8_t bassPitchClass = -1;  // Pitch class (0..11) of lowest active note, or -1 if silent
	int16_t bassNote = -1;       // Exact MIDI note of lowest active note, or -1 if silent
	uint64_t exactNotesLo = 0;   // Exact MIDI notes 0..63
	uint64_t exactNotesHi = 0;   // Exact MIDI notes 64..127

	[[nodiscard]] bool hasAny() const { return pitchClassMask != 0; }

	[[nodiscard]] bool hasPitchClass(int32_t pc) const {
		return pc >= 0 && pc < kOctaveSize && ((pitchClassMask & static_cast<uint16_t>(1u << pc)) != 0);
	}

	[[nodiscard]] bool hasExactNote(int32_t note) const {
		if (note < 0 || note >= 128) {
			return false;
		}
		return (note < 64) ? ((exactNotesLo & (1ULL << note)) != 0) : ((exactNotesHi & (1ULL << (note - 64))) != 0);
	}

	void addNote(int32_t note) {
		if (note < 0 || note >= 128) {
			return;
		}
		int32_t pc = pitchClass(note);
		pitchClassMask |= static_cast<uint16_t>(1u << pc);
		if (note < 64) {
			exactNotesLo |= (1ULL << note);
		}
		else {
			exactNotesHi |= (1ULL << (note - 64));
		}
		if (bassNote == -1 || note < bassNote) {
			bassNote = static_cast<int16_t>(note);
			bassPitchClass = static_cast<int8_t>(pc);
		}
	}

	[[nodiscard]] OverlayNoteKind classifyNote(int32_t note, OverlayMode mode) const {
		if (!hasAny()) {
			return OverlayNoteKind::NONE;
		}
		if (mode == OverlayMode::EXACT) {
			if (note == bassNote) {
				return OverlayNoteKind::BASS;
			}
			return hasExactNote(note) ? OverlayNoteKind::CHORD_TONE : OverlayNoteKind::NONE;
		}
		int32_t pc = pitchClass(note);
		if (pc == bassPitchClass) {
			return OverlayNoteKind::BASS;
		}
		return hasPitchClass(pc) ? OverlayNoteKind::CHORD_TONE : OverlayNoteKind::NONE;
	}

	bool operator==(OverlayChordState const&) const = default;
};

/// Whether a note at [notePos, notePos + noteLength) covers `pos` inside a loop of length `loopLength`,
/// including wrap-around past `loopLength`.
[[nodiscard]] constexpr bool noteIntervalCoversPos(int32_t notePos, int32_t noteLength, int32_t pos,
                                                   int32_t loopLength) {
	if (loopLength <= 0 || noteLength <= 0 || pos < 0 || pos >= loopLength) {
		return false;
	}
	if (notePos <= pos && pos < notePos + noteLength) {
		return true;
	}
	if (notePos + noteLength > loopLength && pos < (notePos + noteLength - loopLength)) {
		return true;
	}
	return false;
}

} // namespace deluge::overlay
