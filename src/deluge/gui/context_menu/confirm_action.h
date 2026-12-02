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

#include "gui/context_menu/context_menu.h"
#include <cstdint>

class Clip;
class InstrumentClip;
class Output;

namespace deluge::gui::context_menu {

/// Confirmation prompt for destructive or irreversible actions (deleting clips/kit rows/tracks, resetting/loading
/// performance FX, loading a song over unsaved work). Defaults to "Cancel" so an accidental press of Select is always
/// safe.
class ConfirmAction final : public ContextMenu {
public:
	enum class Action : uint8_t {
		DELETE_SESSION_CLIP,
		DELETE_KIT_ROW,
		DELETE_UNUSED_KIT_ROWS,
		DELETE_ARRANGER_TRACK,
		RESET_PERFORMANCE_FX,
		LOAD_PERFORMANCE_LAYOUT,
		LOAD_UNSAVED_SONG,
	};

	ConfirmAction() = default;

	void openDeleteClip(Clip* clip);
	void openDeleteKitRow(InstrumentClip* clip, int32_t noteRowIndex, int32_t yDisplay);
	void openDeleteUnusedKitRows();
	void openDeleteArrangerTrack(Output* output);
	void openResetPerformanceFx();
	void openLoadPerformanceLayout();
	void openLoadUnsavedSong();

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool acceptCurrentOption() override;
	bool canSeeViewUnderneath() override { return true; }

private:
	void openCommon(Action action);

	Action pendingAction = Action::DELETE_SESSION_CLIP;
	Clip* targetClip = nullptr;
	InstrumentClip* targetInstrumentClip = nullptr;
	Output* targetOutput = nullptr;
	int32_t targetRowIndex = -1;
	int32_t targetYDisplay = 0;
};

extern ConfirmAction confirmAction;

} // namespace deluge::gui::context_menu
