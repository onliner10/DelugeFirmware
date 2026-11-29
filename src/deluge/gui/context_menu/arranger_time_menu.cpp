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

namespace deluge::gui::context_menu {

PLACE_SDRAM_BSS ArrangerTimeMenu arrangerTimeMenu{};

namespace {
using Action = ArrangerView::SelectionAction;
// In menu order
constexpr Action kActions[] = {Action::CUT,  Action::CLEAR,     Action::INSERT_GAP, Action::DUPLICATE,
                               Action::LOOP, Action::NAME_PART, Action::DESELECT};
} // namespace

char const* ArrangerTimeMenu::getTitle() {
	arrangerView.formatSelectionTitle(title, sizeof(title));
	return title;
}

std::span<char const*> ArrangerTimeMenu::getOptions() {
	bool looping = arrangerView.selectionIsLooping();
	bool named = arrangerView.selectionIsPart();
	if (display->haveOLED()) {
		static char const* options[] = {"Cut out", "Clear",        "Insert gap", "Duplicate",
		                                "Loop",    "Name as part", "Deselect"};
		options[4] = looping ? "Stop looping" : "Loop";
		options[5] = named ? "Rename part" : "Name as part";
		return {options, 7};
	}
	static char const* options[] = {"CUT", "CLR", "GAP", "DUPL", "LOOP", "NAME", "DONE"};
	options[4] = looping ? "UNLP" : "LOOP";
	return {options, 7};
}

bool ArrangerTimeMenu::acceptCurrentOption() {
	Action picked = kActions[currentOption];
	close(); // First, so what the action shows (a popup, the name editor) isn't closed with the menu
	arrangerView.doSelectionAction(picked);
	return true;
}

} // namespace deluge::gui::context_menu
