/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/drum/drum_name.h"
#include <cstdint>
#include <string.h>

DrumName::DrumName(std::string_view newName) {
	next = nullptr;
	// Out of RAM the name is left empty. When Kits are swapped it can then only match a Drum with no name, which is a
	// Drum that would otherwise be among those left over and handed to unmatched NoteRows anyway
	(void)name.set(newName);
}

DrumName::~DrumName() {
	// TODO Auto-generated destructor stub
}
