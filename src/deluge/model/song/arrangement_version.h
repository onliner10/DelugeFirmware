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
#include "model/consequence/consequence.h"
#include "model/lifetime.h"
#include "model/output.h"
#include "model/song/arranger_parts.h"
#include <cstdint>

class Clip;
class Output;
class Song;
class Serializer;
class Deserializer;
class LazyParamNodeVector;

/// A second version of the arrangement ("A" and "B"), kept beside the one being worked on and swapped with it: where
/// every clip instance is, the parts, and the song-level automation. Clips themselves are shared - editing a clip's
/// content shows in both versions; only how they're arranged differs.
///
/// Holds Clip and Output pointers it doesn't own, each with the serial of the object it pointed at, so a later object
/// at the same address is never taken for it. The song tells it when an output or clip leaves (Song::outputLeaving(),
/// Song::clipLeaving()) and its entries for that go; entries whose clip has since moved to another output are dropped
/// whenever the version is swapped in or saved. The white clips it uses are kept in the song while it does
/// (Song::deletingClipInstanceForClip() asks uses()).
class ArrangementVersion {
public:
	ArrangementVersion() = default;
	~ArrangementVersion() { clear(); }
	ArrangementVersion(ArrangementVersion const&) = delete;
	ArrangementVersion& operator=(ArrangementVersion const&) = delete;

	[[nodiscard]] bool exists() const { return present; }
	/// The letter of the version being worked on ('A' or 'B'), the other one being stored here
	[[nodiscard]] char liveLetter() const { return liveIsB ? 'B' : 'A'; }

	/// Stores a copy of the song's arrangement as the other version. Returns false if out of memory.
	bool storeCopyOf(Song* song);
	/// Swaps the stored version with the song's. Returns false (changing nothing) if out of memory.
	bool swapWith(Song* song);
	/// Forgets the stored version, deleting the white clips only it used
	void forget(Song* song);
	/// Forgets it without touching the song (which is being destroyed)
	void drop() { clear(); }
	[[nodiscard]] bool uses(Clip const* clip) const;
	[[nodiscard]] bool usesOutput(Output const* output) const;
	/// Before an output leaves the song: its instances go from the stored version, and so do the white clips of it
	/// that only the stored version had
	void outputLeaving(Song* song, Output* output);
	/// After the song swapped one output for another, carrying its clips over (Song::replaceInstrument())
	void outputReplaced(Output* oldOutput, Output* newOutput);
	/// Before a clip leaves the song (deleted, or kept only by the undo history): its instances go
	void clipLeaving(Clip const* clip);
#if DELUGE_CHECK_INVARIANTS
	/// Every entry's output and clip are in the song. On failure, returns what's wrong
	[[nodiscard]] char const* checkEntriesLive(Song* song) const;
	/// Calls f(clip) for each instance's clip (nullptr for instances without one)
	template <typename F>
	void forEachClip(F f) const {
		if (present) {
			for (int32_t i = 0; i < numInstances; i++) {
				f(instances[i].clip);
			}
		}
	}
#endif
	/// How many of the stored version's instances use the clip
	[[nodiscard]] int32_t numUses(Clip const* clip) const;
	/// Before a session clip leaves the session (Song::removeSessionClip()). Unless `liveKeepsIt` (the live
	/// arrangement keeps the clip, which becomes a white clip), the first of its instances here keeps it; every other
	/// one gets a white clone of its own, so no two instances share a white clip. An instance there's no RAM to clone
	/// for goes, and with `dropAll` they all go. Clones go into song->arrangementOnlyClips: make space there first.
	/// Returns whether the clip must stay in the song, as a white clip, for the stored version.
	bool sessionClipLeaving(Song* song, Clip* clip, bool liveKeepsIt, bool dropAll);

	void writeToFile(Serializer& writer, Song* song);
	void readFromFile(Deserializer& reader);
	/// After loading: turns the clip codes and output indexes read from the file into pointers, marking the white
	/// clips used (so loading doesn't delete them as having no instance)
	void resolveAfterLoading(Song* song);

private:
	struct Instance {
		Output* output; // While loading: the output's index
		Clip* clip;     // While loading: the clip code, as in Output::clipInstances
		uint32_t outputSerial;
		uint32_t clipSerial; // 0 when there's no clip
		int32_t pos;
		int32_t length;

		[[nodiscard]] bool isFor(Output const* o) const { return output == o && outputSerial == o->serial.value(); }
		[[nodiscard]] bool hasClip(Clip const* c) const;
	};
	static Instance makeInstance(Output* output, Clip* clip, int32_t pos, int32_t length);

	void clear();
	void dropStaleEntries(Song* song);
	bool takeLiveInstances(Song* song, Instance** instancesOut, int32_t* numOut);

	bool present = false;
	bool liveIsB = false;
	Instance* instances = nullptr;
	int32_t numInstances = 0;
	ArrangerParts parts;
	LazyParamNodeVector* automation = nullptr; // One per song-level param
	int32_t numAutomation = 0;
};

/// Undo record for swapping the versions: swapping again undoes (and redoes) it
class ConsequenceArrangementSwap final : public Consequence {
public:
	Error revert(TimeType time, ModelStack* modelStack) override;
};
