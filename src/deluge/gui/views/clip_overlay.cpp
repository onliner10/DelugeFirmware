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

#include "gui/views/clip_overlay.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/menus.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/timeline_view.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "util/d_stringbuf.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

namespace ClipOverlay {

namespace {

constexpr int16_t kNoLowestNote = 32767;

// Subtle, uniform ghost colours for Clip View so overlay notes never compete with rainbow primary notes.
// Bass / lowest chord note gets a warm amber-gold tint; upper chord tones get a cool slate-blue tint.
constexpr RGB kChordToneBase{34, 48, 66};
constexpr RGB kBassNoteBase{72, 54, 24};

RGB scaleColour(RGB base, uint8_t intensity) {
	return RGB{
	    static_cast<uint8_t>((static_cast<uint32_t>(base.r) * intensity + 127) / 255),
	    static_cast<uint8_t>((static_cast<uint32_t>(base.g) * intensity + 127) / 255),
	    static_cast<uint8_t>((static_cast<uint32_t>(base.b) * intensity + 127) / 255),
	};
}

int32_t positiveMod(int64_t value, int32_t mod) {
	int64_t rem = value % mod;
	return static_cast<int32_t>(rem < 0 ? rem + mod : rem);
}

bool rowHasNoteInSquare(NoteRow& row, int32_t rowLen, int32_t squareStart, int32_t squareEnd) {
	if (rowLen <= 0 || row.notes.getNumElements() == 0 || squareEnd <= squareStart) {
		return false;
	}
	int32_t startMod = positiveMod(squareStart, rowLen);
	if (noteRowCoversPos(row, startMod, rowLen)) {
		return true;
	}
	// Also check if any note starts inside (squareStart, squareEnd)
	int32_t span = squareEnd - squareStart;
	if (span >= rowLen) {
		return true; // Whole loop fits inside this square and row is non-empty
	}
	int32_t endMod = startMod + span;
	int32_t idx = row.notes.search(startMod, GREATER_OR_EQUAL);
	if (idx < row.notes.getNumElements()) {
		Note* nextNote = row.notes.getElement(idx);
		if (nextNote != nullptr && nextNote->pos < endMod) {
			return true;
		}
	}
	if (endMod > rowLen) {
		Note* firstNote = row.notes.getElement(0);
		if (firstNote != nullptr && firstNote->pos < endMod - rowLen) {
			return true;
		}
	}
	return false;
}

/// Resolves the raw configured target (ignoring overlayEnabled), used for toggling and UI display.
deluge::overlay::OverlayTarget configuredTarget(InstrumentClip const& editedClip, Song const& song) {
	if (editedClip.output == nullptr || !deluge::overlay::isEligibleOutputType(editedClip.output->type)) {
		return {};
	}
	deluge::overlay::OverlayTarget target =
	    !editedClip.output->overlayTarget.empty() ? editedClip.output->overlayTarget : song.overlayGuide;
	if (target.output == nullptr || target.output == editedClip.output
	    || !deluge::overlay::isEligibleOutputType(target.output->type)) {
		return {};
	}
	return target;
}

} // namespace

bool noteRowCoversPos(NoteRow& row, int32_t rowPos, int32_t rowLen) {
	int32_t numNotes = row.notes.getNumElements();
	if (numNotes == 0 || rowLen <= 0 || rowPos < 0 || rowPos >= rowLen) {
		return false;
	}
	int32_t idx = row.notes.search(rowPos + 1, LESS);
	if (idx >= 0) {
		Note* note = row.notes.getElement(idx);
		if (note != nullptr && deluge::overlay::noteIntervalCoversPos(note->pos, note->length, rowPos, rowLen)) {
			return true;
		}
	}
	// Check wrap-around tail from the last note in the loop
	Note* lastNote = row.notes.getLast();
	if (lastNote != nullptr
	    && deluge::overlay::noteIntervalCoversPos(lastNote->pos, lastNote->length, rowPos, rowLen)) {
		return true;
	}
	return false;
}

deluge::overlay::OverlayTarget effectiveTarget(InstrumentClip const& editedClip, Song const& song) {
	if (editedClip.output == nullptr || !editedClip.output->overlayEnabled) {
		return {};
	}
	return configuredTarget(editedClip, song);
}

InstrumentClip* resolveClip(InstrumentClip& editedClip, Song& song) {
	deluge::overlay::OverlayTarget target = effectiveTarget(editedClip, song);
	if (target.output == nullptr) {
		return nullptr;
	}

	// 1. Pinned clip takes absolute precedence (e.g., Full Progression pinned while Sparse Progression plays)
	if (target.clip != nullptr) {
		if (target.clip->type == ClipType::INSTRUMENT && target.clip->output == target.output
		    && target.clip != &editedClip) {
			return static_cast<InstrumentClip*>(target.clip);
		}
		return nullptr;
	}

	// 2. Follow Track: pick the track's currently active / playing clip first so asymmetric clip counts
	//    (e.g. 2 harmony clips + 7 lead sketches across sections) always follow what you're playing against.
	Clip* chosen = nullptr;
	Output* src = target.output;

	if (playbackHandler.isPlaying() && currentPlaybackMode == &arrangement) {
		chosen = src->getActiveClip();
	}
	else {
		// Prefer a session clip currently armed/playing on src
		Clip* active = src->getActiveClip();
		if (active != nullptr && !active->isArrangementOnlyClip()
		    && (active->activeIfNoSolo || active->soloingInSessionMode)) {
			chosen = active;
		}
		else {
			for (int32_t c = 0; c < song.sessionClips.getNumElements(); c++) {
				Clip* candidate = song.sessionClips.getClipAtIndex(c);
				if (candidate->output == src && (candidate->activeIfNoSolo || candidate->soloingInSessionMode)) {
					chosen = candidate;
					break;
				}
			}
		}

		// Next: last active clip on src (stays selected even after pressing Stop or muting)
		if (chosen == nullptr && active != nullptr) {
			chosen = active;
		}

		// Fallback: same section as editedClip, then any clip of src
		if (chosen == nullptr) {
			// getSessionClipWithOutput is non-const on Song, so search sessionClips directly
			for (int32_t c = 0; c < song.sessionClips.getNumElements(); c++) {
				Clip* candidate = song.sessionClips.getClipAtIndex(c);
				if (candidate->output == src && candidate->section == editedClip.section) {
					chosen = candidate;
					break;
				}
			}
		}
		if (chosen == nullptr) {
			for (int32_t c = 0; c < song.sessionClips.getNumElements(); c++) {
				Clip* candidate = song.sessionClips.getClipAtIndex(c);
				if (candidate->output == src) {
					chosen = candidate;
					break;
				}
			}
		}
		if (chosen == nullptr) {
			for (int32_t c = 0; c < song.arrangementOnlyClips.getNumElements(); c++) {
				Clip* candidate = song.arrangementOnlyClips.getClipAtIndex(c);
				if (candidate->output == src) {
					chosen = candidate;
					break;
				}
			}
		}
	}

	if (chosen != nullptr && chosen->type == ClipType::INSTRUMENT && chosen != &editedClip) {
		return static_cast<InstrumentClip*>(chosen);
	}
	return nullptr;
}

RenderContext::RenderContext(InstrumentClip& editedClip, Song& song, TimelineView* view, int32_t renderWidth,
                             int32_t xScroll, uint32_t xZoom) {
	std::fill(std::begin(lowestNoteAtSquare_), std::end(lowestNoteAtSquare_), kNoLowestNote);

	overlayClip_ = resolveClip(editedClip, song);
	if (overlayClip_ == nullptr || editedClip.output == nullptr) {
		return;
	}
	mode_ = editedClip.output->overlayMode;

	int32_t width = std::min<int32_t>(renderWidth, kDisplayWidth);
	int32_t sqStart[kDisplayWidth];
	int32_t sqEnd[kDisplayWidth];
	for (int32_t x = 0; x < width; x++) {
		sqStart[x] = view->getPosFromSquare(x, xScroll, xZoom);
		sqEnd[x] = view->getPosFromSquare(x + 1, xScroll, xZoom);
	}

	// Precompute the lowest active MIDI note at each visible square so bass/root motion gets highlighted
	for (int32_t r = 0; r < overlayClip_->noteRows.getNumElements(); r++) {
		NoteRow* row = overlayClip_->noteRows.getElement(r);
		if (row == nullptr || row->muted || row->notes.getNumElements() == 0) {
			continue;
		}
		int32_t rowLen = row->loopLengthIfIndependent ? row->loopLengthIfIndependent : overlayClip_->loopLength;
		if (rowLen <= 0) {
			continue;
		}
		for (int32_t x = 0; x < width; x++) {
			if (row->y < lowestNoteAtSquare_[x] && rowHasNoteInSquare(*row, rowLen, sqStart[x], sqEnd[x])) {
				lowestNoteAtSquare_[x] = row->y;
			}
		}
	}
}

void RenderContext::renderRow(int32_t yNote, TimelineView* view, RGB* image, uint8_t* occupancyMask,
                              int32_t renderWidth, int32_t xScroll, uint32_t xZoom) const {
	if (overlayClip_ == nullptr || renderWidth <= 0) {
		return;
	}

	int32_t width = std::min<int32_t>(renderWidth, kDisplayWidth);
	int32_t targetPc = deluge::overlay::pitchClass(yNote);

	uint8_t bestIntensity[kDisplayWidth]{};
	bool isBassSquare[kDisplayWidth]{};

	auto accumulateRow = [&](NoteRow* row) {
		if (row == nullptr || row->muted || row->notes.getNumElements() == 0) {
			return;
		}
		int32_t rowLen = row->loopLengthIfIndependent ? row->loopLengthIfIndependent : overlayClip_->loopLength;
		if (rowLen <= 0) {
			return;
		}

		// Render in monochrome white to preserve head/tail/blur/velocity shading, then tint to ghost palette
		RGB rowImage[kDisplayWidth + kSideBarWidth];
		uint8_t rowMask[kDisplayWidth + kSideBarWidth];
		row->renderRow(view, RGB::monochrome(255), RGB::monochrome(104), RGB::monochrome(168), rowImage, rowMask, true,
		               static_cast<uint32_t>(rowLen), true, width, xScroll, xZoom, 0, width, true, false);

		for (int32_t x = 0; x < width; x++) {
			if (rowMask[x] == 0 || occupancyMask[x] != 0) {
				continue;
			}
			uint8_t intensity = std::max<uint8_t>(rowImage[x].r, 72);
			int16_t lowest = lowestNoteAtSquare_[x];
			bool squareIsBass = false;
			if (lowest != kNoLowestNote) {
				squareIsBass = (mode_ == deluge::overlay::OverlayMode::EXACT)
				                   ? (row->y == lowest)
				                   : (deluge::overlay::pitchClass(row->y) == deluge::overlay::pitchClass(lowest));
			}

			if (squareIsBass && !isBassSquare[x]) {
				isBassSquare[x] = true;
				bestIntensity[x] = intensity;
			}
			else if (squareIsBass == isBassSquare[x] && intensity > bestIntensity[x]) {
				bestIntensity[x] = intensity;
			}
		}
	};

	if (mode_ == deluge::overlay::OverlayMode::EXACT) {
		accumulateRow(overlayClip_->getNoteRowForYNote(yNote));
	}
	else {
		for (int32_t r = 0; r < overlayClip_->noteRows.getNumElements(); r++) {
			NoteRow* row = overlayClip_->noteRows.getElement(r);
			if (row != nullptr && deluge::overlay::pitchClass(row->y) == targetPc) {
				accumulateRow(row);
			}
		}
	}

	for (int32_t x = 0; x < width; x++) {
		if (bestIntensity[x] > 0 && occupancyMask[x] == 0) {
			RGB base = isBassSquare[x] ? kBassNoteBase : kChordToneBase;
			image[x] = scaleColour(base, bestIntensity[x]);
			occupancyMask[x] = 32;
		}
	}
}

deluge::overlay::OverlayChordState computeChordState(InstrumentClip& editedClip, Song& song, bool& outOverlayActive) {
	deluge::overlay::OverlayChordState state{};
	InstrumentClip* overlayClip = resolveClip(editedClip, song);
	outOverlayActive = (overlayClip != nullptr);
	if (overlayClip == nullptr) {
		return state;
	}

	bool transportRunning = playbackHandler.isEitherClockActive();
	bool overlayPlayingLive = transportRunning && song.isClipActive(overlayClip) && !overlayClip->isPendingOverdub;

	if (overlayPlayingLive) {
		for (int32_t r = 0; r < overlayClip->noteRows.getNumElements(); r++) {
			NoteRow* row = overlayClip->noteRows.getElement(r);
			if (row != nullptr && !row->muted && row->sequenced) {
				state.addNote(row->y);
			}
		}
		return state;
	}

	// Muted Silent Chord Guide, inactive pinned clip (e.g. Full Progression while Sparse plays), or stopped transport:
	// evaluate note intervals against a virtual playhead position synced to the active transport.
	int64_t virtualPos = 0;
	if (transportRunning) {
		if (song.isClipActive(&editedClip)) {
			virtualPos = editedClip.getActualCurrentPosAsIfPlayingInForwardDirection();
		}
		else {
			virtualPos = playbackHandler.lastSwungTickActioned;
		}
	}
	else {
		virtualPos = (overlayClip->lastProcessedPos >= 0) ? overlayClip->lastProcessedPos : 0;
	}

	for (int32_t r = 0; r < overlayClip->noteRows.getNumElements(); r++) {
		NoteRow* row = overlayClip->noteRows.getElement(r);
		if (row == nullptr || row->muted || row->notes.getNumElements() == 0) {
			continue;
		}
		int32_t rowLen = row->loopLengthIfIndependent ? row->loopLengthIfIndependent : overlayClip->loopLength;
		if (rowLen <= 0) {
			continue;
		}
		int32_t rowPos = positiveMod(virtualPos, rowLen);
		if (noteRowCoversPos(*row, rowPos, rowLen)) {
			state.addNote(row->y);
		}
	}

	return state;
}

void formatOutputLabel(Output* output, char* buf, size_t bufSize) {
	if (!output->name.isEmpty()) {
		snprintf(buf, bufSize, "%s", output->name.get());
		return;
	}
	char chBuf[12];
	char const* disp = view.getOutputDisplayName(output, chBuf, "");
	if ((output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) && disp[0] != '\0') {
		snprintf(buf, bufSize, "%s %s", outputTypeToString(output->type), disp);
	}
	else {
		snprintf(buf, bufSize, "%s", outputTypeToString(output->type));
	}
}

void refreshViews() {
	RootUI* root = getRootUI();
	if (root == &instrumentClipView) {
		uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	}
	else if (root == &keyboardScreen) {
		keyboardScreen.updateOverlayChordState(false);
		uiNeedsRendering(&keyboardScreen, 0xFFFFFFFF, 0);
	}
	if (display->haveOLED() && getCurrentUI() == root) {
		renderUIsForOled();
	}
}

void toggleOrOpenMenu() {
	auto maybeClip = currentInstrumentClip();
	if (!maybeClip || !deluge::overlay::isEligibleOutputType(currentOutputType())) {
		return;
	}
	InstrumentClip* clip = &*maybeClip;
	deluge::overlay::OverlayTarget target = configuredTarget(*clip, *currentSong);

	if (target.empty()) {
		// Nothing configured yet: jump straight into the Overlay menu so the user can pick a source or pin a guide.
		if (soundEditor.setup(clip, &overlayMenu)) {
			openUI(&soundEditor);
		}
		return;
	}

	clip->output->overlayEnabled = !clip->output->overlayEnabled;
	refreshViews();

	if (!clip->output->overlayEnabled) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_OVERLAY_OFF_POPUP));
	}
	else if (display->haveOLED()) {
		char labelBuf[28];
		formatOutputLabel(target.output, labelBuf, sizeof(labelBuf));
		DEF_STACK_STRING_BUF(buf, 40);
		buf.append("Overlay: ");
		buf.append(labelBuf);
		display->displayPopup(buf.c_str());
	}
	else {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_OVERLAY));
	}
}

} // namespace ClipOverlay
