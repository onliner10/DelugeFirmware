/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "processing/source.h"
#include "definitions_cxx.hpp"
#include "dsp/dx/engine.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/sound_editor.h"
#include "memory/memory_allocator_interface.h"
#include "model/sample/sample.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/multi_range/zones_playing_notes.h"
#include "storage/wave_table/wave_table.h"
#include "util/functions.h"
#include <algorithm>
#include <cstring>

Source::Source() {

	transpose = 0;
	cents = 0;
	repeatMode = SampleRepeatMode::CUT;

	// Synth stuff
	oscType = OscType::SQUARE;

	timeStretchAmount = 0;

	defaultRangeI = -1;
	dxPatch = nullptr;
}

Source::~Source() {
	// destruct dxPatch if it was allocated
	if (dxPatch != nullptr) {
		dxPatch->~DxPatch();
		delugeDealloc(dxPatch);
		dxPatch = nullptr;
	}
	destructAllMultiRanges();
}

// Destructs the actual MultiRanges, but doesn't actually deallocate the memory, aka calling empty() on the Array - the
// caller must do this.
void Source::destructAllMultiRanges() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		AudioEngine::logAction("destructAllMultiRanges()");
		AudioEngine::routineWithClusterLoading();
		ranges.getElement(e)->~MultiRange();
	}
}

// Only to be called if already determined that oscType == OscType::SAMPLE
int32_t Source::getLengthInSamplesAtSystemSampleRate(int32_t note, bool forTimeStretching) {
	MultiRange* range = getRange(note);
	if (range != nullptr) {
		return ((SampleHolder*)range->getAudioFileHolder())->getLengthInSamplesAtSystemSampleRate(forTimeStretching);
	}
	return 1; // Why did I put 1?
}

void Source::setCents(int32_t newCents) {
	cents = newCents;
	recalculateFineTuner();
}

void Source::recalculateFineTuner() {
	fineTuner.setup((int32_t)cents * 42949672);
}

// This function has to give the same result as Sound::renderingVoicesInStereo(). The duplication is for optimization.
bool Source::renderInStereo(Sound* s, SampleHolder* sampleHolder) {
	if (!AudioEngine::renderInStereo) {
		return false;
	}

	if (s->unisonStereoSpread && s->numUnison > 1) {
		return true;
	}

	return (oscType == OscType::SAMPLE && sampleHolder && sampleHolder->audioFile
	        && sampleHolder->audioFile->numChannels == 2)
	       || (oscType == OscType::INPUT_STEREO && (AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn));
}

void Source::detachAllAudioFiles() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		if (!(e & 7)) { // 7 works, 15 occasionally drops voices - for multisampled synths
			AudioEngine::routineWithClusterLoading();
		}
		ranges.getElement(e)->getAudioFileHolder()->setAudioFile(nullptr);
	}
}

Error Source::loadAllSamples(bool mayActuallyReadFiles) {
	Error firstError = Error::NONE;
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		AudioEngine::logAction("Source::loadAllSamples");
		if (!(e & 3)) { // 3 works, 7 occasionally drops voices - for multisampled synths
			AudioEngine::routineWithClusterLoading();
		}
		if (mayActuallyReadFiles && shouldAbortLoading()) {
			return Error::ABORTED_BY_USER;
		}
		Error error = ranges.getElement(e)->getAudioFileHolder()->loadFile(
		    sampleControls.isCurrentlyReversed(), false, mayActuallyReadFiles, CLUSTER_ENQUEUE, nullptr, true);
		// Keep going so the other zones load, but say so at the end: that zone stays silent. (A sample that's just
		// missing from the card isn't an error here, as before)
		if (error == Error::INSUFFICIENT_RAM && firstError == Error::NONE) {
			firstError = error;
		}
	}

	if (mayActuallyReadFiles) {
		lazyPending = false; // Every zone's been loaded, or tried
	}
	return firstError;
}

// Multisamples with at least this many zones get loaded lazily when previewing presets
constexpr int32_t kMinRangesToLoadLazily = 8;

bool Source::rangePlaysAnyOf(int32_t e, std::span<const int16_t> notes) {
	for (int16_t note : notes) {
		if (getRangeIndex(note) == e) {
			return true;
		}
	}
	return false;
}

void Source::ZonesPlaying::findZones() {
	zones_ = zonesPlayingNotes<kMaxLazyRanges>(notes_, [this](int32_t note) { return source_.getRangeIndex(note); });
}

void Source::loadRange(int32_t e) {
	// A zone that fails to load just stays silent, as in loadAllSamples() - which loads it again the next time the
	// Sound is fully loaded
	(void)ranges.getElement(e)->getAudioFileHolder()->loadFile(sampleControls.isCurrentlyReversed(), false, true,
	                                                           CLUSTER_ENQUEUE, nullptr, true);
}

Error Source::loadSamplesForNotes(std::span<const int16_t> notes) {
	int32_t numRanges = ranges.getNumElements();
	if (oscType != OscType::SAMPLE || numRanges < kMinRangesToLoadLazily || numRanges > kMaxLazyRanges) {
		return loadAllSamples(true);
	}

	lazyTried.reset();
	lazyNumRanges = numRanges;
	lazyPending = false;
	ZonesPlaying playing{*this, notes};
	int32_t numLoaded = 0;
	for (int32_t e = 0; e < numRanges; e++) {
		if (ranges.getElement(e)->getAudioFileHolder()->audioFile) {
			lazyTried[e] = true; // Was already in memory
			continue;
		}
		if (!playing[e]) {
			lazyPending = true;
			continue;
		}
		if (!(numLoaded++ & 3)) { // As in loadAllSamples()
			AudioEngine::routineWithClusterLoading();
		}
		if (shouldAbortLoading()) {
			return Error::ABORTED_BY_USER;
		}
		lazyTried[e] = true;
		loadRange(e);
	}
	return Error::NONE;
}

bool Source::loadLazySample(std::span<const int16_t> notes, bool anyOther) {
	if (!lazyPending) {
		return false;
	}
	int32_t numRanges = ranges.getNumElements();
	if (numRanges != lazyNumRanges || numRanges > kMaxLazyRanges) {
		// Zones were added or removed since: just try any that aren't loaded, once more
		lazyTried.reset();
		lazyNumRanges = std::min(numRanges, kMaxLazyRanges);
	}

	ZonesPlaying playing{*this, notes};
	int32_t toLoad = -1;
	bool anyLeft = false;
	for (int32_t e = 0; e < lazyNumRanges; e++) {
		if (lazyTried[e]) {
			continue;
		}
		if (ranges.getElement(e)->getAudioFileHolder()->audioFile) {
			lazyTried[e] = true;
			continue;
		}
		anyLeft = true;
		if (playing[e]) {
			toLoad = e; // These first
			break;
		}
		if (anyOther && toLoad < 0) {
			toLoad = e;
		}
	}

	if (!anyLeft) {
		lazyPending = false;
		return false;
	}
	if (toLoad < 0) {
		return false;
	}
	lazyTried[toLoad] = true;
	loadRange(toLoad);
	return true;
}

// Only to be called if already determined that oscType == OscType::SAMPLE
void Source::setReversed(bool newReversed) {
	sampleControls.reversed = newReversed;
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		MultiRange* range = (MultisampleRange*)ranges.getElement(e);
		SampleHolder* holder = (SampleHolder*)range->getAudioFileHolder();
		Sample* sample = (Sample*)holder->audioFile;
		if (sample) {
			if (sampleControls.isCurrentlyReversed() && holder->endPos > sample->lengthInSamples) {
				holder->endPos = sample->lengthInSamples;
			}
			holder->claimClusterReasons(sampleControls.isCurrentlyReversed());
		}
	}
}

MultiRange* Source::getRange(int32_t note) {
	if (ranges.getNumElements() == 1) {
		return ranges.getElement(0);
	}
	else if (ranges.getNumElements() == 0) {
		return nullptr;
	}
	else {
		defaultRangeI = ranges.search(note, GREATER_OR_EQUAL);
		if (defaultRangeI == ranges.getNumElements()) {
			defaultRangeI--;
		}
		return ranges.getElement(defaultRangeI);
	}
}

int32_t Source::getRangeIndex(int32_t note) {
	if (ranges.getNumElements() <= 1) {
		return 0;
	}
	else {
		int32_t e = ranges.search(note, GREATER_OR_EQUAL);
		if (e == ranges.getNumElements()) {
			e--;
		}
		return e;
	}
}

MultiRange* Source::getOrCreateFirstRange() {
	if (!ranges.getNumElements()) {
		MultiRange* newRange = ranges.insertMultiRange(
		    0); // Default option - allowed e.g. for a new Sound where the current process is the Ranges get set up
		        // before oscType is switched over to SAMPLE - but this can't happen for WAVETABLE so that's ok
		if (!newRange) {
			return nullptr;
		}

		newRange->topNote = 32767;
		return newRange;
	}

	else {
		return ranges.getElement(0);
	}
}

namespace {
template <typename Range, auto holder>
bool anyRangeHasAudioFile(MultiRangeArray& ranges, int16_t& hint) {
	int32_t numRanges = ranges.getNumElements();
	// The one found last time first: with zones left unloaded (see loadSamplesForNotes()), the first few often aren't
	if (hint < numRanges && (static_cast<Range*>(ranges.getElementAddress(hint))->*holder).audioFile) {
		return true;
	}
	for (int32_t e = 0; e < numRanges; e++) {
		if ((static_cast<Range*>(ranges.getElementAddress(e))->*holder).audioFile) {
			hint = static_cast<int16_t>(e);
			return true;
		}
	}
	return false;
}

#pragma GCC diagnostic push
// Both are non-standard-layout, but GCC supports offsetof on them
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
// Both range types keep their file at the same place, so which of the two loops below runs doesn't change the answer,
// even if a range isn't of the type the array's element size says (Sound::readSourceFromFile() picks it by oscType)
static_assert(__builtin_offsetof(MultisampleRange, sampleHolder.audioFile)
              == __builtin_offsetof(MultiWaveTableRange, waveTableHolder.audioFile));
#pragma GCC diagnostic pop
} // namespace

bool Source::hasAtLeastOneAudioFileLoaded() {
	// Read the ranges' holders directly, rather than through getElement() and a virtual getAudioFileHolder() per
	// range. The element size gives the range type, as in MultiRangeArray::insertMultiRange().
	static_assert(sizeof(MultisampleRange) != sizeof(MultiWaveTableRange));
	if (ranges.elementSize == sizeof(MultisampleRange)) {
		return anyRangeHasAudioFile<MultisampleRange, &MultisampleRange::sampleHolder>(ranges, loadedRangeHint);
	}
	return anyRangeHasAudioFile<MultiWaveTableRange, &MultiWaveTableRange::waveTableHolder>(ranges, loadedRangeHint);
}

void Source::doneReadingFromFile(Sound* sound) {

	SynthMode synthMode = sound->getSynthMode();

	if (synthMode == SynthMode::FM) {
		oscType = OscType::SINE;
	}
	else if (synthMode == SynthMode::RINGMOD) {
		oscType = std::min(oscType, kLastRingmoddableOscType);
	}

	bool isActualSampleOscillator = (synthMode != SynthMode::FM && oscType == OscType::SAMPLE);

	if (oscType == OscType::SAMPLE) {
		for (int32_t e = 0; e < ranges.getNumElements(); e++) {
			MultisampleRange* range = (MultisampleRange*)ranges.getElement(e);
			if (isActualSampleOscillator) {
				range->sampleHolder.transpose += transpose;
				range->sampleHolder.setCents(range->sampleHolder.cents + cents);
			}
			else {
				range->sampleHolder.recalculateFineTuner();
			}
		}
	}

	if (isActualSampleOscillator) {
		transpose = 0;
		setCents(0);
	}

	else {
		recalculateFineTuner();
	}
}

// Only to be called if already determined that oscType == OscType::SAMPLE
bool Source::hasAnyLoopEndPoint() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		MultisampleRange* range = (MultisampleRange*)ranges.getElement(e);
		if (range->sampleHolder.loopEndPos) {
			return true;
		}
	}
	return false;
}

// Return current osc type
OscType Source::getOscType() {
	return oscType;
}

// If setting to SAMPLE or WAVETABLE, you must call killAllVoices before this, because ranges is going to get
// emptied.
void Source::setOscType(OscType newType) {

	int32_t multiRangeSize;
	if (newType == OscType::SAMPLE) {
		multiRangeSize = sizeof(MultisampleRange);
possiblyDeleteRanges:
		if (ranges.elementSize != multiRangeSize) {

			/*
			if (ranges.anyRangeHasAudioFile()) {

			}

			destructAllMultiRanges();
			*/

doChangeType:
			Error error = ranges.changeType(multiRangeSize);
			if (error != Error::NONE) {
				destructAllMultiRanges();
				ranges.empty();
				soundEditor.currentMultiRangeIndex = 0;
				goto doChangeType; // Can't fail now it's empty.
			}

			oscType = newType;

			getOrCreateFirstRange(); // Ensure there's at least 1. If this returns NULL and we're in the SoundEditor or
			                         // something, we're screwed.

			// Only for the source being edited: this also runs for other Sounds being loaded or changed, and pointing
			// the sound editor at their ranges would leave it editing the wrong Sound (or freed memory)
			if (soundEditor.currentSource == this && soundEditor.currentMultiRangeIndex >= 0
			    && soundEditor.currentMultiRangeIndex < ranges.getNumElements()) {
				soundEditor.currentMultiRange =
				    (MultiRange*)ranges.getElementAddress(soundEditor.currentMultiRangeIndex);
			}
		}
	}
	else if (newType == OscType::WAVETABLE) {
		multiRangeSize = sizeof(MultiWaveTableRange);
		goto possiblyDeleteRanges;
	}

	oscType = newType;
	if (oscType == OscType::DX7) {
		ensureDxPatch();
	}
}

DxPatch* Source::ensureDxPatch() {
	if (dxPatch == nullptr) {
		DxEngine* engine = getDxEngine();
		if (engine == nullptr) {
			return nullptr;
		}
		dxPatch = engine->newPatch();
	}
	return dxPatch;
};

/*
    for (int32_t e = 0; e < ranges.getNumElements(); e++) {
        ranges.getElement(e)->
    }

 */

bool Source::zoneReady(int32_t e) {
	auto* holder = static_cast<SampleHolder*>(ranges.getElement(e)->getAudioFileHolder());
	if (holder->audioFile == nullptr) {
		// Still to be loaded lazily? Otherwise the file is missing, and there's nothing to wait for
		return !(lazyPending && e < kMaxLazyRanges && ranges.getNumElements() == lazyNumRanges && !lazyTried[e]
		         && !holder->filePath.isEmpty());
	}
	auto* sample = static_cast<Sample*>(holder->audioFile);
	int32_t firstIndex = holder->startPlaybackAtByte >> Cluster::size_magnitude;
	if (firstIndex < 0 || firstIndex >= sample->clusters.getNumElements()) {
		return true; // Nothing to play there anyway
	}
	// Whether or not it's claimed: an idle instrument's starts are released, but usually still in RAM
	Cluster* first = sample->clusters.getElement(firstIndex)->cluster;
	return first != nullptr && first->loaded;
}

bool Source::zonesReadyFor(std::span<const int16_t> notes, bool allZones) {
	if (oscType != OscType::SAMPLE || ranges.getNumElements() == 0) {
		return true;
	}
	if (allZones) {
		for (int32_t e = 0; e < ranges.getNumElements(); e++) {
			if (!zoneReady(e)) {
				return false;
			}
		}
		return true;
	}
	for (int16_t note : notes) {
		if (!zoneReady(getRangeIndex(note))) {
			return false;
		}
	}
	return true;
}

bool Source::hasLazySampleFor(std::span<const int16_t> notes) {
	if (!lazyPending || ranges.getNumElements() != lazyNumRanges) {
		return lazyPending; // Zones changed since: let loadLazySample() sort it out
	}
	for (int16_t note : notes) {
		int32_t e = getRangeIndex(note);
		if (e < lazyNumRanges && !lazyTried[e] && !ranges.getElement(e)->getAudioFileHolder()->audioFile) {
			return true;
		}
	}
	return false;
}

void Source::loadZoneStartsNowFor(std::span<const int16_t> notes) {
	if (oscType != OscType::SAMPLE) {
		return;
	}
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		auto* holder = static_cast<SampleHolder*>(ranges.getElement(e)->getAudioFileHolder());
		if (holder->audioFile != nullptr && rangePlaysAnyOf(e, notes)) {
			Cluster* first = holder->clustersForStart[0];
			if (first == nullptr || !first->loaded) {
				holder->claimClusterReasons(sampleControls.isCurrentlyReversed(), CLUSTER_LOAD_IMMEDIATELY_OR_ENQUEUE);
			}
		}
	}
}
