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

#pragma once
#include "definitions_cxx.hpp"
#include "gui/menu_item/note_row/selected_note_row.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/oled.h"
#include "lib/printf.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

namespace deluge::gui::menu_item::note_row {
using namespace deluge::hid::display;

class Rotate final : public SelectedNoteRow {
public:
	using SelectedNoteRow::SelectedNoteRow;

	[[nodiscard]] int32_t getMaxValue() const override { return 999; }
	[[nodiscard]] int32_t getMinValue() const override { return -999; }

	void beginSession(MenuItem* navigatedBackwardFrom = nullptr) override {
		lastRowY_ = instrumentClipView.lastAuditionedYDisplay;
		shiftCount_ = 0;
		this->setValue(0);
		updateDisplay();
	}

	void readCurrentValue() override {
		if (lastRowY_ != instrumentClipView.lastAuditionedYDisplay) {
			lastRowY_ = instrumentClipView.lastAuditionedYDisplay;
			shiftCount_ = 0;
		}
		this->setValue(shiftCount_);
		updateDisplay();
	}

	void selectEncoderAction(int32_t offset) override {
		if (offset == 0) {
			return;
		}
		if (lastRowY_ != instrumentClipView.lastAuditionedYDisplay) {
			lastRowY_ = instrumentClipView.lastAuditionedYDisplay;
			shiftCount_ = 0;
		}
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    static_cast<InstrumentClip*>(modelStack->getTimelineCounter())
		        ->getNoteRowOnScreen(instrumentClipView.lastAuditionedYDisplay, modelStack);

		if (modelStackWithNoteRow->getNoteRowAllowNull() != nullptr) {
			instrumentClipView.rotateNoteRowHorizontally(modelStackWithNoteRow, offset,
			                                             instrumentClipView.lastAuditionedYDisplay, false, false);
			instrumentClipView.editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
			shiftCount_ += offset;
		}
		this->setValue(shiftCount_);
		updateDisplay();
	}

	void drawPixelsForOled() override {
		char buffer[16];
		formatOffset(buffer, sizeof(buffer));
		OLED::main.drawStringCentred(buffer, 18 + OLED_MAIN_TOPMOST_PIXEL, kTextHugeSpacingX, kTextHugeSizeY);
	}

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		char buffer[16];
		formatOffset(buffer, sizeof(buffer));
		OLED::main.drawStringCentered(buffer, slot.start_x, slot.start_y + kHorizontalMenuSlotYOffset, kTextSpacingX,
		                              kTextSpacingY, slot.width);
	}

	void drawValue() override {
		char buffer[12];
		formatOffset(buffer, sizeof(buffer));
		display->setText(buffer);
	}

	void getNotificationValue(StringBuf& valueBuf) override {
		char buffer[16];
		formatOffset(buffer, sizeof(buffer));
		valueBuf.append(buffer);
	}

	void writeCurrentValue() override {}

private:
	void formatOffset(char* buffer, size_t size) const {
		if (shiftCount_ > 0) {
			snprintf(buffer, size, "+%d", static_cast<int>(shiftCount_));
		}
		else {
			snprintf(buffer, size, "%d", static_cast<int>(shiftCount_));
		}
	}

	int32_t lastRowY_ = -1;
	int32_t shiftCount_ = 0;
};

} // namespace deluge::gui::menu_item::note_row
