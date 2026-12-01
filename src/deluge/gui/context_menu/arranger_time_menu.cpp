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

#include "gui/context_menu/arranger_time_menu.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/arranger_view.h"
#include "hid/display/display.h"
#include "model/output.h"
#include "model/song/song.h"
#include <cstdio>
#include <iterator>

namespace deluge::gui::context_menu {

PLACE_SDRAM_BSS ArrangerTimeMenu arrangerTimeMenu{};
PLACE_SDRAM_BSS ArrangerPartsMenu arrangerPartsMenu{};
PLACE_SDRAM_BSS ArrangerConfirmMenu arrangerConfirmMenu{};
PLACE_SDRAM_BSS ArrangerInstanceMenu arrangerInstanceMenu{};

namespace {

using SelectionAction = ArrangerView::SelectionAction;
// In menu order. Ones that don't apply right now (e.g. selection-only vs no-selection) are skipped.
constexpr SelectionAction kSelectionActions[] = {
    SelectionAction::SELECT_SCREEN,
    SelectionAction::PLAY_FROM_HERE,
    SelectionAction::CUT,
    SelectionAction::CLEAR,
    SelectionAction::INSERT_GAP,
    SelectionAction::DUPLICATE,
    SelectionAction::MAKE_UNIQUE,
    SelectionAction::LOOP,
    SelectionAction::MOVE_HERE,
    SelectionAction::COPY_HERE,
    SelectionAction::JUMP_TO_SELECTION,
    SelectionAction::NAME_PART,
    SelectionAction::PARTS_LIST,
    SelectionAction::JUMP_TO_START,
    SelectionAction::DESELECT,
    SelectionAction::SWITCH_VERSION,
    SelectionAction::DELETE_VERSION,
    SelectionAction::CLEAR_ARRANGEMENT,
};
constexpr int32_t kNumSelectionActions = static_cast<int32_t>(std::size(kSelectionActions));

using InstanceAction = ArrangerView::InstanceAction;
constexpr InstanceAction kInstanceActions[] = {
    InstanceAction::OPEN_CLIP,       InstanceAction::SPLIT_HERE,      InstanceAction::TOGGLE_UNIQUE,
    InstanceAction::MOVE_TO_SESSION, InstanceAction::DELETE_INSTANCE,
};
constexpr int32_t kNumInstanceActions = static_cast<int32_t>(std::size(kInstanceActions));

// Closes any stacked arranger / sound editor menus underneath so the user lands back in ArrangerView.
void closeParentMenus() {
	if (getCurrentUI() == &arrangerTimeMenu) {
		closeUI(&arrangerTimeMenu);
	}
	if (getCurrentUI() == &soundEditor) {
		closeUI(&soundEditor);
	}
}

} // namespace

// ---- ArrangerTimeMenu ----

char const* ArrangerTimeMenu::getTitle() {
	if (arrangerView.hasTimeSelection()) {
		arrangerView.formatSelectionTitle(title, sizeof(title));
		return title;
	}
	ArrangementVersion const& version = currentSong->arrangementVersion;
	if (version.exists()) {
		snprintf(title, sizeof(title), display->haveOLED() ? "Arr. %c" : "ARR%c", version.liveLetter());
	}
	else {
		snprintf(title, sizeof(title), "%s", display->haveOLED() ? "Arrangement" : "ARRG");
	}
	return title;
}

std::span<char const*> ArrangerTimeMenu::getOptions() {
	ArrangementVersion const& version = currentSong->arrangementVersion;
	char live = version.liveLetter();
	char other = (live == 'A') ? 'B' : 'A';
	bool oled = display->haveOLED();
	if (oled) {
		char herePos[16];
		arrangerView.formatPosPoint(currentSong->xScroll[NAVIGATION_ARRANGEMENT], herePos, sizeof(herePos));
		snprintf(moveText, sizeof(moveText), "Move to %s", herePos);
		snprintf(copyText, sizeof(copyText), "Copy to %s", herePos);
		snprintf(switchText, sizeof(switchText), version.exists() ? "Use version %c" : "New version %c", other);
		snprintf(deleteText, sizeof(deleteText), "Delete ver. %c", other);
	}
	else {
		snprintf(moveText, sizeof(moveText), "MOVE");
		snprintf(copyText, sizeof(copyText), "COPY");
		snprintf(switchText, sizeof(switchText), version.exists() ? "TO %c" : "VERB", other);
		snprintf(deleteText, sizeof(deleteText), "DEL%c", other);
	}
	bool looping = arrangerView.selectionIsLooping();
	bool named = arrangerView.selectionIsPart();
	static char const* options[kNumSelectionActions];
	options[0] = oled ? "Select screen" : "SELS";
	options[1] = oled ? "Play from here" : "PLAY";
	options[2] = oled ? "Cut out" : "CUT";
	options[3] = oled ? "Clear" : "CLR";
	options[4] = oled ? "Insert gap" : "GAP";
	options[5] = oled ? "Duplicate" : "DUPL";
	options[6] = oled ? "Make unique" : "UNIQ";
	options[7] = oled ? (looping ? "Stop looping" : "Loop") : (looping ? "UNLP" : "LOOP");
	options[8] = moveText;
	options[9] = copyText;
	options[10] = oled ? "Jump to sel." : "JUMP";
	options[11] = oled ? (named ? "Rename part" : "Name as part") : "NAME";
	options[12] = oled ? "Parts..." : "PART";
	options[13] = oled ? "Jump to start" : "HOME";
	options[14] = oled ? "Deselect" : "DONE";
	options[15] = switchText;
	options[16] = deleteText;
	options[17] = oled ? "Clear arranger" : "CLRA";
	return {options, static_cast<size_t>(kNumSelectionActions)};
}

bool ArrangerTimeMenu::isCurrentOptionAvailable() {
	bool hasSel = arrangerView.hasTimeSelection();
	switch (kSelectionActions[currentOption]) {
	case SelectionAction::SELECT_SCREEN:
		return !hasSel;
	case SelectionAction::PLAY_FROM_HERE:
	case SelectionAction::CUT:
	case SelectionAction::CLEAR:
	case SelectionAction::INSERT_GAP:
	case SelectionAction::DUPLICATE:
	case SelectionAction::LOOP:
	case SelectionAction::NAME_PART:
	case SelectionAction::DESELECT:
		return hasSel;
	case SelectionAction::MAKE_UNIQUE:
		return hasSel && arrangerView.canMakeSelectionUnique();
	case SelectionAction::MOVE_HERE:
		return hasSel && arrangerView.canMoveSelectionHere();
	case SelectionAction::COPY_HERE:
		return hasSel && arrangerView.canCopySelectionHere();
	case SelectionAction::JUMP_TO_SELECTION:
		return hasSel && arrangerView.selectionOffScreenDirection() != 0;
	case SelectionAction::PARTS_LIST:
		return currentSong->arrangerParts.size() > 0;
	case SelectionAction::JUMP_TO_START:
		return !hasSel && currentSong->xScroll[NAVIGATION_ARRANGEMENT] > 0;
	case SelectionAction::SWITCH_VERSION:
		return true;
	case SelectionAction::DELETE_VERSION:
		return currentSong->arrangementVersion.exists();
	case SelectionAction::CLEAR_ARRANGEMENT:
		return !hasSel && arrangerView.arrangementHasContent();
	}
	return false;
}

bool ArrangerTimeMenu::acceptCurrentOption() {
	SelectionAction picked = kSelectionActions[currentOption];
	if (picked == SelectionAction::PARTS_LIST) {
		if (arrangerPartsMenu.setupAndCheckAvailability()) {
			display->setNextTransitionDirection(1);
			openUI(&arrangerPartsMenu);
		}
		return true;
	}
	if (picked == SelectionAction::DELETE_VERSION) {
		arrangerConfirmMenu.open(ArrangerConfirmMenu::Action::DELETE_VERSION);
		return true;
	}
	if (picked == SelectionAction::CLEAR_ARRANGEMENT) {
		arrangerConfirmMenu.open(ArrangerConfirmMenu::Action::CLEAR_ARRANGEMENT);
		return true;
	}
	close(); // First, so what the action shows (a popup, the name editor) isn't closed with the menu
	closeParentMenus();
	arrangerView.doSelectionAction(picked);
	return true;
}

// ---- ArrangerPartsMenu ----

char const* ArrangerPartsMenu::getTitle() {
	return display->haveOLED() ? "Parts" : "PART";
}

std::span<char const*> ArrangerPartsMenu::getOptions() {
	ArrangerParts const& parts = currentSong->arrangerParts;
	int32_t count = parts.size();
	bool oled = display->haveOLED();
	int32_t barLength = currentSong->getBarLength();
	for (int32_t i = 0; i < count; i++) {
		ArrangerPart const& part = parts[i];
		if (oled && barLength > 0 && part.start % barLength == 0 && part.end % barLength == 0) {
			int32_t first = part.start / barLength + 1;
			int32_t last = part.end / barLength;
			if (first == last) {
				snprintf(labels[i], sizeof(labels[i]), "%s (%d)", part.name, static_cast<int>(first));
			}
			else {
				snprintf(labels[i], sizeof(labels[i]), "%s (%d-%d)", part.name, static_cast<int>(first),
				         static_cast<int>(last));
			}
		}
		else {
			snprintf(labels[i], sizeof(labels[i]), "%s", part.name);
		}
		optionPtrs[i] = labels[i];
	}
	return {optionPtrs, static_cast<size_t>(count)};
}

bool ArrangerPartsMenu::setupAndCheckAvailability() {
	ArrangerParts const& parts = currentSong->arrangerParts;
	int32_t count = parts.size();
	if (count <= 0) {
		return false;
	}
	int32_t initial = arrangerView.selectedPartIndex();
	if (initial < 0) {
		initial = parts.indexAt(currentSong->xScroll[NAVIGATION_ARRANGEMENT]);
	}
	if (initial < 0 || initial >= count) {
		initial = 0;
	}
	currentOption = initial;
	// Keep 2 items visible on OLED when starting on the last part
	scrollPos = (count >= 2 && initial == count - 1) ? (initial - 1) : initial;
	return true;
}

bool ArrangerPartsMenu::acceptCurrentOption() {
	int32_t picked = currentOption;
	close();
	closeParentMenus();
	arrangerView.selectPart(picked);
	return true;
}

// ---- ArrangerConfirmMenu ----

void ArrangerConfirmMenu::open(Action action) {
	pendingAction = action;
	if (setupAndCheckAvailability()) {
		display->setNextTransitionDirection(1);
		openUI(this);
	}
}

char const* ArrangerConfirmMenu::getTitle() {
	bool oled = display->haveOLED();
	switch (pendingAction) {
	case Action::DELETE_VERSION: {
		char other = (currentSong->arrangementVersion.liveLetter() == 'A') ? 'B' : 'A';
		snprintf(title, sizeof(title), oled ? "Delete ver. %c?" : "DEL%c", other);
		return title;
	}
	case Action::CLEAR_ARRANGEMENT:
		return oled ? "Clear arranger?" : "CLRA";
	}
	return "";
}

std::span<char const*> ArrangerConfirmMenu::getOptions() {
	bool oled = display->haveOLED();
	static char const* options[2];
	options[0] = oled ? "Cancel" : "NO";
	switch (pendingAction) {
	case Action::DELETE_VERSION:
		options[1] = oled ? "Delete (no undo)" : "YES";
		break;
	case Action::CLEAR_ARRANGEMENT:
		options[1] = oled ? "Clear all clips" : "YES";
		break;
	}
	return {options, 2};
}

bool ArrangerConfirmMenu::acceptCurrentOption() {
	Action action = pendingAction;
	bool confirmed = (currentOption == 1);
	close();
	if (!confirmed) {
		return true;
	}
	closeParentMenus();
	switch (action) {
	case Action::DELETE_VERSION:
		arrangerView.confirmDeleteOtherVersion();
		break;
	case Action::CLEAR_ARRANGEMENT:
		arrangerView.clearArrangementConfirmed();
		break;
	}
	return true;
}

// ---- ArrangerInstanceMenu ----

void ArrangerInstanceMenu::open(Output* output, int32_t instancePos, int32_t splitPos, int8_t yDisplay) {
	targetOutput = output;
	targetPos = instancePos;
	targetSplitPos = splitPos;
	targetY = yDisplay;
	if (setupAndCheckAvailability()) {
		display->setNextTransitionDirection(1);
		openUI(this);
	}
}

char const* ArrangerInstanceMenu::getTitle() {
	bool oled = display->haveOLED();
	if (targetOutput != nullptr && !targetOutput->name.isEmpty()) {
		snprintf(title, sizeof(title), "%s", targetOutput->name.get());
		return title;
	}
	return oled ? "Clip" : "CLIP";
}

std::span<char const*> ArrangerInstanceMenu::getOptions() {
	bool oled = display->haveOLED();
	bool unique = arrangerView.isInstanceClipUnique(targetOutput, targetPos);
	static char const* options[kNumInstanceActions];
	options[0] = oled ? "Open clip" : "OPEN";
	options[1] = oled ? "Split here" : "SPLT";
	options[2] = oled ? (unique ? "Make section" : "Make unique") : (unique ? "SECT" : "UNIQ");
	options[3] = oled ? "Move to session" : "SESS";
	options[4] = oled ? "Delete instance" : "DEL";
	return {options, static_cast<size_t>(kNumInstanceActions)};
}

bool ArrangerInstanceMenu::isCurrentOptionAvailable() {
	return arrangerView.canDoInstanceAction(targetOutput, targetPos, targetSplitPos, kInstanceActions[currentOption]);
}

bool ArrangerInstanceMenu::acceptCurrentOption() {
	InstanceAction picked = kInstanceActions[currentOption];
	Output* output = targetOutput;
	int32_t pos = targetPos;
	int32_t splitPos = targetSplitPos;
	int8_t y = targetY;
	close();
	arrangerView.doInstanceAction(output, pos, splitPos, y, picked);
	return true;
}

} // namespace deluge::gui::context_menu
