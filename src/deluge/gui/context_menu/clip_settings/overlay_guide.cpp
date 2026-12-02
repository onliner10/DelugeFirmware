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

#include "gui/context_menu/clip_settings/overlay_guide.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/overlay.h"
#include "model/song/song.h"
#include <cstddef>

namespace deluge::gui::context_menu::clip_settings {

constexpr size_t kNumValues = 3;

PLACE_SDRAM_BSS OverlayGuideMenu overlayGuide{};

char const* OverlayGuideMenu::getTitle() {
	return l10n::get(l10n::String::STRING_FOR_OVERLAY_GUIDE);
}

std::span<char const*> OverlayGuideMenu::getOptions() {
	using enum l10n::String;
	static char const* options[] = {
	    l10n::get(STRING_FOR_OFF),
	    l10n::get(STRING_FOR_OVERLAY_FOLLOW_TRACK),
	    l10n::get(STRING_FOR_OVERLAY_PIN_CLIP),
	};
	return {options, kNumValues};
}

bool OverlayGuideMenu::setupAndCheckAvailability() {
	currentUIMode = UI_MODE_NONE;
	if (clip == nullptr || currentSong == nullptr || clip->type != ClipType::INSTRUMENT || clip->output == nullptr
	    || !deluge::overlay::isEligibleOutputType(clip->output->type)) {
		return false;
	}

	if (currentSong->overlayGuide.output == clip->output) {
		if (currentSong->overlayGuide.clip == nullptr) {
			this->currentOption = 1;
		}
		else if (currentSong->overlayGuide.clip == clip) {
			this->currentOption = 2;
		}
		else {
			this->currentOption = 0;
		}
	}
	else {
		this->currentOption = 0;
	}

	if (display->haveOLED()) {
		scrollPos = std::min<int32_t>(this->currentOption, static_cast<int32_t>(kNumValues) - 2);
	}

	return true;
}

void OverlayGuideMenu::selectEncoderAction(int8_t offset) {
	ContextMenu::selectEncoderAction(offset);
	if (clip == nullptr || currentSong == nullptr || clip->output == nullptr) {
		return; // Gone if it left the song while we were open (see lifetime::notifyUi())
	}
	if (this->currentOption == 0) {
		if (currentSong->overlayGuide.output == clip->output) {
			currentSong->overlayGuide.clear();
		}
	}
	else if (this->currentOption == 1) {
		currentSong->overlayGuide.output = clip->output;
		currentSong->overlayGuide.clip = nullptr;
	}
	else if (this->currentOption == 2) {
		currentSong->overlayGuide.output = clip->output;
		currentSong->overlayGuide.clip = clip;
	}
}

} // namespace deluge::gui::context_menu::clip_settings
