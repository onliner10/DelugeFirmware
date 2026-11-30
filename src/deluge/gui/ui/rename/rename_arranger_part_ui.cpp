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

#include "gui/ui/rename/rename_arranger_part_ui.h"
#include "hid/display/display.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"

PLACE_SDRAM_BSS RenameArrangerPartUI renameArrangerPartUI{"Part name"};

std::string_view RenameArrangerPartUI::getCurrentName() const {
	ArrangerParts const& parts = currentSong->arrangerParts;
	int32_t i = parts.indexOf(start, end);
	if (i >= 0) {
		return parts[i].name;
	}
	// A new part: suggest a name that isn't taken
	parts.makeDefaultName(defaultName, sizeof(defaultName));
	return defaultName;
}

bool RenameArrangerPartUI::trySetName(std::string_view name) {
	ArrangerParts& parts = currentSong->arrangerParts;
	int32_t i = parts.indexOf(start, end);
	if (name.empty() && i < 0) {
		return true; // Nothing to name, nothing to delete
	}
	if (i < 0 && parts.size() >= ArrangerParts::kMaxParts) {
		display->displayPopup(display->haveOLED() ? "Too many parts" : "FULL");
		return false;
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	recordArrangerPartsForUndo(action);
	if (name.empty()) {
		parts.remove(i);
		display->displayPopup(display->haveOLED() ? "Part deleted" : "DEL");
	}
	else if (i >= 0) {
		parts.rename(i, name);
	}
	else if (parts.add(start, end, name) < 0) {
		display->displayPopup(display->haveOLED() ? "Too many parts" : "FULL");
	}
	actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);
	return true;
}
