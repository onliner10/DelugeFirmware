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

// Parts: named stretches of the arrangement ("Intro", "Verse", "Chorus"...), stored in the song.
//
//   Learn + press Select    names the selected time as a part (or renames the part it is; an empty name deletes it)
//   Learn + turn Select     selects the next / previous part, scrolling to it
//   Learn held              shows the parts on the empty pads, each in its own colour
//
// Arrangement versions A and B:
//
//   Learn + Song            the first time, keeps the arrangement as it is as A and carries on as B; after that,
//                           switches between A and B (also while playing: the other version picks up where it is)
//   Learn + Shift + Song    deletes the version not being worked on
//
// A version is where every clip instance is, the parts and the song-level automation. The clips are shared: editing a
// clip's content shows in both. A switch is an undo step; deleting the other version can't be undone and clears the
// undo history.
//
// A selected part is an ordinary time selection, so it can be cut, moved, copied and looped like one. Parts follow
// every time edit: cutting time shortens or removes them, inserting time inside one makes it longer, and moving or
// copying time takes the parts in it along (a copy of a part is a part with the same name).

#include "definitions_cxx.hpp"
#include "gui/combos/gesture_list.h"
#include "gui/context_menu/arranger_time_menu.h"
#include "gui/ui/rename/rename_arranger_part_ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include <algorithm>
#include <cstdio>
#include <new>

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

// Learn + turn Select: steps through the parts. Returns whether it took the turn.
bool ArrangerView::partsSelectEncoder(int8_t offset) {
	if (currentUIMode != UI_MODE_MIDI_LEARN
	    || !deluge::gui::combos::kTurnSelect.is(deluge::gui::combos::gesture::arranger::SelectPart)
	    || getCurrentUI() != this || offset == 0) {
		return false;
	}
	timeSelectionGesture.used = true; // Learn's release mustn't end the selection this makes
	stepPart(offset);
	return true;
}

// Selects the next / previous part (offset > 0 / < 0) and scrolls to it
void ArrangerView::stepPart(int32_t offset) {
	ArrangerParts const& parts = currentSong->arrangerParts;
	if (parts.size() == 0) {
		display->displayPopup(display->haveOLED() ? "No parts yet: name a selection first" : "NONE");
		return;
	}

	int32_t target;
	int32_t current = timeSelectionActive ? parts.indexOf(timeSelectionStart, timeSelectionEnd) : -1;
	if (current >= 0) {
		target = std::clamp<int32_t>(current + offset, 0, parts.size() - 1);
	}
	else {
		// From the selection, or the screen's left edge: the next part starting after the selection's start (or at
		// or after the screen's edge), or the last one starting before it
		int32_t pos = timeSelectionActive ? timeSelectionStart : currentSong->xScroll[NAVIGATION_ARRANGEMENT];
		target = -1;
		if (offset > 0) {
			int32_t from = timeSelectionActive ? pos + 1 : pos;
			for (int32_t i = 0; i < parts.size() && target < 0; i++) {
				if (parts[i].start >= from) {
					target = i;
				}
			}
		}
		else {
			for (int32_t i = parts.size() - 1; i >= 0 && target < 0; i--) {
				if (parts[i].start < pos) {
					target = i;
				}
			}
		}
		if (target < 0) {
			target = (offset > 0) ? parts.size() - 1 : 0;
		}
	}
	selectPart(target);
}

void ArrangerView::selectPart(int32_t i) {
	ArrangerParts const& parts = currentSong->arrangerParts;
	if (i < 0 || i >= parts.size()) {
		return;
	}
	timeSelectionStart = parts[i].start;
	timeSelectionEnd = parts[i].end;
	timeSelectionActive = true;
	timeSelectionSong = currentSong;
	timeSelectionGesture.hasAnchor = false;
	if (arrangement.hasLoop()) {
		arrangement.setLoop(timeSelectionStart, timeSelectionEnd); // The loop follows the selection
	}

	// Bring its start on screen, a screen's worth left of it if it's off to the right
	int32_t xScroll = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	int32_t screenWidth = currentSong->xZoom[NAVIGATION_ARRANGEMENT] * kDisplayWidth;
	if (timeSelectionStart < xScroll || timeSelectionStart >= xScroll + screenWidth) {
		int32_t squareWidth = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
		int32_t newScroll = timeSelectionStart / squareWidth * squareWidth;
		initiateXScroll(newScroll);
	}

	markSelectionNewest();
	if (display->haveOLED()) {
		renderDisplay();
	}
	else {
		display->displayPopup(parts[i].name);
	}
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

// Learn + press Select: remembered, and the name editor opens once Learn is let go (it's MIDI learn mode until then)
bool ArrangerView::partsSelectButton() {
	// Learn + Select reaches here as gesture::arranger::NamePart (handleButton)
	if (currentUIMode != UI_MODE_MIDI_LEARN || !held(deluge::gui::combos::route::Learn) || getCurrentUI() != this) {
		return false;
	}
	timeSelectionGesture.used = true;
	if (!timeSelectionActive) {
		display->displayPopup(display->haveOLED() ? "Select time first (Learn + pads)" : "SEL");
		return true;
	}
	pendingPartName = true;
	return true;
}

void ArrangerView::openPartNameEditor() {
	pendingPartName = false;
	if (!timeSelectionActive || getCurrentUI() != this) {
		return;
	}
	renameArrangerPartUI.start = timeSelectionStart;
	renameArrangerPartUI.end = timeSelectionEnd;
	openUI(&renameArrangerPartUI);
}

// While Learn is held, the empty pads of each part's columns light in the part's colour
void ArrangerView::renderParts(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth]) {
	ArrangerParts const& parts = currentSong->arrangerParts;
	if (parts.size() == 0 || currentUIMode != UI_MODE_MIDI_LEARN) {
		return;
	}
	RGB colour[kDisplayWidth];
	bool inPart[kDisplayWidth];
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		int32_t i = parts.indexAt(getPosFromSquare(x));
		if (i < 0) {
			i = parts.indexAt(getPosFromSquare(x + 1) - 1); // A part starting inside the column
		}
		inPart[x] = i >= 0;
		if (inPart[x]) {
			// Neighbouring parts get far-apart hues
			colour[x] = RGB::fromHue(i * 72 + 8).dim(3);
		}
	}
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (!(whichRows & (1 << yDisplay))) {
			continue;
		}
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			if (inPart[x] && image[yDisplay][x] == deluge::gui::colours::black) {
				image[yDisplay][x] = colour[x];
			}
		}
	}
}

int32_t ArrangerView::selectedPartIndex() const {
	if (!timeSelectionActive) {
		return -1;
	}
	return currentSong->arrangerParts.indexOf(timeSelectionStart, timeSelectionEnd);
}

// The name of the part the selection is, or nullptr
char const* ArrangerView::selectedPartName() {
	int32_t i = selectedPartIndex();
	return (i >= 0) ? currentSong->arrangerParts[i].name : nullptr;
}

// Parts follow a move or copy of the selected time like clip instances do: each piece of a part goes where its time
// goes, and pieces of one part that end up next to each other join up again. Without apply, only checks they fit.
bool ArrangerView::remapParts(TimePiece const* pieces, int32_t numPieces, bool apply, Action* action) {
	ArrangerParts const& parts = currentSong->arrangerParts;
	if (parts.size() == 0) {
		return true;
	}
	ArrangerParts result;
	for (int32_t p = 0; p < parts.size(); p++) {
		ArrangerPart const& part = parts[p];
		int32_t lastEnd = -1;
		for (int32_t k = 0; k < numPieces; k++) {
			int32_t from = std::max(part.start, pieces[k].srcStart);
			int32_t to = std::min(part.end, pieces[k].srcEnd);
			if (from >= to) {
				continue;
			}
			int32_t destStart = pieces[k].destStart + (from - pieces[k].srcStart);
			int32_t destEnd = destStart + (to - from);
			// Pieces come in the order they end up in, so a piece starting where the last one ended joins it
			if (destStart == lastEnd && result.size() > 0) {
				int32_t last = result.size() - 1;
				char name[ArrangerPart::kMaxNameLength + 1];
				int32_t lastStart = result[last].start;
				std::copy(result[last].name, result[last].name + sizeof(name), name);
				result.remove(last);
				result.append(lastStart, destEnd, name);
			}
			else if (!result.append(destStart, destEnd, part.name)) {
				if (!apply) {
					display->displayPopup(display->haveOLED() ? "Too many parts" : "FULL");
				}
				return false;
			}
			lastEnd = destEnd;
		}
	}
	if (apply) {
		recordArrangerPartsForUndo(action);
		result.normalise();
		currentSong->arrangerParts = result;
	}
	return true;
}

// Learn + Song: switch arrangement versions (Shift: delete the other one). Returns whether it took the press.
bool ArrangerView::versionSongButton(deluge::gui::combos::ButtonInput const& in) {
	if (currentUIMode != UI_MODE_MIDI_LEARN || !in.is(deluge::gui::combos::gesture::arranger::SwitchVersion)
	    || getCurrentUI() != this) {
		return false;
	}
	timeSelectionGesture.used = true;
	if (in.is(deluge::gui::combos::gesture::arranger::DeleteVersion)) {
		deleteOtherVersion();
	}
	else {
		deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::SwitchVersion);
		switchVersion();
	}
	return true;
}

void ArrangerView::deleteOtherVersion() {
	ArrangementVersion const& version = currentSong->arrangementVersion;
	bool oled = display->haveOLED();
	if (!version.exists()) {
		display->displayPopup(oled ? "No other version" : "NONE");
		return;
	}
	if (currentUIMode == UI_MODE_MIDI_LEARN) {
		view.endMIDILearn();
	}
	deluge::gui::context_menu::arrangerConfirmMenu.open(
	    deluge::gui::context_menu::ArrangerConfirmMenu::Action::DELETE_VERSION);
}

void ArrangerView::confirmDeleteOtherVersion() {
	ArrangementVersion& version = currentSong->arrangementVersion;
	bool oled = display->haveOLED();
	if (!version.exists()) {
		display->displayPopup(oled ? "No other version" : "NONE");
		return;
	}
	char other = (version.liveLetter() == 'A') ? 'B' : 'A';
	version.forget(currentSong);
	char buffer[32];
	snprintf(buffer, sizeof(buffer), oled ? "Version %c deleted" : "DEL %c", other);
	display->displayPopup(buffer);
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
}

// The first time, keeps the arrangement as A and carries on as B; after that, switches between them
void ArrangerView::switchVersion() {
	ArrangementVersion& version = currentSong->arrangementVersion;
	bool oled = display->haveOLED();
	if (playbackHandler.recording != RecordingMode::OFF) {
		display->displayPopup(oled ? "Stop recording first" : "REC");
		return;
	}
	if (!version.exists()) {
		if (!version.storeCopyOf(currentSong)) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}
		display->displayPopup(oled ? "Now on B, A kept" : "B");
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
		return;
	}

	Action* action = actionLogger.getNewAction(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	// Nothing may keep pointing into the instance arrays about to change
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);
	if (!version.swapWith(currentSong)) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return;
	}
	void* memory =
	    (action != nullptr) ? GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceArrangementSwap)) : nullptr;
	if (memory != nullptr) {
		action->addConsequence(new (memory) ConsequenceArrangementSwap());
	}
	else {
		// lint-allow: deleteAllLogs Frees this function's Action, which isn't used below
		actionLogger.deleteAllLogs(UndoBarrier::LOW_MEMORY); // Earlier steps were for the other version
	}
	actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);

	char buffer[24];
	snprintf(buffer, sizeof(buffer), oled ? "Arrangement %c" : "ARR %c", version.liveLetter());
	display->displayPopup(buffer);
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
	return;
}
