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
#include <cstdint>
#include <optional>

struct MidiChannelTag {};
/// Strongly-typed MIDI channel guaranteed to be in [0, 16).
/// Rejects MPE zone constants (16, 17), CC/PC encodings (64+, 128), and MIDI_CHANNEL_NONE (255).
using MidiChannel = util::BoundedIndex<MidiChannelTag, 16>;

struct MPEZoneTag {};
/// Strongly-typed MPE zone index guaranteed to be in [0, 2) (lower=0, upper=1).
using MPEZoneId = util::BoundedIndex<MPEZoneTag, 2>;

struct Midi7BitTag {};
/// Strongly-typed 7-bit MIDI data value guaranteed to be in [0, 128) (bank, sub-bank, program change, etc.).
using Midi7Bit = util::BoundedIndex<Midi7BitTag, 128>;
/// Zero-overhead 1-byte optional 7-bit MIDI value using sentinel 128 ("none").
using OptionalMidi7Bit = util::OptionalBoundedIndex<Midi7Bit, 128>;

/// Converts a `LearnedMIDI::channelOrZone` value to an `MPEZoneId` iff it is an MPE zone (16 or 17).
/// Plain channels (0..15), CC/PC-encoded channels (64+), and MIDI_CHANNEL_NONE (255) return std::nullopt.
[[nodiscard]] constexpr std::optional<MPEZoneId> mpeZoneFromChannelOrZone(int32_t channelOrZone) noexcept {
	return MPEZoneId::tryFrom(channelOrZone - MIDI_CHANNEL_MPE_LOWER_ZONE);
}
