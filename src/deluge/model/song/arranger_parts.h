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
#include "model/action/action_ref.h"
#include "model/consequence/consequence.h"
#include <cstdint>
#include <string_view>

class Serializer;
class Deserializer;
class Song;
class Action;

/// A named stretch of the arrangement ("Intro", "Verse", "Chorus"...), so the song's structure can be selected,
/// moved, copied and looped part by part. Parts don't overlap and are kept sorted; there can be gaps between them.
struct ArrangerPart {
	static constexpr int32_t kMaxNameLength = 20;
	int32_t start;
	int32_t end; // Exclusive
	char name[kMaxNameLength + 1];
};

class ArrangerParts {
public:
	static constexpr int32_t kMaxParts = 32;

	[[nodiscard]] int32_t size() const { return num; }
	[[nodiscard]] ArrangerPart const& operator[](int32_t i) const { return parts[i]; }
	void clear() { num = 0; }

	/// The part containing pos, or -1
	[[nodiscard]] int32_t indexAt(int32_t pos) const;
	/// The part covering exactly start-end, or -1
	[[nodiscard]] int32_t indexOf(int32_t start, int32_t end) const;
	/// Adds a part, trimming or removing the parts it overlaps. Returns its index, or -1 if there's no room.
	int32_t add(int32_t start, int32_t end, std::string_view name);
	void remove(int32_t i);
	/// Adds a part without looking at the others (call normalise() after a batch). Returns false if there's no room.
	bool append(int32_t start, int32_t end, char const* name);
	/// Sorts the parts and drops empty ones
	void normalise() { sortAndDropEmpty(); }
	void rename(int32_t i, std::string_view name);

	/// Follows the song when time is inserted (a part the insertion lands inside gets longer)...
	void insertTime(int32_t pos, int32_t length);
	/// ...or cut out
	void cutTime(int32_t pos, int32_t length);

	void writeToFile(Serializer& writer) const;
	void readFromFile(Deserializer& reader);

	/// Default name for a new part: "Part N", the lowest N not taken
	void makeDefaultName(char* buffer, int32_t bufferSize) const;

private:
	void sortAndDropEmpty();
	int32_t num = 0;
	ArrangerPart parts[kMaxParts]{};
};

/// Records the parts as they are now in action, so undo brings them back. Call before changing them.
void recordArrangerPartsForUndo(ActionRef action);

/// Undo record for any change to the song's parts: holds the parts as they were, and swaps them back
class ConsequenceArrangerParts final : public Consequence {
public:
	explicit ConsequenceArrangerParts(ArrangerParts const& before) : saved(before) {}
	Error revert(TimeType time, ModelStack* modelStack) override;

private:
	ArrangerParts saved;
};
