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
#include "model/song/arranger_parts.h"

class Output;

namespace deluge::gui::context_menu {

/// Select menu in the arranger: actions on the active time selection, or arrangement-wide actions (Select screen,
/// Parts, Versions A/B, Jump to start, Clear) when opened from the Song menu without a selection.
class ArrangerTimeMenu final : public ContextMenu {
public:
	ArrangerTimeMenu() = default;
	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool acceptCurrentOption() override;
	bool isCurrentOptionAvailable() override;
	bool canSeeViewUnderneath() override { return true; }

private:
	char title[32]{};
	char moveText[28]{};
	char copyText[28]{};
	char switchText[24]{};
	char deleteText[24]{};
};

/// Scrollable list of all named parts in the song: picking one selects and scrolls directly to it.
class ArrangerPartsMenu final : public ContextMenu {
public:
	ArrangerPartsMenu() = default;
	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool setupAndCheckAvailability() override;
	bool acceptCurrentOption() override;
	bool canSeeViewUnderneath() override { return true; }

private:
	char labels[ArrangerParts::kMaxParts][36]{};
	char const* optionPtrs[ArrangerParts::kMaxParts]{};
};

/// Confirmation prompt for destructive / irreversible arranger actions (deleting an A/B version, clearing all clips).
/// Defaults to "Cancel" so an accidental double-click of Select is always safe.
class ArrangerConfirmMenu final : public ContextMenu {
public:
	enum class Action { DELETE_VERSION, CLEAR_ARRANGEMENT };

	ArrangerConfirmMenu() = default;
	void open(Action action);
	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool acceptCurrentOption() override;
	bool canSeeViewUnderneath() override { return true; }

private:
	Action pendingAction = Action::DELETE_VERSION;
	char title[32]{};
};

/// Context menu for a single clip instance (hold a clip instance pad in the arranger and press Select).
class ArrangerInstanceMenu final : public ContextMenu {
public:
	ArrangerInstanceMenu() = default;
	void open(Output* output, int32_t instancePos, int32_t splitPos, int8_t yDisplay);
	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool isCurrentOptionAvailable() override;
	bool acceptCurrentOption() override;
	bool canSeeViewUnderneath() override { return true; }

private:
	Output* targetOutput = nullptr;
	int32_t targetPos = 0;
	int32_t targetSplitPos = 0;
	int8_t targetY = 0;
	char title[32]{};
};

extern ArrangerTimeMenu arrangerTimeMenu;
extern ArrangerPartsMenu arrangerPartsMenu;
extern ArrangerConfirmMenu arrangerConfirmMenu;
extern ArrangerInstanceMenu arrangerInstanceMenu;

} // namespace deluge::gui::context_menu
