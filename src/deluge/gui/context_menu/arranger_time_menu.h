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

namespace deluge::gui::context_menu {

/// Select with a time selection in the arranger: what can be done with it. Select picks, Back leaves.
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
	char switchText[24]{};
	char deleteText[24]{};
};

extern ArrangerTimeMenu arrangerTimeMenu;
} // namespace deluge::gui::context_menu
