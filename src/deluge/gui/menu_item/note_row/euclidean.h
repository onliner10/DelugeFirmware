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
#include <algorithm>
#include <cstring>

namespace deluge::gui::menu_item::note_row {
using namespace deluge::hid::display;

class Euclidean final : public SelectedNoteRow {
public:
	using SelectedNoteRow::SelectedNoteRow;

	[[nodiscard]] int32_t getMaxValue() const override { return maxSteps_; }
	[[nodiscard]] int32_t getMinValue() const override { return 0; }

	void beginSession(MenuItem* navigatedBackwardFrom = nullptr) override { readValueAgain(); }

	void readCurrentValue() override {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* modelStackWithNoteRow = getIndividualNoteRow(modelStack);

		int32_t effectiveLength = modelStackWithNoteRow->getLoopLength();
		uint32_t squareWidth = instrumentClipView.getSquareWidth(0, kMaxSequenceLength);
		maxSteps_ = std::max<int32_t>(1, static_cast<int32_t>((uint32_t)(effectiveLength - 1) / squareWidth + 1));

		NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
		this->setValue(noteRow != nullptr ? noteRow->notes.getNumElements() : 0);
		updateDisplay();
	}

	void selectEncoderAction(int32_t offset) override {
		if (offset == 0) {
			return;
		}
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    instrumentClipView.getOrCreateNoteRowForYDisplay(modelStack, instrumentClipView.lastAuditionedYDisplay);

		instrumentClipView.editNumEuclideanEvents(modelStackWithNoteRow, offset,
		                                          instrumentClipView.lastAuditionedYDisplay, false);
		instrumentClipView.editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
		readCurrentValue();
	}

	void drawPixelsForOled() override {
		char buffer[20];
		snprintf(buffer, sizeof(buffer), "%d/%d", static_cast<int>(getValue()), static_cast<int>(maxSteps_));
		OLED::main.drawStringCentred(buffer, 18 + OLED_MAIN_TOPMOST_PIXEL, kTextHugeSpacingX, kTextHugeSizeY);
	}

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		char buffer[16];
		snprintf(buffer, sizeof(buffer), "%d/%d", static_cast<int>(getValue()), static_cast<int>(maxSteps_));
		if (strlen(buffer) > 5) {
			snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(getValue()));
		}
		OLED::main.drawStringCentered(buffer, slot.start_x, slot.start_y + kHorizontalMenuSlotYOffset, kTextSpacingX,
		                              kTextSpacingY, slot.width);
	}

	void drawValue() override {
		char buffer[12];
		intToString(getValue(), buffer);
		display->setText(buffer);
	}

	void getNotificationValue(StringBuf& valueBuf) override {
		valueBuf.appendInt(getValue());
		valueBuf.append("/");
		valueBuf.appendInt(maxSteps_);
	}

	void writeCurrentValue() override {}

private:
	int32_t maxSteps_ = 16;
};

} // namespace deluge::gui::menu_item::note_row
