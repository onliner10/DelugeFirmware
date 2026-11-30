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
#include "util/bounded_index.h"

struct SectionIdTag {};

/// Strongly-typed section index guaranteed to be in [0, kMaxNumSections).
/// Sentinel values such as 255 (arrangement-only clip / REALLY_OUT_OF_RANGE) and 254 (SECTION_OUT_OF_RANGE)
/// cannot be represented as a SectionId and are rejected by SectionId::tryFrom().
using SectionId = util::BoundedIndex<SectionIdTag, kMaxNumSections>;

struct SessionMacroTag {};
/// Strongly-typed session macro slot index guaranteed to be in [0, 8).
/// Rejects -1 ("no macro selected") and out-of-range row/pad coordinates at compile time.
using SessionMacroId = util::BoundedIndex<SessionMacroTag, 8>;
