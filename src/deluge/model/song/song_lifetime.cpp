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

// The song's lifetime hooks (Song::clipLeaving() and friends), and Song::checkInvariants()

#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/lifetime.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include <algorithm>
#include <cstdint>

using lifetime::LifetimeEventType;

namespace lifetime {

void destroy(Clip* clip, LifetimeKey /*key*/) {
	void* memory = dynamic_cast<void*>(clip);
	clip->~Clip();
	delugeDealloc(memory);
}

void destroy(Output* output, LifetimeKey /*key*/) {
	void* memory = dynamic_cast<void*>(output);
	output->~Output();
	delugeDealloc(memory);
}

void destroy(Drum* drum, LifetimeKey /*key*/) {
	void* memory = dynamic_cast<void*>(drum);
	drum->~Drum();
	delugeDealloc(memory);
}

void* allocateUnattached(size_t size) {
	return GeneralMemoryAllocator::get().allocMaxSpeed(size);
}

void freeUnattached(void* memory) {
	delugeDealloc(memory);
}

} // namespace lifetime

void Song::retireClip(Clip& clip, InstrumentRemoval outputIfUnused) {
	deleteClipObject(&clip, false, outputIfUnused);
}

void Song::dropOverlayPinsOffTheirOutput() {
	auto drop = [](deluge::overlay::OverlayTarget& target) {
		if (target.clip != nullptr && target.clip->output != target.output) {
			target.clip = nullptr; // Follow Track
		}
	};
	drop(overlayGuide);
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		drop(output->overlayTarget);
	}
}

bool Song::isInMainList(Output const& output) const {
	for (Output const* thisOutput = firstOutput; thisOutput != nullptr; thisOutput = thisOutput->next) {
		if (thisOutput == &output) {
			return true;
		}
	}
	return false;
}

void Song::retireOutput(Output& output, OutputFate fate) {
	if (isInMainList(output)) {
		switch (fate) {
		case OutputFate::DELETE:
			deleteOutputThatIsInMainList(&output);
			break;
		case OutputFate::DELETE_OR_HIBERNATE:
			deleteOrHibernateOutput(&output);
			break;
		case OutputFate::DELETE_OR_HIBERNATE_IF_NO_CLIPS:
			deleteOrHibernateOutputIfNoClips(&output);
			break;
		}
		return;
	}

	// In no list: only ever made or loaded, or a replaced one
	switch (fate) {
	case OutputFate::DELETE:
		deleteOutput(&output);
		break;
	case OutputFate::DELETE_OR_HIBERNATE:
		deleteOrAddToHibernationListOutput(&output);
		break;
	case OutputFate::DELETE_OR_HIBERNATE_IF_NO_CLIPS:
		FREEZE_WITH_ERROR("E489"); // Only for outputs in the song, which could have clips
		break;
	}
}

void Song::replaceOutput(Output& oldOutput, Output& newOutput, OutputReplacement how) {
	switch (how) {
	case OutputReplacement::MOVE_CLIPS:
	case OutputReplacement::MOVE_CLIPS_DROPPING_MIDI_ONLY_ROWS:
		if (oldOutput.type == OutputType::AUDIO || newOutput.type == OutputType::AUDIO) {
			FREEZE_WITH_ERROR("E489"); // An audio output's clips can't go to another output
			return;
		}
		replaceInstrument(static_cast<Instrument*>(&oldOutput), static_cast<Instrument*>(&newOutput),
		                  how == OutputReplacement::MOVE_CLIPS);
		break;
	case OutputReplacement::MOVE_INSTANCES_ONLY:
		replaceOutputLowLevel(&newOutput, &oldOutput);
		break;
	}
}

void Song::clipLeaving(Clip& clip) {
	arrangementVersion.clipLeaving(&clip);
	if (currentClip_ == &clip) {
		currentClip_ = nullptr;
	}
	if (syncScalingClip == &clip) {
		if (this == currentSong) {
			setInputTickScaleClip(nullptr); // Puts the tick magnitude back as if the user had unset it
		}
		else {
			syncScalingClip = nullptr; // Still loading: setting it properly happens at the end of that
		}
	}
	for (SessionMacro& m : sessionMacros) {
		if (m.kind == CLIP_LAUNCH && m.clip == &clip) {
			m.kind = NO_MACRO;
		}
	}
	if (overlayGuide.clip == &clip) {
		overlayGuide.clip = nullptr; // Fall back to Follow Track on the same output
	}
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		if (output->overlayTarget.clip == &clip) {
			output->overlayTarget.clip = nullptr;
		}
	}
	lifetime::notifyUi({.type = LifetimeEventType::CLIP_LEAVING, .clip = &clip});
}

void Song::outputLeaving(Output& output) {
	arrangementVersion.outputLeaving(this, &output);
	forgetOutputReferences(output);
}

void Song::forgetOutputReferences(Output& output) {
	clearRecordingFromReferencesTo(&output);
	for (SessionMacro& m : sessionMacros) {
		if (m.kind == OUTPUT_CYCLE && m.output == &output) {
			m.kind = NO_MACRO;
		}
	}
	if (overlayGuide.output == &output) {
		overlayGuide.clear();
	}
	for (Output* other = firstOutput; other != nullptr; other = other->next) {
		if (other->overlayTarget.output == &output) {
			other->overlayTarget.clear();
		}
	}
	// A hibernated output stays allocated, but the loops here and in clipLeaving() only visit the outputs in the song.
	// Its own target would be left pointing at an output or clip that's deleted while it sleeps, and used again when
	// it's woken up.
	output.overlayTarget.clear();
	lifetime::notifyUi({.type = LifetimeEventType::OUTPUT_LEAVING, .output = &output});
}

void Song::outputReplaced(Output& oldOutput, Output& newOutput) {
	arrangementVersion.outputReplaced(&oldOutput, &newOutput);
	retargetRecordingFromReferences(&oldOutput, &newOutput);
	for (SessionMacro& m : sessionMacros) {
		if (m.kind == OUTPUT_CYCLE && m.output == &oldOutput) {
			m.output = &newOutput; // Its clips came over
		}
	}
	auto retargetOverlay = [&](deluge::overlay::OverlayTarget& target, Output const* owner) {
		if (target.output == &oldOutput) {
			if (!deluge::overlay::isEligibleOutputType(newOutput.type) || owner == &newOutput) {
				target.clear();
			}
			else {
				target.output = &newOutput;
				if (target.clip != nullptr && target.clip->output != &newOutput) {
					target.clip = nullptr;
				}
			}
		}
	};
	retargetOverlay(overlayGuide, nullptr);
	for (Output* other = firstOutput; other != nullptr; other = other->next) {
		retargetOverlay(other->overlayTarget, other);
	}
	retargetOverlay(newOutput.overlayTarget, &newOutput);
	lifetime::notifyUi({.type = LifetimeEventType::OUTPUT_REPLACED, .output = &oldOutput, .replacement = &newOutput});
}

#if DELUGE_CHECK_INVARIANTS

namespace {

/// A set of pointers, for checking membership in O(log n) without touching the objects. Empty (and ok() false) if
/// there wasn't the RAM for it
class PointerSet {
public:
	explicit PointerSet(int32_t capacity) : capacity_(capacity) {
		if (capacity > 0) {
			data_ = static_cast<uintptr_t*>(
			    GeneralMemoryAllocator::get().allocLowSpeed(sizeof(uintptr_t) * static_cast<uint32_t>(capacity)));
		}
	}
	~PointerSet() {
		if (data_ != nullptr) {
			delugeDealloc(data_);
		}
	}
	PointerSet(PointerSet const&) = delete;
	PointerSet& operator=(PointerSet const&) = delete;

	[[nodiscard]] bool ok() const { return capacity_ == 0 || data_ != nullptr; }
	void add(void const* p) {
		if (data_ != nullptr && size_ < capacity_) {
			data_[size_++] = reinterpret_cast<uintptr_t>(p);
		}
	}
	/// After adding everything. Returns whether anything was added twice
	bool sortAndFindDuplicate() {
		if (data_ == nullptr) {
			return false;
		}
		std::sort(data_, data_ + size_);
		return std::adjacent_find(data_, data_ + size_) != data_ + size_;
	}
	[[nodiscard]] bool contains(void const* p) const {
		return data_ != nullptr && std::binary_search(data_, data_ + size_, reinterpret_cast<uintptr_t>(p));
	}

private:
	uintptr_t* data_ = nullptr;
	int32_t capacity_;
	int32_t size_ = 0;
};

struct Broken {
	char const* code;
	char const* what;
};

constexpr int32_t kMaxListLength = 100000; // Longer than this, a linked list must have a loop

} // namespace

void Song::checkInvariants(char const* where) {
	Broken broken{nullptr, nullptr};
	auto fail = [&](char const* code, char const* what) {
		if (broken.code == nullptr) {
			broken = {code, what};
		}
	};

	// 8: the lists of outputs are lists, and a hibernating instrument isn't also in the song
	int32_t numOutputs = 0;
	for (Output* output = firstOutput; output != nullptr && numOutputs <= kMaxListLength; output = output->next) {
		numOutputs++;
	}
	int32_t numHibernating = 0;
	for (Output* output = firstHibernatingInstrument; output != nullptr && numHibernating <= kMaxListLength;
	     output = output->next) {
		numHibernating++;
	}
	if (numOutputs > kMaxListLength || numHibernating > kMaxListLength) {
		fail("E488", "list of outputs has a loop");
		D_PRINTLN("Song invariant broken (after %s): %s", where, broken.what);
		FREEZE_WITH_ERROR("E488");
		return;
	}
	PointerSet outputs(numOutputs);
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		outputs.add(output);
	}
	int32_t numClips = sessionClips.getNumElements() + arrangementOnlyClips.getNumElements();
	PointerSet clips(numClips);
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		clips.add(sessionClips.getClipAtIndex(c));
	}
	for (int32_t c = 0; c < arrangementOnlyClips.getNumElements(); c++) {
		clips.add(arrangementOnlyClips.getClipAtIndex(c));
	}
	if (!outputs.ok() || !clips.ok()) {
		return; // No RAM to check with
	}
	if (outputs.sortAndFindDuplicate()) {
		fail("E488", "output in the list of outputs twice");
	}
	for (Output* output = firstHibernatingInstrument; output != nullptr; output = output->next) {
		if (outputs.contains(output)) {
			fail("E488", "hibernating instrument also in the song");
		}
	}
	if (hibernatingMIDIInstrument != nullptr && outputs.contains(hibernatingMIDIInstrument)) {
		fail("E488", "hibernating MIDI instrument also in the song");
	}

	// 1: each clip is in the song once, and its output is in the song (so not hibernating)
	if (clips.sortAndFindDuplicate()) {
		fail("E480", "clip in the song twice");
	}
	auto checkClipOutputs = [&](ClipArray& array) {
		for (int32_t c = 0; c < array.getNumElements(); c++) {
			Clip* clip = array.getClipAtIndex(c);
			if (clip->output == nullptr || !outputs.contains(clip->output)) {
				fail("E480", "clip's output not in the song");
			}
		}
	};
	checkClipOutputs(sessionClips);
	checkClipOutputs(arrangementOnlyClips);

	// 2: each clip instance's clip is in the song and of that output; no white clip has two instances in one version
	int32_t numLiveInstances = 0;
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		numLiveInstances += output->clipInstances.getNumElements();
	}
	if (!outputClipInstanceListIsCurrentlyInvalid) {
		PointerSet liveWhiteClips(numLiveInstances);
		for (Output* output = firstOutput; output != nullptr; output = output->next) {
			for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
				Clip* clip = output->clipInstances.getElement(i)->clip;
				if (clip == nullptr) {
					continue;
				}
				if (!clips.contains(clip)) {
					fail("E481", "clip instance's clip not in the song");
					continue;
				}
				if (clip->output != output) {
					fail("E481", "clip instance's clip belongs to another output");
				}
				if (clip->isArrangementOnlyClip()) {
					liveWhiteClips.add(clip);
				}
			}
		}
		if (liveWhiteClips.sortAndFindDuplicate()) {
			fail("E481", "white clip used by two instances");
		}
	}

	// 3: the other arrangement version only has outputs and clips in the song
	if (char const* what = arrangementVersion.checkEntriesLive(this)) {
		fail("E482", what);
	}
	else if (arrangementVersion.exists()) {
		int32_t numVersionInstances = 0;
		arrangementVersion.forEachClip([&](Clip* /*clip*/) { numVersionInstances++; });
		PointerSet versionWhiteClips(numVersionInstances);
		arrangementVersion.forEachClip([&](Clip* clip) {
			if (clip != nullptr && clip->isArrangementOnlyClip()) {
				versionWhiteClips.add(clip);
			}
		});
		if (versionWhiteClips.sortAndFindDuplicate()) {
			fail("E482", "white clip used by two instances of the other arrangement version");
		}
	}

	// 4: each output's active clip is one of its clips in the song
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		Clip* activeClip = output->getActiveClip();
		if (activeClip != nullptr && (!clips.contains(activeClip) || activeClip->output != output)) {
			fail("E483", "output's active clip not one of its clips in the song");
		}
	}

	// 5: the song's clip pointers
	if (currentClip_ != nullptr && !clips.contains(currentClip_)) {
		fail("E484", "current clip not in the song");
	}
	if (syncScalingClip != nullptr && !clips.contains(syncScalingClip)) {
		fail("E484", "sync scaling clip not in the song");
	}

	// 6: kits' drum pointers are to their own drums
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT) {
			continue;
		}
		Kit* kit = static_cast<Kit*>(output);
		int32_t numDrums = 0;
		for (Drum* drum = kit->firstDrum; drum != nullptr && numDrums <= kMaxListLength; drum = drum->next) {
			numDrums++;
		}
		if (numDrums > kMaxListLength) {
			fail("E485", "kit's list of drums has a loop");
			break;
		}
		PointerSet drums(numDrums);
		for (Drum* drum = kit->firstDrum; drum != nullptr; drum = drum->next) {
			drums.add(drum);
		}
		if (!drums.ok()) {
			continue;
		}
		if (drums.sortAndFindDuplicate()) {
			fail("E485", "drum in a kit twice");
		}
		if (kit->selectedDrum != nullptr && !drums.contains(kit->selectedDrum)) {
			fail("E485", "kit's selected drum not in it");
		}
		for (int32_t d = 0; d < kit->drumsWithRenderingActive.getNumElements(); d++) {
			auto* drum = reinterpret_cast<Drum*>(static_cast<intptr_t>(kit->drumsWithRenderingActive.getKeyAtIndex(d)));
			if (!drums.contains(drum)) {
				fail("E485", "kit rendering a drum not in it");
			}
		}
		auto checkNoteRows = [&](ClipArray& array) {
			for (int32_t c = 0; c < array.getNumElements(); c++) {
				Clip* clip = array.getClipAtIndex(c);
				if (clip->output != kit || clip->type != ClipType::INSTRUMENT) {
					continue;
				}
				auto* instrumentClip = static_cast<InstrumentClip*>(clip);
				for (int32_t i = 0; i < instrumentClip->noteRows.getNumElements(); i++) {
					Drum* drum = instrumentClip->noteRows.getElement(i)->drum;
					if (drum != nullptr && !drums.contains(drum)) {
						fail("E485", "kit clip's row has a drum not in the kit");
					}
				}
			}
		};
		checkNoteRows(sessionClips);
		checkNoteRows(arrangementOnlyClips);
	}

	// 7: other pointers the song keeps
	for (SessionMacro const& m : sessionMacros) {
		if (m.kind == CLIP_LAUNCH && !clips.contains(m.clip)) {
			fail("E486", "session macro's clip not in the song");
		}
		if (m.kind == OUTPUT_CYCLE && !outputs.contains(m.output)) {
			fail("E486", "session macro's output not in the song");
		}
	}
	auto checkOverlayTarget = [&](deluge::overlay::OverlayTarget const& target, Output const* owner) {
		if (target.clip != nullptr) {
			if (target.output == nullptr || !clips.contains(target.clip) || target.clip->output != target.output) {
				fail("E486", "overlay target's pinned clip not on its output in the song");
			}
		}
		if (target.output != nullptr) {
			if (!outputs.contains(target.output)) {
				fail("E486", "overlay target's output not in the song");
			}
			else if (owner != nullptr && target.output == owner) {
				fail("E486", "overlay target points to its own output");
			}
		}
	};
	checkOverlayTarget(overlayGuide, nullptr);
	for (Output* output = firstOutput; output != nullptr; output = output->next) {
		Output* recordingFrom = output->getOutputRecordingFrom();
		if (recordingFrom != nullptr && !outputs.contains(recordingFrom)) {
			fail("E486", "audio track recording from an output not in the song");
		}
		checkOverlayTarget(output->overlayTarget, output);
	}
	for (Output* output = firstHibernatingInstrument; output != nullptr; output = output->next) {
		if (!output->overlayTarget.empty()) {
			fail("E486", "hibernating instrument kept an overlay target");
		}
	}
	if (hibernatingMIDIInstrument != nullptr && !hibernatingMIDIInstrument->overlayTarget.empty()) {
		fail("E486", "hibernating MIDI instrument kept an overlay target");
	}

	// And the UI's, while it's showing this song
	if (broken.code == nullptr && this == currentSong) {
		if (char const* what = lifetime::checkUiPointers(*this)) {
			fail("E487", what);
		}
	}

	if (broken.code != nullptr) {
		D_PRINTLN("Song invariant broken (after %s): %s", where, broken.what);
		FREEZE_WITH_ERROR(broken.code);
	}
}

#endif
