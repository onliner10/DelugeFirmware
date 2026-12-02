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
#include "gui/colour/rgb.h"
#include "model/overlay.h"
#include <cstddef>
#include <cstdint>

class InstrumentClip;
class NoteRow;
class Output;
class Song;
class TimelineView;

/// Rendering and live chord tracking for Track/Clip Overlays (ghost notes in InstrumentClipView and real-time chord
/// highlighting in KeyboardScreen).
namespace ClipOverlay {

/// Effective overlay target for `editedClip` (per-track override or Song::overlayGuide), or empty if off/ineligible.
deluge::overlay::OverlayTarget effectiveTarget(InstrumentClip const& editedClip, Song const& song);

/// Resolves the concrete InstrumentClip to overlay onto `editedClip`, respecting Pin Clip and Follow Track priority
/// (active/playing clip first, then last active clip on the track, then same-section fallback).
InstrumentClip* resolveClip(InstrumentClip& editedClip, Song& song);

/// Precomputed per-frame state for rendering overlay ghost notes in InstrumentClipView::performActualRender().
class RenderContext {
public:
	RenderContext(InstrumentClip& editedClip, Song& song, TimelineView* view, int32_t renderWidth, int32_t xScroll,
	              uint32_t xZoom);

	[[nodiscard]] bool active() const { return overlayClip_ != nullptr; }

	/// Renders overlay ghost notes for display row `yNote` onto empty squares (`!occupancyMask[x]`).
	void renderRow(int32_t yNote, TimelineView* view, RGB* image, uint8_t* occupancyMask, int32_t renderWidth,
	               int32_t xScroll, uint32_t xZoom) const;

private:
	InstrumentClip* overlayClip_ = nullptr;
	deluge::overlay::OverlayMode mode_ = deluge::overlay::OverlayMode::OCTAVES;
	int16_t lowestNoteAtSquare_[kDisplayWidth]{};
};

/// Computes currently sounding (or virtual-playhead) overlay chord notes for KeyboardScreen highlighting.
/// Sets `outOverlayActive` to true whenever `editedClip` has an active resolved overlay clip (even during rests).
deluge::overlay::OverlayChordState computeChordState(InstrumentClip& editedClip, Song& song, bool& outOverlayActive);

/// Whether `row` has a note active at loop-relative position `rowPos` within `rowLen`.
bool noteRowCoversPos(NoteRow& row, int32_t rowPos, int32_t rowLen);

/// Refreshes whichever view (InstrumentClipView / KeyboardScreen) is currently showing overlays.
void refreshViews();

/// Quick action (Shift + Clip View / Command Search): toggles overlay on/off if configured, otherwise opens the
/// Overlay menu so the user can pick a source or pin a guide.
void toggleOrOpenMenu();

/// Formats a human-readable track label (showing MIDI/CV channel when unnamed).
void formatOutputLabel(Output* output, char* buf, size_t bufSize);

} // namespace ClipOverlay
