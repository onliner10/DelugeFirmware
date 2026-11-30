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

#include <cstdint>

/// Checks that only cost time (Song::checkInvariants()): in debug and emulator builds, never in release ones
#if defined(ENABLE_TEXT_OUTPUT) && ENABLE_TEXT_OUTPUT
#define DELUGE_CHECK_INVARIANTS 1
#else
#define DELUGE_CHECK_INVARIANTS 0
#endif

class Clip;
class Output;
class Drum;
class Song;

/// Lifetime of the song's Clips, Outputs and Drums, as far as the things that keep raw pointers to them need to know.
namespace lifetime {

inline uint32_t serialCounter = 0;

/// A number no other Clip or Output has had before (never 0)
inline uint32_t nextSerial() {
	uint32_t serial = ++serialCounter;
	if (serial == 0) {
		serial = ++serialCounter;
	}
	return serial;
}

/// Tells apart two objects that had the same address at different times: something that kept a pointer can compare
/// the serial it saw with the one the object at that address has now. Each object, copies included, gets its own.
class Serial {
public:
	Serial() : value_(nextSerial()) {}
	Serial(Serial const&) : value_(nextSerial()) {}
	Serial& operator=(Serial const&) { return *this; } // An object keeps its own
	~Serial() = default;
	[[nodiscard]] uint32_t value() const { return value_; }

private:
	uint32_t value_;
};

enum class LifetimeEventType : uint8_t {
	/// clip leaves the song (deleted, or kept only by the undo history)
	CLIP_LEAVING,
	/// output leaves the song's list of outputs (deleted, hibernated, or kept only by the undo history), or an output
	/// that isn't in it is about to be deleted
	OUTPUT_LEAVING,
	/// output is being replaced in the song by replacement (preset or type change), then deleted or hibernated
	OUTPUT_REPLACED,
	/// drum is leaving its kit, and is about to be deleted
	DRUM_LEAVING,
};

struct LifetimeEvent {
	LifetimeEventType type;
	Clip* clip = nullptr;
	Output* output = nullptr;
	Output* replacement = nullptr;
	Drum* drum = nullptr;
};

/// Clears the raw pointers the UI keeps to what's going (defined in gui/lifetime_listeners.cpp). Only clears pointers
/// (or ends a press that used one): nothing it does may change the song. Called before the thing is freed, so it may
/// still be looked at.
void notifyUi(LifetimeEvent const& event);

#if DELUGE_CHECK_INVARIANTS
/// The UI's raw pointers into the song all point at things in it. On failure, returns what's wrong
[[nodiscard]] char const* checkUiPointers(Song& song);
#endif

} // namespace lifetime
