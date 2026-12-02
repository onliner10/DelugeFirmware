/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "gui/context_menu/context_menu.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/ui/ui.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "storage/flash_storage.h"

namespace deluge::gui {

bool ContextMenu::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	*cols = 0xFFFFFFFF;
	return true;
}

bool ContextMenu::setupAndCheckAvailability() {
	const size_t numOptions = getOptions().size();
	for (currentOption = 0; currentOption < numOptions; currentOption++) {
		if (isCurrentOptionAvailable()) {
			scrollPos = currentOption;
			return true;
		}
	}
	return false;
}

// No need for this - parent "UI" does it for us.
/*
bool ContextMenu::opened() {
    focusRegained();
    return true;
}
*/

void ContextMenu::focusRegained() {
	indicator_leds::blinkLed(IndicatorLED::BACK);
	if (display->have7SEG()) {
		drawCurrentOption();
		char const* title = getTitle();
		if (title != nullptr && title[0] != '\0') {
			display->displayPopup(title);
		}
	}
}

void ContextMenu::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	const auto options = getOptions();

	int32_t windowWidth = 100;
	int32_t windowHeight = 40;

	int32_t windowMinX = (OLED_MAIN_WIDTH_PIXELS - windowWidth) >> 1;
	int32_t windowMaxX = OLED_MAIN_WIDTH_PIXELS - windowMinX;

	int32_t windowMinY = (OLED_MAIN_HEIGHT_PIXELS - windowHeight) >> 1;
	int32_t windowMaxY = OLED_MAIN_HEIGHT_PIXELS - windowMinY;

	// Clear 1px outer halo + interior so the modal cleanly lifts off busy backgrounds
	canvas.clearAreaExact(windowMinX - 1, windowMinY - 1, windowMaxX + 1, windowMaxY + 1);

	canvas.drawRectangleRounded(windowMinX, windowMinY, windowMaxX, windowMaxY,
	                            deluge::hid::display::oled_canvas::BorderRadius::SMALL);
	canvas.drawHorizontalLine(windowMinY + 15, windowMinX + 1, windowMaxX - 1);
	canvas.drawString(this->getTitle(), windowMinX + 6, windowMinY + 5, kTextSpacingX, kTextSpacingY, 0,
	                  windowMaxX - 3);

	int32_t textPixelY = windowMinY + 18;
	int32_t actualCurrentOption = currentOption;

	// Count available options and scroll offset for optional 2px scrollbar inside the modal
	int32_t numAvailable = 0;
	int32_t firstVisibleAvailable = 0;
	for (size_t idx = 0; idx < options.size(); idx++) {
		currentOption = static_cast<int32_t>(idx);
		if (isCurrentOptionAvailable()) {
			if (static_cast<int32_t>(idx) < scrollPos) {
				firstVisibleAvailable++;
			}
			numAvailable++;
		}
	}

	const bool hasScrollbar = (numAvailable > 2);
	const int32_t optionRightX = hasScrollbar ? (windowMaxX - 5) : (windowMaxX - 2);
	const int32_t invertWidth = optionRightX - (windowMinX + 4);

	currentOption = scrollPos;
	int32_t i = 0;

	while (true) {
		if (currentOption >= static_cast<int32_t>(options.size())) {
			break;
		}
		if (i >= 2) {
			break;
		}

		if (isCurrentOptionAvailable()) {
			int32_t invertStartX = windowMinX + 4;
			int32_t textPixelX = invertStartX + 2;
			if (FlashStorage::accessibilityMenuHighlighting == MenuHighlighting::NO_INVERSION) {
				textPixelX += kTextSpacingX;
			}
			canvas.drawString(options[currentOption], textPixelX, textPixelY, kTextSpacingX, kTextSpacingY, 0,
			                  optionRightX);
			if (currentOption == actualCurrentOption) {
				canvas.invertLeftEdgeForMenuHighlighting(invertStartX, invertWidth, textPixelY, textPixelY + 8);
				deluge::hid::display::OLED::setupSideScroller(0, options[currentOption], textPixelX, optionRightX,
				                                              textPixelY, textPixelY + 8, kTextSpacingX, kTextSpacingY,
				                                              true);
			}
			textPixelY += kTextSpacingY;
			i++;
		}
		currentOption++;
	}

	currentOption = actualCurrentOption;

	if (hasScrollbar) {
		canvas.drawScrollbar(windowMaxX - 2, windowMinY + 18, windowMaxY - 3, numAvailable, 2, firstVisibleAvailable);
	}
}

void ContextMenu::selectEncoderAction(int8_t offset) {
	const int32_t numOptions = static_cast<int32_t>(getOptions().size());
	if (numOptions <= 0 || offset == 0) {
		return;
	}

	if (display->haveOLED()) {
		const bool shiftHeld = Buttons::isShiftButtonPressed();
		const int32_t dir = (offset > 0) ? 1 : -1;
		int32_t steps = std::abs(offset) * (shiftHeld ? 5 : 1);
		const bool allowWrap = (steps == 1);
		int32_t oldCurrentOption = currentOption;
		bool wasOnScrollPos = (currentOption == scrollPos);

		auto prevAvailable = [&](int32_t from) -> int32_t {
			int32_t saved = currentOption;
			int32_t res = from;
			for (int32_t i = from - 1; i >= 0; i--) {
				currentOption = i;
				if (isCurrentOptionAvailable()) {
					res = i;
					break;
				}
			}
			currentOption = saved;
			return res;
		};

		int32_t lastValid = currentOption;
		bool wrapped = false;
		while (steps > 0) {
			int32_t next = currentOption + dir;
			if (next >= numOptions || next < 0) {
				if (!allowWrap) {
					currentOption = lastValid;
					break;
				}
				next = (dir > 0) ? 0 : (numOptions - 1);
				wrapped = true;
			}
			currentOption = next;
			if (currentOption == oldCurrentOption) {
				break;
			}
			if (isCurrentOptionAvailable()) {
				lastValid = currentOption;
				steps--;
			}
		}

		if (currentOption == oldCurrentOption) {
			return;
		}

		if (wrapped) {
			scrollPos = (dir > 0) ? currentOption : prevAvailable(currentOption);
		}
		else if (currentOption < scrollPos) {
			scrollPos = currentOption;
		}
		else if (dir > 0 && (!wasOnScrollPos || std::abs(currentOption - scrollPos) > 1)) {
			scrollPos = prevAvailable(currentOption);
		}
		renderUIsForOled();
	}
	else {
		do {
			if (offset >= 0) {
				currentOption++;
				if (currentOption >= numOptions) {
					currentOption -= numOptions;
				}
			}
			else {
				currentOption--;
				if (currentOption < 0) {
					currentOption += numOptions;
				}
			}

		} while (!isCurrentOptionAvailable());
		drawCurrentOption();
	}
}

const uint32_t buttonAndPadActionUIModes[] = {UI_MODE_STEM_EXPORT, UI_MODE_CLIP_PRESSED_IN_SONG_VIEW,
                                              UI_MODE_MIDI_LEARN, 0};

ActionResult ContextMenu::exitUI() {
	if (!isUIModeWithinRange(buttonAndPadActionUIModes)) {
		return ActionResult::DEALT_WITH;
	}
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}
	display->setNextTransitionDirection(-1);
	close();
	return ActionResult::DEALT_WITH;
}

ActionResult ContextMenu::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	if (b == BACK) {
		if (on && isUIModeWithinRange(buttonAndPadActionUIModes)) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
getOut:
			display->setNextTransitionDirection(-1);
			close();
		}
	}

	else if (b == SELECT_ENC) {
probablyAcceptCurrentOption:
		if (on && isUIModeWithinRange(buttonAndPadActionUIModes)) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			bool success = acceptCurrentOption();
			if (!success) {
				goto getOut;
			}
		}
	}

	else if (b == getAcceptButton()) {
		goto probablyAcceptCurrentOption;
	}

	else {
		return ActionResult::NOT_DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

void ContextMenu::drawCurrentOption() {
	const auto options = getOptions();
	if (display->have7SEG()) {
		indicator_leds::ledBlinkTimeout(0, true);
		display->setText(options[currentOption], false, 255, true);
	}
}

ActionResult ContextMenu::padAction(int32_t x, int32_t y, int32_t on) {
	if (on && isUIModeWithinRange(buttonAndPadActionUIModes)) {
		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		display->setNextTransitionDirection(-1);
		close();
	}

	return ActionResult::DEALT_WITH;
}

void ContextMenuForSaving::focusRegained() {
	indicator_leds::setLedState(IndicatorLED::LOAD, false);
	indicator_leds::blinkLed(IndicatorLED::SAVE);
	ContextMenu::focusRegained();
}

void ContextMenuForLoading::focusRegained() {
	indicator_leds::setLedState(IndicatorLED::SAVE, false);
	indicator_leds::blinkLed(IndicatorLED::LOAD);
	ContextMenu::focusRegained();
}
} // namespace deluge::gui
