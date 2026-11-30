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

#include "model/song/arrangement_version.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_node_vector.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "storage/storage_manager.h"
#include "util/d_stringbuf.h"
#include <cstring>
#include <new>

namespace {

UnpatchedParamSet* songParams(Song* song) {
	ParamCollectionSummary* summary = song->paramManager.getUnpatchedParamSetSummary();
	return (summary != nullptr) ? static_cast<UnpatchedParamSet*>(summary->paramCollection) : nullptr;
}

// Compares pointers only: one that left the song may have been freed
bool outputInSong(Song* song, Output const* output) {
	for (Output* o = song->firstOutput; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

// Compares pointers only: a clip that left the song may have been freed
bool clipInSong(Song* song, Clip* clip) {
	return song->sessionClips.getIndexForClip(clip) >= 0 || song->arrangementOnlyClips.getIndexForClip(clip) >= 0;
}

// Reads a long hex attribute value a few characters at a time (it can run past the read buffer), calling f with each
// chunk of chunkSize characters
template <typename F>
void readHexValue(Deserializer& reader, int32_t chunkSize, F f) {
	if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
		return;
	}
	char const* firstChars = reader.readNextCharsOfTagOrAttributeValue(2);
	if (!firstChars || firstChars[0] != '0' || firstChars[1] != 'x') {
		return;
	}
	while (char const* chars = reader.readNextCharsOfTagOrAttributeValue(chunkSize)) {
		f(chars);
	}
}

void writeHexAttributeStart(Serializer& writer, char const* name) {
	writer.insertCommaIfNeeded();
	writer.write("\n");
	writer.printIndents();
	writer.writeTagNameAndSeperator(name);
	writer.write("\"0x");
}

} // namespace

bool ArrangementVersion::Instance::hasClip(Clip const* c) const {
	return clip == c && c != nullptr && clipSerial == c->serial.value();
}

ArrangementVersion::Instance ArrangementVersion::makeInstance(Output* output, Clip* clip, int32_t pos, int32_t length) {
	return {output, clip, output->serial.value(), (clip != nullptr) ? clip->serial.value() : 0, pos, length};
}

void ArrangementVersion::clear() {
	if (instances != nullptr) {
		delugeDealloc(instances);
		instances = nullptr;
	}
	numInstances = 0;
	if (automation != nullptr) {
		for (int32_t p = 0; p < numAutomation; p++) {
			automation[p].~LazyParamNodeVector();
		}
		delugeDealloc(automation);
		automation = nullptr;
	}
	numAutomation = 0;
	parts.clear();
	present = false;
	liveIsB = false;
}

bool ArrangementVersion::takeLiveInstances(Song* song, Instance** instancesOut, int32_t* numOut) {
	int32_t count = 0;
	for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
		count += output->clipInstances.getNumElements();
	}
	*instancesOut = nullptr;
	*numOut = count;
	if (count == 0) {
		return true;
	}
	auto* copy = static_cast<Instance*>(GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Instance) * count));
	if (copy == nullptr) {
		return false;
	}
	int32_t n = 0;
	for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
		for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
			ClipInstance* clipInstance = output->clipInstances.getElement(i);
			copy[n++] = makeInstance(output, clipInstance->clip, clipInstance->pos, clipInstance->length);
		}
	}
	*instancesOut = copy;
	return true;
}

bool ArrangementVersion::storeCopyOf(Song* song) {
	clear();
	if (!takeLiveInstances(song, &instances, &numInstances)) {
		return false;
	}
	parts = song->arrangerParts;

	if (UnpatchedParamSet* params = songParams(song)) {
		numAutomation = params->getNumParams();
		automation = static_cast<LazyParamNodeVector*>(
		    GeneralMemoryAllocator::get().allocLowSpeed(sizeof(LazyParamNodeVector) * numAutomation));
		if (automation == nullptr) {
			numAutomation = 0;
			clear();
			return false;
		}
		for (int32_t p = 0; p < numAutomation; p++) {
			new (&automation[p]) LazyParamNodeVector();
		}
		for (int32_t p = 0; p < numAutomation; p++) {
			if (!automation[p].cloneFrom(&params->params[p].nodes)) {
				clear();
				return false;
			}
		}
	}

	present = true;
	liveIsB = true; // What's being worked on carries on as B; A is stored as it is now
	// Undo steps from before would change the song under A too (e.g. delete a white clip it now uses), not knowing
	// it's there
	actionLogger.resetHistory(UndoBarrier::NONE);
	song->checkInvariants("storing an arrangement version");
	return true;
}

void ArrangementVersion::dropStaleEntries(Song* song) {
	int32_t kept = 0;
	for (int32_t i = 0; i < numInstances; i++) {
		Instance const& entry = instances[i];
		// Pointers first: only something still in the song may be looked at
		if (!outputInSong(song, entry.output) || !entry.isFor(entry.output)) {
			continue;
		}
		if (entry.clip != nullptr
		    && (!clipInSong(song, entry.clip) || !entry.hasClip(entry.clip) || entry.clip->output != entry.output)) {
			continue;
		}
		instances[kept++] = entry;
	}
	numInstances = kept;
}

bool ArrangementVersion::uses(Clip const* clip) const {
	if (!present || clip == nullptr) {
		return false;
	}
	for (int32_t i = 0; i < numInstances; i++) {
		if (instances[i].hasClip(clip)) {
			return true;
		}
	}
	return false;
}

bool ArrangementVersion::usesOutput(Output const* output) const {
	if (!present || output == nullptr) {
		return false;
	}
	for (int32_t i = 0; i < numInstances; i++) {
		if (instances[i].isFor(output)) {
			return true;
		}
	}
	return false;
}

void ArrangementVersion::outputLeaving(Song* song, Output* output) {
	if (!present) {
		return;
	}
	int32_t kept = 0;
	for (int32_t i = 0; i < numInstances; i++) {
		if (!instances[i].isFor(output)) {
			instances[kept++] = instances[i];
		}
	}
	numInstances = kept;
	for (int32_t c = song->arrangementOnlyClips.getNumElements() - 1; c >= 0; c--) {
		Clip* clip = song->arrangementOnlyClips.getClipAtIndex(c);
		if (clip->output == output && !output->clipHasInstance(clip)) {
			if (song->getCurrentClip() == clip) {
				song->setCurrentClip(nullptr);
			}
			song->arrangementOnlyClips.deleteAtIndex(c);
			song->retireClip(*clip, InstrumentRemoval::NONE);
		}
	}
}

void ArrangementVersion::outputReplaced(Output* oldOutput, Output* newOutput) {
	if (!present) {
		return;
	}
	for (int32_t i = 0; i < numInstances; i++) {
		if (instances[i].isFor(oldOutput)) {
			instances[i].output = newOutput;
			instances[i].outputSerial = newOutput->serial.value();
		}
	}
}

void ArrangementVersion::clipLeaving(Clip const* clip) {
	if (!present || clip == nullptr) {
		return;
	}
	int32_t kept = 0;
	for (int32_t i = 0; i < numInstances; i++) {
		if (!instances[i].hasClip(clip)) {
			instances[kept++] = instances[i];
		}
	}
	numInstances = kept;
}

#if DELUGE_CHECK_INVARIANTS
char const* ArrangementVersion::checkEntriesLive(Song* song) const {
	if (!present) {
		return nullptr;
	}
	for (int32_t i = 0; i < numInstances; i++) {
		Instance const& entry = instances[i];
		if (!outputInSong(song, entry.output) || !entry.isFor(entry.output)) {
			return "arrangement version entry for an output not in the song";
		}
		if (entry.clip != nullptr && (!clipInSong(song, entry.clip) || !entry.hasClip(entry.clip))) {
			return "arrangement version entry for a clip not in the song";
		}
	}
	return nullptr;
}
#endif

int32_t ArrangementVersion::numUses(Clip const* clip) const {
	if (!present || clip == nullptr) {
		return 0;
	}
	int32_t count = 0;
	for (int32_t i = 0; i < numInstances; i++) {
		count += instances[i].hasClip(clip) ? 1 : 0;
	}
	return count;
}

bool ArrangementVersion::sessionClipLeaving(Song* song, Clip* clip, bool liveKeepsIt, bool dropAll) {
	if (!present || clip == nullptr) {
		return false;
	}
	bool clipFree = !liveKeepsIt;
	bool stillUsed = false;
	int32_t kept = 0;
	for (int32_t i = 0; i < numInstances; i++) {
		Instance entry = instances[i];
		if (entry.hasClip(clip)) {
			if (dropAll) {
				continue;
			}
			if (clipFree) {
				clipFree = false;
				stillUsed = true;
			}
			else {
				// Its own white clone, as Arrangement::doUniqueCloneOnClipInstance() gives the live instances
				if (!song->arrangementOnlyClips.ensureEnoughSpaceAllocated(1)) {
					continue;
				}
				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithTimelineCounter* modelStack =
				    setupModelStackWithSong(modelStackMemory, song)->addTimelineCounter(clip);
				if (clip->clone(modelStack, true) != Error::NONE) {
					continue;
				}
				Clip* newClip = static_cast<Clip*>(modelStack->getTimelineCounter());
				newClip->section = 255;
				newClip->activeIfNoSolo = false;
				(void)song->arrangementOnlyClips.insertClipAtIndex(newClip, 0); // Can't fail: space ensured above
				entry.clip = newClip;
				entry.clipSerial = newClip->serial.value();
			}
		}
		instances[kept++] = entry;
	}
	numInstances = kept;
	return stillUsed;
}

bool ArrangementVersion::swapWith(Song* song) {
	if (!present) {
		return false;
	}
	dropStaleEntries(song);

	// Everything that can fail first
	Instance* liveCopy;
	int32_t numLive;
	if (!takeLiveInstances(song, &liveCopy, &numLive)) {
		return false;
	}
	for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
		int32_t needed = 0;
		for (int32_t i = 0; i < numInstances; i++) {
			needed += (instances[i].output == output);
		}
		int32_t extra = needed - output->clipInstances.getNumElements();
		if (extra > 0 && !output->clipInstances.ensureEnoughSpaceAllocated(extra)) {
			if (liveCopy != nullptr) {
				delugeDealloc(liveCopy);
			}
			return false;
		}
	}

	// While playing, what sounds now stops and what's there in the other version picks up at the same place
	bool playing = arrangement.hasPlaybackActive();
	int32_t livePos = playing ? arrangement.getLivePos() : 0;
	if (playing) {
		for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
			ClipInstance* clipInstance =
			    output->clipInstances.getElement(output->clipInstances.search(livePos + 1, LESS));
			if (clipInstance != nullptr && clipInstance->clip != nullptr
			    && clipInstance->pos + clipInstance->length > livePos) {
				clipInstance->clip->expectNoFurtherTicks(song);
				clipInstance->clip->activeIfNoSolo = false;
			}
		}
	}

	for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
		output->clipInstances.deleteAtIndex(0, output->clipInstances.getNumElements(), false);
	}
	for (int32_t i = 0; i < numInstances; i++) {
		Instance const& entry = instances[i];
		int32_t index = entry.output->clipInstances.insertAtKey(entry.pos);
		ClipInstance* clipInstance = entry.output->clipInstances.getElement(index);
		if (clipInstance != nullptr) { // Space was made above
			clipInstance->length = entry.length;
			clipInstance->clip = entry.clip;
		}
	}
	if (instances != nullptr) {
		delugeDealloc(instances);
	}
	instances = liveCopy;
	numInstances = numLive;

	std::swap(song->arrangerParts, parts);

	if (UnpatchedParamSet* params = songParams(song)) {
		// Playback and undo only look at the params flagged as automated, so the flags must follow the nodes
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithParamCollection* modelStack =
		    song->setupModelStackWithSongAsTimelineCounter(modelStackMemory)
		        ->addParamCollectionSummary(song->paramManager.getUnpatchedParamSetSummary());
		int32_t n = std::min(numAutomation, params->getNumParams());
		for (int32_t p = 0; p < n; p++) {
			params->params[p].nodes.swapStateWith(&automation[p]);
			if (params->params[p].isAutomated()) {
				params->paramHasAutomationNow(modelStack->summary, p);
			}
			else {
				params->paramHasNoAutomationNow(modelStack, p);
			}
		}
	}

	liveIsB = !liveIsB;

	if (playing) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack = song->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		song->paramManager.setPlayPos(livePos, modelStack, false);
		for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
			if (!song->isOutputActiveInArrangement(output)) {
				continue;
			}
			ClipInstance* clipInstance =
			    output->clipInstances.getElement(output->clipInstances.search(livePos + 1, LESS));
			if (clipInstance != nullptr && clipInstance->clip != nullptr
			    && clipInstance->pos + clipInstance->length > livePos) {
				arrangement.resumeClipInstancePlayback(clipInstance);
			}
		}
		playbackHandler.expectEvent();
	}
	song->checkInvariants("swapping arrangement versions");
	return true;
}

void ArrangementVersion::forget(Song* song) {
	if (!present) {
		return;
	}
	dropStaleEntries(song);
	present = false; // So uses() is false from here on

	// White clips only the stored version used go with it
	for (int32_t i = 0; i < numInstances; i++) {
		Clip* clip = instances[i].clip;
		if (clip == nullptr || !clip->isArrangementOnlyClip() || clip->output->clipHasInstance(clip)) {
			continue;
		}
		int32_t index = song->arrangementOnlyClips.getIndexForClip(clip);
		if (index < 0) {
			continue; // Already gone: it was in here twice
		}
		for (int32_t j = i + 1; j < numInstances; j++) {
			if (instances[j].clip == clip) {
				instances[j].clip = nullptr;
			}
		}
		Output* output = clip->output;
		if (song->getCurrentClip() == clip) {
			song->setCurrentClip(nullptr);
		}
		song->arrangementOnlyClips.deleteAtIndex(index);
		song->retireClip(*clip, InstrumentRemoval::NONE);
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		output->pickAnActiveClipIfPossible(setupModelStackWithSong(modelStackMemory, song), true);
	}
	clear();
	// Undo steps from before may swap versions that are no longer there
	actionLogger.resetHistory(UndoBarrier::NONE);
	song->checkInvariants("forgetting an arrangement version");
}

void ArrangementVersion::writeToFile(Serializer& writer, Song* song) {
	if (!present) {
		return;
	}
	dropStaleEntries(song);

	writer.writeOpeningTagBeginning("arrangementVersion");
	writer.writeAttribute("live", liveIsB ? "B" : "A");
	writer.writeOpeningTagEnd();

	writer.writeArrayStart("tracks");
	int32_t outputIndex = 0;
	for (Output* output = song->firstOutput; output != nullptr; output = output->next, outputIndex++) {
		bool any = false;
		for (int32_t i = 0; i < numInstances && !any; i++) {
			any = instances[i].output == output;
		}
		if (!any) {
			continue;
		}
		writer.writeOpeningTagBeginning("track", true);
		writer.writeAttribute("index", outputIndex, false);
		writeHexAttributeStart(writer, "clipInstances");
		for (int32_t i = 0; i < numInstances; i++) {
			Instance const& entry = instances[i];
			if (entry.output != output) {
				continue;
			}
			uint32_t clipCode = 0xFFFFFFFF;
			if (entry.clip != nullptr) {
				clipCode = entry.clip->indexForSaving;
				if (entry.clip->section == 255) {
					clipCode |= (1u << 31);
				}
			}
			char buffer[9];
			intToHex(entry.pos, buffer);
			writer.write(buffer);
			intToHex(entry.length, buffer);
			writer.write(buffer);
			intToHex(clipCode, buffer);
			writer.write(buffer);
		}
		writer.write("\"");
		writer.closeTag(true);
	}
	writer.writeArrayEnding("tracks");

	parts.writeToFile(writer);

	writer.writeArrayStart("automation");
	for (int32_t p = 0; p < numAutomation; p++) {
		int32_t numNodes = automation[p].getNumElements();
		if (numNodes == 0) {
			continue;
		}
		writer.writeOpeningTagBeginning("param", true);
		writer.writeAttribute("id", p, false);
		writeHexAttributeStart(writer, "nodes");
		for (int32_t n = 0; n < numNodes; n++) {
			ParamNode* node = automation[p].getElement(n);
			char buffer[9];
			intToHex(node->pos, buffer);
			writer.write(buffer);
			intToHex(node->value, buffer);
			writer.write(buffer);
			writer.write(node->interpolated ? "1" : "0");
		}
		writer.write("\"");
		writer.closeTag(true);
	}
	writer.writeArrayEnding("automation");

	writer.writeClosingTag("arrangementVersion");
}

void ArrangementVersion::readFromFile(Deserializer& reader) {
	clear();
	// Loaded as codes, turned into pointers by resolveAfterLoading()
	int32_t capacity = 0;
	auto addInstance = [&](int32_t outputIndex, int32_t pos, int32_t length, uint32_t clipCode) {
		if (numInstances == capacity) {
			int32_t newCapacity = capacity ? capacity * 2 : 64;
			auto* grown =
			    static_cast<Instance*>(GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Instance) * newCapacity));
			if (grown == nullptr) {
				return;
			}
			if (instances != nullptr) {
				memcpy(grown, instances, sizeof(Instance) * numInstances);
				delugeDealloc(instances);
			}
			instances = grown;
			capacity = newCapacity;
		}
		// Serials are filled in by resolveAfterLoading()
		instances[numInstances++] = {reinterpret_cast<Output*>(static_cast<intptr_t>(outputIndex)),
		                             reinterpret_cast<Clip*>(static_cast<uintptr_t>(clipCode)),
		                             0,
		                             0,
		                             pos,
		                             length};
	};

	char const* tagName;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "live")) {
			liveIsB = reader.readTagOrAttributeValue()[0] == 'B';
			reader.exitTag("live");
		}
		else if (!strcmp(tagName, "tracks")) {
			reader.match('[');
			while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "track")) {
					int32_t outputIndex = -1;
					reader.match('{');
					while (*(tagName = reader.readNextTagOrAttributeName())) {
						if (!strcmp(tagName, "index")) {
							outputIndex = reader.readTagOrAttributeValueInt();
						}
						else if (!strcmp(tagName, "clipInstances") && outputIndex >= 0) {
							readHexValue(reader, 24, [&](char const* chars) {
								int32_t pos = hexToIntFixedLength(chars, 8);
								int32_t length = hexToIntFixedLength(&chars[8], 8);
								uint32_t clipCode = hexToIntFixedLength(&chars[16], 8);
								if (pos >= 0 && length > 0 && pos <= kMaxSequenceLength - length) {
									addInstance(outputIndex, pos, length, clipCode);
								}
							});
						}
						reader.exitTag(tagName);
					}
					reader.match('}');
					reader.exitTag("track", true);
				}
				else {
					reader.exitTag(tagName);
				}
			}
			reader.exitTag("tracks");
			reader.match(']');
		}
		else if (!strcmp(tagName, "arrangerParts")) {
			parts.readFromFile(reader);
		}
		else if (!strcmp(tagName, "automation")) {
			reader.match('[');
			while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "param")) {
					int32_t id = -1;
					reader.match('{');
					while (*(tagName = reader.readNextTagOrAttributeName())) {
						if (!strcmp(tagName, "id")) {
							id = reader.readTagOrAttributeValueInt();
						}
						else if (!strcmp(tagName, "nodes") && id >= 0 && id < 256) {
							if (automation == nullptr) {
								numAutomation = 256; // Trimmed to the song's params once they're known
								automation =
								    static_cast<LazyParamNodeVector*>(GeneralMemoryAllocator::get().allocLowSpeed(
								        sizeof(LazyParamNodeVector) * numAutomation));
								if (automation == nullptr) {
									numAutomation = 0;
								}
								for (int32_t p = 0; p < numAutomation; p++) {
									new (&automation[p]) LazyParamNodeVector();
								}
							}
							if (id < numAutomation) {
								LazyParamNodeVector& nodes = automation[id];
								readHexValue(reader, 17, [&](char const* chars) {
									int32_t pos = hexToIntFixedLength(chars, 8);
									int32_t i = nodes.insertAtKey(pos, true);
									if (ParamNode* node = (i >= 0) ? nodes.getElement(i) : nullptr) {
										node->value = static_cast<int32_t>(hexToIntFixedLength(&chars[8], 8));
										node->interpolated = chars[16] == '1';
									}
								});
							}
						}
						reader.exitTag(tagName);
					}
					reader.match('}');
					reader.exitTag("param", true);
				}
				else {
					reader.exitTag(tagName);
				}
			}
			reader.exitTag("automation");
			reader.match(']');
		}
		else {
			reader.exitTag(tagName);
		}
	}
	reader.exitTag("arrangementVersion", true);
	present = true;
}

void ArrangementVersion::resolveAfterLoading(Song* song) {
	if (!present) {
		return;
	}
	int32_t numOutputs = song->getNumOutputs();
	int32_t kept = 0;
	for (int32_t i = 0; i < numInstances; i++) {
		Instance entry = instances[i];
		auto outputIndex = static_cast<int32_t>(reinterpret_cast<intptr_t>(entry.output));
		auto clipCode = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry.clip));
		if (outputIndex < 0 || outputIndex >= numOutputs) {
			continue;
		}
		entry.output = song->getOutputFromIndex(outputIndex);
		if (clipCode == 0xFFFFFFFF) {
			entry.clip = nullptr;
		}
		else {
			uint32_t index = clipCode & ~(1u << 31);
			ClipArray* clips = (clipCode >> 31) ? &song->arrangementOnlyClips : &song->sessionClips;
			if (index >= static_cast<uint32_t>(clips->getNumElements())) {
				continue;
			}
			entry.clip = clips->getClipAtIndex(index);
			if (entry.clip->output != entry.output) {
				continue;
			}
			entry.clip->gotInstanceYet = true; // A white clip only this version uses mustn't be deleted as unused
		}
		instances[kept++] = makeInstance(entry.output, entry.clip, entry.pos, entry.length);
	}
	numInstances = kept;

	// The song's params are known now: keep one node list per param
	UnpatchedParamSet* params = songParams(song);
	int32_t numParams = (params != nullptr) ? params->getNumParams() : 0;
	if (automation == nullptr && numParams > 0) {
		automation = static_cast<LazyParamNodeVector*>(
		    GeneralMemoryAllocator::get().allocLowSpeed(sizeof(LazyParamNodeVector) * numParams));
		if (automation != nullptr) {
			for (int32_t p = 0; p < numParams; p++) {
				new (&automation[p]) LazyParamNodeVector();
			}
			numAutomation = numParams;
		}
	}
	else if (numAutomation > numParams) {
		for (int32_t p = numParams; p < numAutomation; p++) {
			automation[p].~LazyParamNodeVector();
		}
		numAutomation = numParams;
	}
}

Error ConsequenceArrangementSwap::revert(TimeType time, ModelStack* modelStack) {
	Song* song = modelStack->song;
	return song->arrangementVersion.swapWith(song) ? Error::NONE : Error::INSUFFICIENT_RAM;
}
