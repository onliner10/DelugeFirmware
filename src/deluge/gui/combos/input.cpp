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

#include "gui/combos/input.h"
#include "gui/menu_item/menu_item.h"
#include "hid/buttons.h"

namespace deluge::gui::combos {

bool isHeldForGesture(hid::Button b) {
	if (b == kNoButton || b >= pad::NOTE) {
		return true; // Pads aren't checked: the view knows its pads
	}
	if (b == hid::button::SHIFT) {
		return Buttons::isShiftButtonPressed(); // Counts sticky shift too
	}
	if (b == hid::button::MOD_ENCODER_0 || b == hid::button::MOD_ENCODER_1) {
		return Buttons::isButtonPressed(hid::button::MOD_ENCODER_0)
		       || Buttons::isButtonPressed(hid::button::MOD_ENCODER_1); // Either gold knob
	}
	return Buttons::isButtonPressed(b);
}

static bool holdsDown(Gesture const& gesture) {
	return isHeldForGesture(gesture.hold) && isHeldForGesture(gesture.hold2);
}

bool held(Route const& route) {
	bool down = route.physical ? Buttons::isButtonPressed(route.button) : isHeldForGesture(route.button);
	return down && isHeldForGesture(route.hold);
}

// MOD_ENCODER_0 in an entry means either gold knob
static bool sameButton(hid::Button pressed, hid::Button entry) {
	return pressed == entry || (entry == hid::button::MOD_ENCODER_0 && pressed == hid::button::MOD_ENCODER_1);
}

bool ButtonInput::is(ButtonGesture const& gesture) const {
	return sameButton(b_, gesture.input) && holdsDown(gesture);
}

bool ButtonInput::is(Route const& route) const {
	return sameButton(b_, route.button) && isHeldForGesture(route.hold);
}

bool TurnInput::is(TurnGesture const& gesture) const {
	return sameButton(encoder_, gesture.input) && holdsDown(gesture);
}

ActionResult forwardToMenu(MenuItem& item, ButtonInput const& in) {
	return item.buttonAction(in.b_, in.on_, in.inCardRoutine_);
}

bool PadInput::is(PadGesture const& gesture) const {
	return holdsDown(gesture);
}

} // namespace deluge::gui::combos
