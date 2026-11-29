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

#include "gui/combos/input.h"

/// Button tests that aren't actions (gui/combos/input.h: Route): passing a press on, a held button that stops an
/// action, what's shown while a button is held. Everything a view does on a button that isn't here is a gesture in
/// gesture_list.h, so command search lists it. Keep this list short: a route that makes something happen is a gesture
/// that command search is missing.
// clang-format off
namespace deluge::gui::combos::route {

namespace rbtn = deluge::hid::button;

} // namespace deluge::gui::combos::route
// clang-format on
