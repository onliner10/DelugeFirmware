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

#include "model/song/arranger_parts.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

namespace {

void copyName(char* dest, std::string_view name) {
	size_t length = std::min(name.size(), static_cast<size_t>(ArrangerPart::kMaxNameLength));
	memcpy(dest, name.data(), length);
	dest[length] = 0;
}

} // namespace

int32_t ArrangerParts::indexAt(int32_t pos) const {
	for (int32_t i = 0; i < num; i++) {
		if (parts[i].start <= pos && pos < parts[i].end) {
			return i;
		}
	}
	return -1;
}

int32_t ArrangerParts::indexOf(int32_t start, int32_t end) const {
	for (int32_t i = 0; i < num; i++) {
		if (parts[i].start == start && parts[i].end == end) {
			return i;
		}
	}
	return -1;
}

int32_t ArrangerParts::add(int32_t start, int32_t end, std::string_view name) {
	if (end <= start) {
		return -1;
	}
	// A part the new one lands inside of is split around it: that needs a free slot too
	int32_t needed = 1;
	for (int32_t i = 0; i < num; i++) {
		if (parts[i].start < start && parts[i].end > end) {
			needed++;
		}
	}
	if (num + needed > kMaxParts) {
		return -1;
	}
	int32_t numBefore = num;
	for (int32_t i = 0; i < numBefore; i++) {
		ArrangerPart& part = parts[i];
		if (part.end <= start || part.start >= end) {
			continue;
		}
		if (part.start < start && part.end > end) {
			ArrangerPart& right = parts[num++];
			right = part;
			right.start = end;
			part.end = start;
		}
		else if (part.start < start) {
			part.end = start;
		}
		else {
			part.start = std::max(part.start, end); // Empty if covered: dropped below
		}
	}
	ArrangerPart& added = parts[num++];
	added.start = start;
	added.end = end;
	copyName(added.name, name);
	sortAndDropEmpty();
	return indexOf(start, end);
}

void ArrangerParts::remove(int32_t i) {
	if (i < 0 || i >= num) {
		return;
	}
	for (int32_t j = i; j < num - 1; j++) {
		parts[j] = parts[j + 1];
	}
	num--;
}

bool ArrangerParts::append(int32_t start, int32_t end, char const* name) {
	if (num >= kMaxParts) {
		return false;
	}
	ArrangerPart& part = parts[num++];
	part.start = start;
	part.end = end;
	copyName(part.name, name);
	return true;
}

void ArrangerParts::rename(int32_t i, std::string_view name) {
	if (i >= 0 && i < num) {
		copyName(parts[i].name, name);
	}
}

void ArrangerParts::insertTime(int32_t pos, int32_t length) {
	for (int32_t i = 0; i < num; i++) {
		if (parts[i].start >= pos) {
			parts[i].start += length;
		}
		if (parts[i].end > pos) {
			parts[i].end += length;
		}
	}
}

void ArrangerParts::cutTime(int32_t pos, int32_t length) {
	auto map = [&](int32_t x) { return (x < pos) ? x : std::max(x - length, pos); };
	for (int32_t i = 0; i < num; i++) {
		parts[i].start = map(parts[i].start);
		parts[i].end = map(parts[i].end);
	}
	sortAndDropEmpty();
}

void ArrangerParts::sortAndDropEmpty() {
	int32_t kept = 0;
	for (int32_t i = 0; i < num; i++) {
		if (parts[i].end > parts[i].start) {
			parts[kept++] = parts[i];
		}
	}
	num = kept;
	std::sort(parts, parts + num, [](ArrangerPart const& a, ArrangerPart const& b) { return a.start < b.start; });
}

void ArrangerParts::makeDefaultName(char* buffer, int32_t bufferSize) const {
	for (int32_t n = 1;; n++) {
		snprintf(buffer, bufferSize, "Part %d", static_cast<int>(n));
		bool taken = false;
		for (int32_t i = 0; i < num && !taken; i++) {
			taken = strcmp(parts[i].name, buffer) == 0;
		}
		if (!taken) {
			return;
		}
	}
}

void ArrangerParts::writeToFile(Serializer& writer) const {
	if (num == 0) {
		return;
	}
	writer.writeArrayStart("arrangerParts");
	for (int32_t i = 0; i < num; i++) {
		writer.writeOpeningTagBeginning("part", true);
		writer.writeAttribute("start", parts[i].start, false);
		writer.writeAttribute("end", parts[i].end, false);
		writer.writeAttribute("name", parts[i].name, false);
		writer.closeTag(true);
	}
	writer.writeArrayEnding("arrangerParts");
}

void ArrangerParts::readFromFile(Deserializer& reader) {
	num = 0;
	char const* tagName;
	reader.match('[');
	while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "part")) {
			ArrangerPart part{};
			part.start = -1;
			part.end = -1;
			reader.match('{');
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "start")) {
					part.start = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "end")) {
					part.end = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "name")) {
					copyName(part.name, reader.readTagOrAttributeValue());
				}
				reader.exitTag(tagName);
			}
			if (part.start >= 0 && part.end > part.start && num < kMaxParts) {
				parts[num++] = part;
			}
			reader.match('}');
			reader.exitTag("part", true);
		}
		else {
			reader.exitTag(tagName);
		}
	}
	reader.exitTag("arrangerParts");
	reader.match(']');
	sortAndDropEmpty();
	// Overlaps can only come from a hand-edited file: keep the earlier part whole
	for (int32_t i = 1; i < num; i++) {
		parts[i].start = std::max(parts[i].start, parts[i - 1].end);
	}
	sortAndDropEmpty();
}

void recordArrangerPartsForUndo(Action* action) {
	if (action == nullptr) {
		return;
	}
	void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceArrangerParts));
	if (memory == nullptr) {
		actionLogger.invalidateLogs(UndoBarrier::LOW_MEMORY); // Earlier steps would no longer match the parts
		return;
	}
	action->addConsequence(new (memory) ConsequenceArrangerParts(currentSong->arrangerParts));
}

Error ConsequenceArrangerParts::revert(TimeType time, ModelStack* modelStack) {
	std::swap(modelStack->song->arrangerParts, saved);
	return Error::NONE;
}
