/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "edit_name.h"
#include "gui/ui/rename/rename_clip_ui.h"
#include "gui/ui/rename/rename_drum_ui.h"
#include "gui/ui/rename/rename_output_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/instrument_clip_view.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "util/functions.h"

namespace deluge::gui::menu_item {

// Renaming a drum needs one selected: the menu can be reached from a kit that has none (RN01)
bool EditName::isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const {
	if (target_ != Target::DRUM) {
		return true;
	}
	auto kit = currentKit();
	return kit && (*kit).selectedDrum != nullptr;
}

void EditName::beginSession(MenuItem* navigatedBackwardFrom) {
	RenameUI* ui = nullptr;

	switch (target_) {
	case Target::CLIP:
		renameClipUI.clip = &currentSong->requireClip();
		ui = &renameClipUI;
		break;

	case Target::DRUM:
		ui = &renameDrumUI;
		break;

	case Target::AUDIO_OUTPUT:
		renameOutputUI.output = &currentSong->requireOutput();
		ui = &renameOutputUI;
		break;
	}

	// Done, go for it.
	soundEditor.shouldGoUpOneLevelOnBegin = true;
	if (currentInstrumentClip()) {
		instrumentClipView.cancelAllAuditioning();
	}
	openUI(ui);
}

} // namespace deluge::gui::menu_item
