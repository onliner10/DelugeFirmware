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

#include "gui/colour/rgb.h"
#include <array>
#include <cstdint>

namespace deluge::gui::colours {

constexpr int32_t kHueCircle = 192;
constexpr int32_t kNumSectionPaletteEntries = 24;

// Section hue palette (0..191 on RGB::fromHue's cosine wheel).
// - 0..7: 8 maximally separated full-saturation hues (ordered for high contrast between adjacent sections).
// - 8..11: 4 intermediate full-saturation hues filling the gaps.
// - 12..15: hues for pastel variants.
// - 16..23: hues for tail-dimmed variants.
constexpr std::array<int16_t, kNumSectionPaletteEntries> kSectionHues = {
    96,  // 0: cyan
    168, // 1: pink / magenta
    28,  // 2: yellow / gold
    64,  // 3: green
    128, // 4: blue
    0,   // 5: red
    146, // 6: purple / violet
    14,  // 7: orange
    80,  // 8: turquoise
    112, // 9: sky blue
    46,  // 10: lime
    180, // 11: rose / crimson
    96,  // 12: pastel cyan
    168, // 13: pastel pink
    28,  // 14: pastel yellow
    64,  // 15: pastel green
    96,  // 16: tail cyan
    168, // 17: tail pink
    28,  // 18: tail yellow
    64,  // 19: tail green
    128, // 20: tail blue
    0,   // 21: tail red
    146, // 22: tail purple
    14,  // 23: tail orange
};

constexpr int32_t wrapHue(int32_t hue) {
	return ((hue % kHueCircle) + kHueCircle) % kHueCircle;
}

// Narrow bipolar hue band anchored on a section's hue for Clip View / Song Rows / Keyboard View.
// - Root note (semitone 0) gets the exact section hue (+ optional user Shift+Up/Down offset).
// - Semitones 1..6 drift negatively (-1..-6); semitones 7..11 drift positively (+5..+1).
// - Max deviation from the section hue is +/-6 (11.25 deg), keeping even steep secondary hues
//   (cyan, yellow, pink) unmistakably inside their section's colour family while preserving a
//   unique hue per semitone and clear separation across root/3rd/5th triads (0 / -4 / +5).
constexpr int32_t sectionNoteHue(int32_t sectionHue, int32_t yNote, int32_t rootNote, int32_t sectionColourOffset = 0) {
	int32_t semitone = ((yNote - rootNote) % 12 + 12) % 12;
	int32_t signedSemitone = (semitone <= 6) ? semitone : (semitone - 12);
	int32_t baseHue = sectionHue + (sectionColourOffset * -8 / 3);
	return wrapHue(baseHue - signedSemitone);
}

// Hue for an AudioClip anchored on its section hue (+ optional user offset).
constexpr int32_t sectionClipHue(int32_t sectionHue, int32_t sectionColourOffset = 0) {
	return wrapHue(sectionHue + (sectionColourOffset * -8 / 3));
}

// Arranger clip body colour: keeps the section's hue saturated instead of washing it out
// through forBlur().dim(3) (which retains only ~5/32 saturation and collapses hues toward grey).
constexpr RGB arrangerClipBodyColour(RGB colour) {
	return colour.dim(4);
}

// Deterministic high-contrast hue offset step for new Kit NoteRows.
// 31 is coprime to 72 (~83 hue units / 155 deg per step), spacing the first 7 rows
// by at least 10 steps (~27 hue units) from every other row.
constexpr int8_t kitNoteRowColourOffset(int32_t rowIndex) {
	return static_cast<int8_t>(((rowIndex * 31) % 72 + 72) % 72);
}

} // namespace deluge::gui::colours
