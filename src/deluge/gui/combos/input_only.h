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

// Include last, in a file whose input handling goes through gui/combos/input.h: from here on, reading a button
// directly doesn't compile, so every action this file reacts to has a gesture entry (command search lists it) and
// every other button test is a declared route (gui/combos/routes.h).
// No #pragma once: poisoning twice is harmless, and the pragma would be wrong for a file meant to come last.

#include "gui/combos/gesture_list.h"
#include "gui/combos/input.h"
#include "gui/combos/routes.h"

#pragma GCC poison isButtonPressed isShiftButtonPressed isAnyOfButtonsPressed
