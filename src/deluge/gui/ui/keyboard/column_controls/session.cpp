/*
 * Copyright © 2016-2024 Synthstrom Audible Limited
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

#include "session.h"
#include "gui/combos/gesture_list.h"
#include "gui/ui/keyboard/layout/column_controls.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "playback/mode/session.h"

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

using namespace deluge::gui::ui::keyboard::layout;

namespace deluge::gui::ui::keyboard::controls {

void SessionColumn::renderColumn(RGB image[][kDisplayWidth + kSideBarWidth], int32_t column, KeyboardLayout* layout) {
	bool armed = false;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		armed |= view.renderMacros(column, y, -1, image, nullptr);
	}
	if (armed) {
		view.flashPlayEnable();
	}
}

bool SessionColumn::handleVerticalEncoder(int8_t pad, int32_t offset) {
	auto macroId = SessionMacroId::tryFrom(pad);
	if (!macroId) {
		return false;
	}
	deluge::gui::combos::used(deluge::gui::combos::gesture::keyboard::ColumnSetting);
	SessionMacro& m = currentSong->sessionMacros[*macroId];
	int kindIndex = static_cast<int32_t>(m.kind()) + offset;
	if (kindIndex >= SessionMacroKind::NUM_KINDS) {
		kindIndex = 0;
	}
	else if (kindIndex < 0) {
		kindIndex = SessionMacroKind::NUM_KINDS - 1;
	}

	switch (static_cast<SessionMacroKind>(kindIndex)) {
	case CLIP_LAUNCH:
		if (auto clip = currentClip()) {
			m = SessionMacro::clipLaunch(*clip);
		}
		else {
			m.clear();
		}
		break;

	case OUTPUT_CYCLE:
		if (auto out = currentOutput()) {
			m = SessionMacro::outputCycle(*out);
		}
		else {
			m.clear();
		}
		break;

	case SECTION:
		if (auto sec = currentClip().and_then([](Clip& c) { return c.sectionId(); })) {
			m = SessionMacro::sectionLaunch(*sec);
		}
		else {
			m.clear();
		}
		break;

	case NO_MACRO:
	case NUM_KINDS:
		m.clear();
		break;
	}

	return true;
};

void SessionColumn::handleLeavingColumn(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                        KeyboardLayout* layout) {};

void SessionColumn::handlePad(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, PressedPad pad,
                              KeyboardLayout* layout) {

	if (pad.active) {}
	else {
		view.activateMacro(pad.y);
	}
	view.flashPlayEnable();
};

} // namespace deluge::gui::ui::keyboard::controls
