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
#include "gui/views/arranger_view.h"
#include "hid/display/display.h"
#include "model/song/song.h"
#include <cstdio>

namespace deluge::gui::context_menu {

PLACE_SDRAM_BSS ArrangerTimeMenu arrangerTimeMenu{};

namespace {
using Action = ArrangerView::SelectionAction;
// In menu order. Ones that don't apply right now are skipped (see isCurrentOptionAvailable()).
constexpr Action kActions[] = {Action::CUT,      Action::CLEAR,          Action::INSERT_GAP,    Action::DUPLICATE,
                               Action::LOOP,     Action::NAME_PART,      Action::NEXT_PART,     Action::PREVIOUS_PART,
                               Action::DESELECT, Action::SWITCH_VERSION, Action::DELETE_VERSION};
constexpr int32_t kNumActions = sizeof(kActions) / sizeof(kActions[0]);
} // namespace

char const* ArrangerTimeMenu::getTitle() {
	arrangerView.formatSelectionTitle(title, sizeof(title));
	return title;
}

std::span<char const*> ArrangerTimeMenu::getOptions() {
	ArrangementVersion const& version = currentSong->arrangementVersion;
	char live = version.liveLetter();
	char other = (live == 'A') ? 'B' : 'A';
	bool oled = display->haveOLED();
	if (oled) {
		snprintf(switchText, sizeof(switchText), version.exists() ? "Use version %c" : "New version %c", other);
		snprintf(deleteText, sizeof(deleteText), "Delete ver. %c", other);
	}
	else {
		snprintf(switchText, sizeof(switchText), version.exists() ? "TO %c" : "VERB", other);
		snprintf(deleteText, sizeof(deleteText), "DEL%c", other);
	}
	bool looping = arrangerView.selectionIsLooping();
	bool named = arrangerView.selectionIsPart();
	static char const* options[kNumActions];
	options[0] = oled ? "Cut out" : "CUT";
	options[1] = oled ? "Clear" : "CLR";
	options[2] = oled ? "Insert gap" : "GAP";
	options[3] = oled ? "Duplicate" : "DUPL";
	options[4] = oled ? (looping ? "Stop looping" : "Loop") : (looping ? "UNLP" : "LOOP");
	options[5] = oled ? (named ? "Rename part" : "Name as part") : "NAME";
	options[6] = oled ? "Next part" : "NEXT";
	options[7] = oled ? "Previous part" : "PREV";
	options[8] = oled ? "Deselect" : "DONE";
	options[9] = switchText;
	options[10] = deleteText;
	return {options, static_cast<size_t>(kNumActions)};
}

bool ArrangerTimeMenu::isCurrentOptionAvailable() {
	switch (kActions[currentOption]) {
	case Action::NEXT_PART:
	case Action::PREVIOUS_PART:
		return currentSong->arrangerParts.size() > 0;
	case Action::DELETE_VERSION:
		return currentSong->arrangementVersion.exists();
	default:
		return true;
	}
}

bool ArrangerTimeMenu::acceptCurrentOption() {
	Action picked = kActions[currentOption];
	close(); // First, so what the action shows (a popup, the name editor) isn't closed with the menu
	arrangerView.doSelectionAction(picked);
	return true;
}

} // namespace deluge::gui::context_menu
