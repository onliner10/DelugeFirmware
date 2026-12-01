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

#include <algorithm>
#include <cstdint>

namespace deluge::arranger {

struct InstanceSpan {
	int32_t pos;
	int32_t length;
	bool immovable; // e.g., linearly recording clip
};

struct PushRightPlan {
	int32_t newEnd;     // Clamped achievable end for instance `idx`
	int32_t lastPushed; // Last index > idx that moves (== idx if none move)
	int32_t endCursor;  // New end position of `lastPushed` (== newEnd if none move)
	bool clamped;       // True if newEnd < desiredEnd
};

struct PushLeftPlan {
	int32_t newPos;      // Clamped achievable start for instance `idx`
	int32_t firstPushed; // First index < idx that moves (== idx if none move)
	int32_t startCursor; // New start position of `firstPushed` (== newPos if none move)
	bool clamped;        // True if newPos > desiredPos
};

/// Plans extending instance `idx` rightward to `desiredEnd`, pushing subsequent instances right on collision
/// (domino-style, absorbing gaps and stopping at `maxSequenceLength` or an immovable instance).
/// To keep the sorted instance array valid during forward execution, undo and redo, callers must apply moves
/// from `lastPushed` down to `idx + 1` (decrementing `endCursor` by each instance's length) before resizing `idx`.
template <typename GetSpan>
PushRightPlan planPushRight(int32_t idx, int32_t numElements, int32_t desiredEnd, int32_t maxSequenceLength,
                            GetSpan&& getSpan) {
	InstanceSpan target = getSpan(idx);
	int32_t oldEnd = target.pos + target.length;

	int32_t limitIdx = numElements;
	int32_t barrierPos = maxSequenceLength;
	int64_t totalLengthAfter = 0;

	for (int32_t k = idx + 1; k < numElements; k++) {
		InstanceSpan s = getSpan(k);
		if (s.immovable) {
			limitIdx = k;
			barrierPos = s.pos;
			break;
		}
		totalLengthAfter += s.length;
	}

	int64_t maxEnd64 = std::max<int64_t>(oldEnd, static_cast<int64_t>(barrierPos) - totalLengthAfter);
	int32_t maxEnd = static_cast<int32_t>(std::min<int64_t>(maxEnd64, maxSequenceLength));
	int32_t newEnd = std::min(desiredEnd, maxEnd);
	bool clamped = (newEnd < desiredEnd);

	if (newEnd <= oldEnd) {
		return {oldEnd, idx, oldEnd, clamped};
	}

	int32_t cursor = newEnd;
	int32_t lastPushed = idx;
	for (int32_t k = idx + 1; k < limitIdx; k++) {
		InstanceSpan s = getSpan(k);
		if (s.pos >= cursor) {
			break;
		}
		cursor += s.length;
		lastPushed = k;
	}

	return {newEnd, lastPushed, cursor, clamped};
}

/// Plans extending instance `idx` leftward to `desiredPos`, pushing preceding instances left on collision
/// (domino-style, absorbing gaps and stopping at `minSequencePos` or an immovable instance).
/// To keep the sorted instance array valid during forward execution, undo and redo, callers must apply moves
/// from `firstPushed` up to `idx - 1` (incrementing `startCursor` by each instance's length) before resizing `idx`.
template <typename GetSpan>
PushLeftPlan planPushLeft(int32_t idx, int32_t desiredPos, int32_t minSequencePos, GetSpan&& getSpan) {
	InstanceSpan target = getSpan(idx);
	int32_t oldPos = target.pos;

	int32_t barrierIdx = -1;
	int32_t barrierPos = minSequencePos;
	int64_t totalLengthBefore = 0;

	for (int32_t k = idx - 1; k >= 0; k--) {
		InstanceSpan s = getSpan(k);
		if (s.immovable) {
			barrierIdx = k;
			barrierPos = s.pos + s.length;
			break;
		}
		totalLengthBefore += s.length;
	}

	int64_t minPos64 = std::min<int64_t>(oldPos, static_cast<int64_t>(barrierPos) + totalLengthBefore);
	int32_t minPos = static_cast<int32_t>(std::max<int64_t>(minPos64, minSequencePos));
	int32_t newPos = std::max(desiredPos, minPos);
	bool clamped = (newPos > desiredPos);

	if (newPos >= oldPos) {
		return {oldPos, idx, oldPos, clamped};
	}

	int32_t cursor = newPos;
	int32_t firstPushed = idx;
	for (int32_t k = idx - 1; k > barrierIdx; k--) {
		InstanceSpan s = getSpan(k);
		if (s.pos + s.length <= cursor) {
			break;
		}
		cursor -= s.length;
		firstPushed = k;
	}

	return {newPos, firstPushed, cursor, clamped};
}

/// Steps `offset` times through session clips matching `matches(i)` in ascending `(getSection(i), i)` order,
/// with `-1` (empty / white-clip placeholder) sitting between the highest and lowest section clip.
/// `currentIndex` is the index in `0..count-1` of the currently selected clip, or `-1` if empty / not found.
/// Returns the new index in `0..count-1`, or `-1` for empty / white.
template <typename Matches, typename GetSection>
int32_t stepSessionClipBySection(int32_t count, int32_t currentIndex, int32_t offset, Matches&& matches,
                                 GetSection&& getSection) {
	if (offset == 0 || count <= 0) {
		return currentIndex;
	}

	int32_t steps = (offset > 0) ? offset : -offset;
	bool forward = (offset > 0);
	int32_t cur = (currentIndex >= 0 && currentIndex < count && matches(currentIndex)) ? currentIndex : -1;

	for (int32_t step = 0; step < steps; step++) {
		int32_t best = -1;
		uint8_t bestSection = 0;
		bool hasCur = (cur != -1);
		uint8_t curSection = hasCur ? getSection(cur) : 0;

		for (int32_t i = 0; i < count; i++) {
			if (!matches(i)) {
				continue;
			}
			uint8_t sec = getSection(i);

			if (forward) {
				if (hasCur && (sec < curSection || (sec == curSection && i <= cur))) {
					continue;
				}
				if (best == -1 || sec < bestSection || (sec == bestSection && i < best)) {
					best = i;
					bestSection = sec;
				}
			}
			else {
				if (hasCur && (sec > curSection || (sec == curSection && i >= cur))) {
					continue;
				}
				if (best == -1 || sec > bestSection || (sec == bestSection && i > best)) {
					best = i;
					bestSection = sec;
				}
			}
		}

		if (best == -1 && !hasCur) {
			return -1; // No matching session clips exist
		}
		cur = best;
	}

	return cur;
}

/// Returns the index in `0..count-1` of the nearest instance strictly before `pos` satisfying `isSectionClip(i)`,
/// or `-1` if none precedes `pos`. `getPos(i)` must be sorted ascending by position.
template <typename GetPos, typename IsSectionClip>
int32_t findPrecedingSectionClipInstance(int32_t count, int32_t pos, GetPos&& getPos, IsSectionClip&& isSectionClip) {
	int32_t lo = 0;
	int32_t hi = count;
	while (lo < hi) {
		int32_t mid = lo + ((hi - lo) >> 1);
		if (getPos(mid) < pos) {
			lo = mid + 1;
		}
		else {
			hi = mid;
		}
	}
	for (int32_t i = lo - 1; i >= 0; i--) {
		if (isSectionClip(i)) {
			return i;
		}
	}
	return -1;
}

struct UniqueSlicePlan {
	bool valid;             // True if [rangeStart, rangeEnd) overlaps [instancePos, instancePos + instanceLength)
	int32_t sliceStart;     // Clamped start of the unique white slice
	int32_t sliceLength;    // Length of the unique white slice
	int32_t sliceTurn;      // Ticks into clip's loop where the slice starts (0 if loop-aligned)
	bool hasPrefix;         // Original instance keeps [instancePos, sliceStart)
	int32_t prefixLength;   // sliceStart - instancePos
	bool hasSuffix;         // Suffix piece at [sliceStart + sliceLength, instanceEnd)
	int32_t suffixPos;      // sliceStart + sliceLength
	int32_t suffixLength;   // instanceEnd - suffixPos
	bool suffixNeedsCopy;   // True if suffix starts mid-loop or source clip is already white
	int32_t suffixTurn;     // Ticks into clip's loop where the suffix starts
	int32_t extraInstances; // Number of newly inserted ClipInstances (0, 1 or 2)
};

/// Plans slicing [rangeStart, rangeEnd) out of a clip instance [instancePos, instancePos + instanceLength) so only
/// the clamped sub-range becomes a unique white clip. Any prefix keeps the original clip; any suffix keeps the
/// original clip when aligned to loopLength (for section clips), or gets a turned white copy otherwise.
inline UniqueSlicePlan planUniqueSlice(int32_t instancePos, int32_t instanceLength, int32_t loopLength,
                                       bool isArrangementOnlyClip, int32_t rangeStart, int32_t rangeEnd) {
	int32_t instanceEnd = instancePos + instanceLength;
	int32_t sliceStart = std::max(instancePos, rangeStart);
	int32_t sliceEnd = std::min(instanceEnd, rangeEnd);
	if (sliceStart >= sliceEnd) {
		return {};
	}

	int32_t sliceLength = sliceEnd - sliceStart;
	int32_t sliceOffset = sliceStart - instancePos;
	int32_t sliceTurn = (loopLength > 0) ? (sliceOffset % loopLength) : 0;

	bool hasPrefix = (sliceStart > instancePos);
	int32_t prefixLength = hasPrefix ? (sliceStart - instancePos) : 0;

	bool hasSuffix = (sliceEnd < instanceEnd);
	int32_t suffixPos = sliceEnd;
	int32_t suffixLength = hasSuffix ? (instanceEnd - sliceEnd) : 0;
	int32_t suffixOffset = sliceEnd - instancePos;
	int32_t suffixTurn = (hasSuffix && loopLength > 0) ? (suffixOffset % loopLength) : 0;
	bool suffixNeedsCopy = hasSuffix && (suffixTurn != 0 || isArrangementOnlyClip);

	int32_t extraInstances = (hasPrefix ? 1 : 0) + (hasSuffix ? 1 : 0);

	return {
	    .valid = true,
	    .sliceStart = sliceStart,
	    .sliceLength = sliceLength,
	    .sliceTurn = sliceTurn,
	    .hasPrefix = hasPrefix,
	    .prefixLength = prefixLength,
	    .hasSuffix = hasSuffix,
	    .suffixPos = suffixPos,
	    .suffixLength = suffixLength,
	    .suffixNeedsCopy = suffixNeedsCopy,
	    .suffixTurn = suffixTurn,
	    .extraInstances = extraInstances,
	};
}

} // namespace deluge::arranger
