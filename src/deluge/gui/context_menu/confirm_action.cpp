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

#include "gui/context_menu/confirm_action.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"

namespace deluge::gui::context_menu {

PLACE_SDRAM_BSS ConfirmAction confirmAction{};

void ConfirmAction::openCommon(Action action) {
	pendingAction = action;
	if (setupAndCheckAvailability()) {
		display->setNextTransitionDirection(1);
		openUI(this);
	}
}

void ConfirmAction::openDeleteClip(Clip* clip) {
	targetClip = clip;
	openCommon(Action::DELETE_SESSION_CLIP);
}

void ConfirmAction::openDeleteKitRow(InstrumentClip* clip, int32_t noteRowIndex, int32_t yDisplay) {
	targetInstrumentClip = clip;
	targetRowIndex = noteRowIndex;
	targetYDisplay = yDisplay;
	openCommon(Action::DELETE_KIT_ROW);
}

void ConfirmAction::openDeleteUnusedKitRows() {
	openCommon(Action::DELETE_UNUSED_KIT_ROWS);
}

void ConfirmAction::openDeleteArrangerTrack(Output* output) {
	targetOutput = output;
	openCommon(Action::DELETE_ARRANGER_TRACK);
}

void ConfirmAction::openResetPerformanceFx() {
	openCommon(Action::RESET_PERFORMANCE_FX);
}

void ConfirmAction::openLoadPerformanceLayout() {
	openCommon(Action::LOAD_PERFORMANCE_LAYOUT);
}

void ConfirmAction::openLoadUnsavedSong() {
	openCommon(Action::LOAD_UNSAVED_SONG);
}

char const* ConfirmAction::getTitle() {
	bool oled = display->haveOLED();
	switch (pendingAction) {
	case Action::DELETE_SESSION_CLIP:
		return oled ? "Delete clip?" : "DELC";
	case Action::DELETE_KIT_ROW:
		return oled ? "Delete kit row?" : "DELR";
	case Action::DELETE_UNUSED_KIT_ROWS:
		return oled ? "Delete unused?" : "DELU";
	case Action::DELETE_ARRANGER_TRACK:
		return oled ? "Delete track?" : "DELT";
	case Action::RESET_PERFORMANCE_FX:
		return oled ? "Reset all FX?" : "RSTF";
	case Action::LOAD_PERFORMANCE_LAYOUT:
		return oled ? "Load FX layout?" : "LDFX";
	case Action::LOAD_UNSAVED_SONG:
		return oled ? "Unsaved! Load?" : "UNSV";
	}
	return "";
}

std::span<char const*> ConfirmAction::getOptions() {
	bool oled = display->haveOLED();
	static char const* options[2];
	options[0] = oled ? "Cancel" : "NO";
	switch (pendingAction) {
	case Action::DELETE_SESSION_CLIP:
		options[1] = oled ? "Delete (no undo)" : "YES";
		break;
	case Action::DELETE_KIT_ROW:
		options[1] = oled ? "Delete (no undo)" : "YES";
		break;
	case Action::DELETE_UNUSED_KIT_ROWS:
		options[1] = oled ? "Delete (no undo)" : "YES";
		break;
	case Action::DELETE_ARRANGER_TRACK:
		options[1] = oled ? "Delete (no undo)" : "YES";
		break;
	case Action::RESET_PERFORMANCE_FX:
		options[1] = oled ? "Reset layout" : "YES";
		break;
	case Action::LOAD_PERFORMANCE_LAYOUT:
		options[1] = oled ? "Load (no undo)" : "YES";
		break;
	case Action::LOAD_UNSAVED_SONG:
		options[1] = oled ? "Discard & load" : "YES";
		break;
	}
	return {options, 2};
}

bool ConfirmAction::acceptCurrentOption() {
	Action action = pendingAction;
	int32_t picked = currentOption;
	Clip* clip = targetClip;
	InstrumentClip* instClip = targetInstrumentClip;
	Output* output = targetOutput;
	int32_t rowIndex = targetRowIndex;
	int32_t yDisp = targetYDisplay;

	targetClip = nullptr;
	targetInstrumentClip = nullptr;
	targetOutput = nullptr;
	targetRowIndex = -1;

	if (picked == 0) {
		return false; // Cancel: ContextMenu closes us
	}

	close();

	switch (action) {
	case Action::DELETE_SESSION_CLIP:
		if (clip != nullptr && currentSong != nullptr && currentSong->sessionClips.getIndexForClip(clip) >= 0) {
			sessionView.removeClip(clip, true);
		}
		break;
	case Action::DELETE_KIT_ROW:
		if (instClip != nullptr) {
			instrumentClipView.confirmDeleteKitRow(instClip, rowIndex, yDisp);
		}
		break;
	case Action::DELETE_UNUSED_KIT_ROWS:
		instrumentClipView.confirmDeleteUnusedKitRows();
		break;
	case Action::DELETE_ARRANGER_TRACK:
		if (output != nullptr) {
			arrangerView.confirmDeleteOutput(output);
		}
		break;
	case Action::RESET_PERFORMANCE_FX:
		performanceView.confirmResetPerformanceView();
		break;
	case Action::LOAD_PERFORMANCE_LAYOUT:
		performanceView.confirmLoadPerformanceLayout();
		break;
	case Action::LOAD_UNSAVED_SONG:
		loadSongUI.performLoad(true);
		break;
	}
	return true;
}

} // namespace deluge::gui::context_menu
