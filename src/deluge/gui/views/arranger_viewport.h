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

namespace deluge::gui::arranger_viewport {

struct ScrollResult {
	int32_t scroll;
	bool changed;
	bool animate; // false: instant anchor so on-screen clips stay glued; true: smooth slide to reveal result
};

enum class TimeEditKind { CUT, INSERT, CLEAR };

struct PixelSpan {
	int32_t x0;
	int32_t x1; // inclusive
};

/// Clamps pos to the legal arranger scroll range and rounds down to a whole column boundary.
[[nodiscard]] constexpr int32_t alignToZoom(int32_t pos, int32_t xZoom, int32_t maxSequenceLength,
                                            int32_t displayWidth) {
	if (xZoom <= 0) {
		return 0;
	}
	int32_t screenWidth = xZoom * displayWidth;
	int32_t maxScroll = std::max<int32_t>(maxSequenceLength - screenWidth, 0);
	int32_t clamped = std::clamp(pos, int32_t{0}, maxScroll);
	return (clamped / xZoom) * xZoom;
}

/// Computes the next xScroll for a manual horizontal encoder turn.
/// Unlike a naive upper clamp, turning the encoder while stranded past the shortened song end never teleports
/// the screen backwards: turning right stays put, and turning left steps smoothly by scrollAmount.
[[nodiscard]] constexpr int32_t computeManualScroll(int32_t currentScroll, int32_t direction, int32_t xZoom,
                                                    int32_t songMaxLength, bool draggingClipInstance,
                                                    int32_t maxSequenceLength, int32_t displayWidth) {
	if (xZoom <= 0) {
		return currentScroll;
	}
	int64_t scrollAmount = static_cast<int64_t>(direction) * xZoom;
	if (!draggingClipInstance && currentScroll >= 0) {
		scrollAmount = std::max<int64_t>(scrollAmount, -static_cast<int64_t>(currentScroll));
	}

	int32_t screenWidth = xZoom * displayWidth;
	int32_t maxLegal = std::max<int32_t>(maxSequenceLength - screenWidth, 0);
	int64_t rawMaxScroll = std::clamp<int64_t>(static_cast<int64_t>(songMaxLength) - 1 + xZoom, 0, maxLegal);
	int32_t maxScrollAligned = static_cast<int32_t>((rawMaxScroll / xZoom) * xZoom);

	int64_t nextScroll = static_cast<int64_t>(currentScroll) + scrollAmount;
	if (!draggingClipInstance && nextScroll < 0) {
		nextScroll = 0;
	}

	if (direction > 0) {
		int32_t upperBound = std::max(currentScroll, maxScrollAligned);
		if (nextScroll > upperBound) {
			nextScroll = upperBound;
		}
	}
	return static_cast<int32_t>(nextScroll);
}

/// Computes how xScroll should adjust after cutting, inserting, or clearing [start, end).
/// - Edits completely before the viewport anchor xScroll instantaneously so the visible music does not jump.
/// - Cuts straddling the left edge smoothly reveal the splice point.
/// - Cuts that leave the entire viewport in empty void past the song end smoothly pull back to show song-end context.
/// - Rightward nudges that push the selection's start past the right edge step forward to keep it on screen.
[[nodiscard]] constexpr ScrollResult computeScrollAfterTimeEdit(TimeEditKind edit, int32_t start, int32_t end,
                                                                int32_t oldScroll, int32_t xZoom, int32_t newSongEnd,
                                                                int32_t maxSequenceLength, int32_t displayWidth,
                                                                bool isNudge = false) {
	if (edit == TimeEditKind::CLEAR || xZoom <= 0 || end <= start) {
		return {oldScroll, false, false};
	}

	int32_t length = end - start;
	int32_t screenWidth = xZoom * displayWidth;
	int32_t screenEnd = oldScroll + screenWidth;

	if (edit == TimeEditKind::CUT) {
		if (start >= screenEnd) {
			return {oldScroll, false, false};
		}
		if (end <= oldScroll) {
			int32_t target = alignToZoom(oldScroll - length, xZoom, maxSequenceLength, displayWidth);
			return {target, target != oldScroll, false};
		}
		if (start < oldScroll) {
			int32_t target = alignToZoom(start, xZoom, maxSequenceLength, displayWidth);
			if (newSongEnd <= target && target > 0) {
				target = alignToZoom(newSongEnd - screenWidth / 2, xZoom, maxSequenceLength, displayWidth);
			}
			return {target, target != oldScroll, true};
		}
		// Cut started on screen: stay put unless the whole screen just turned into empty void past the song end.
		if (newSongEnd <= oldScroll && oldScroll > 0) {
			int32_t target = alignToZoom(newSongEnd - screenWidth / 2, xZoom, maxSequenceLength, displayWidth);
			return {target, target != oldScroll, true};
		}
		return {oldScroll, false, false};
	}

	// TimeEditKind::INSERT
	if (start >= screenEnd) {
		return {oldScroll, false, false};
	}
	if (start < oldScroll) {
		if (end <= oldScroll || isNudge) {
			int32_t target = alignToZoom(oldScroll + length, xZoom, maxSequenceLength, displayWidth);
			return {target, target != oldScroll, false};
		}
		// Selection straddled the left edge during Insert gap: reveal the newly opened gap.
		int32_t target = alignToZoom(start, xZoom, maxSequenceLength, displayWidth);
		return {target, target != oldScroll, true};
	}
	// Insert started on screen: only follow if a nudge pushed the selection's start past the right edge.
	if (isNudge && start + length >= screenEnd) {
		int32_t target = alignToZoom(oldScroll + length, xZoom, maxSequenceLength, displayWidth);
		return {target, target != oldScroll, false};
	}
	return {oldScroll, false, false};
}

/// Computes how xScroll should adjust after moving, copying, or duplicating [oldStart, oldEnd) to [newStart, newEnd).
/// Stays completely still when the destination is already clearly visible on screen, and smoothly reveals it when
/// the result landed off-screen (e.g. "Move here" moving forward, or "Duplicate" off the right edge).
[[nodiscard]] constexpr ScrollResult computeScrollAfterBlockMove(int32_t oldStart, int32_t oldEnd, int32_t newStart,
                                                                 int32_t newEnd, bool copy, int32_t oldScroll,
                                                                 int32_t xZoom, int32_t maxSequenceLength,
                                                                 int32_t displayWidth) {
	(void)oldStart;
	if (xZoom <= 0 || newEnd <= newStart) {
		return {oldScroll, false, false};
	}

	int32_t length = newEnd - newStart;
	int32_t screenWidth = xZoom * displayWidth;
	int32_t screenEnd = oldScroll + screenWidth;

	// Landed completely off-screen to the left (e.g. "Move here" moving a selection forward).
	if (newEnd <= oldScroll) {
		int32_t target = alignToZoom(newStart, xZoom, maxSequenceLength, displayWidth);
		return {target, target != oldScroll, true};
	}

	// Landed completely off-screen to the right, or a Duplicate barely peeking at the right edge.
	bool isDuplicate = copy && newStart == oldEnd;
	bool offRight = newStart >= screenEnd;
	bool barelyPeekingDuplicate = isDuplicate && newEnd > screenEnd && (screenEnd - newStart) < 2 * xZoom;
	if (offRight || barelyPeekingDuplicate) {
		int32_t rawTarget = (length < screenWidth) ? std::min(newStart, newEnd - screenWidth) : newStart;
		int32_t target = alignToZoom(rawTarget, xZoom, maxSequenceLength, displayWidth);
		return {target, target != oldScroll, true};
	}

	return {oldScroll, false, false};
}

/// Maps [start, end) within [0, totalSpan] onto inclusive pixel coordinates [mapLeft, mapRight].
[[nodiscard]] constexpr PixelSpan mapRangeToPixels(int32_t start, int32_t end, int32_t totalSpan, int32_t mapLeft,
                                                   int32_t mapRight, int32_t minWidth = 1) {
	int32_t width = mapRight - mapLeft;
	if (totalSpan <= 0 || width <= 0) {
		return {mapLeft, mapLeft};
	}
	int32_t clampedStart = std::clamp(start, int32_t{0}, totalSpan);
	int32_t clampedEnd = std::clamp(end, clampedStart, totalSpan);
	int32_t x0 = mapLeft + static_cast<int32_t>((static_cast<int64_t>(clampedStart) * width) / totalSpan);
	int32_t x1 = mapLeft + static_cast<int32_t>((static_cast<int64_t>(clampedEnd) * width) / totalSpan);
	if (x1 - x0 + 1 < minWidth) {
		x1 = std::min(mapRight, x0 + minWidth - 1);
		x0 = std::max(mapLeft, x1 - minWidth + 1);
	}
	return {x0, x1};
}

} // namespace deluge::gui::arranger_viewport
