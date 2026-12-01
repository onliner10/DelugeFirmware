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

#include "definitions.h"
#include "definitions_cxx.hpp"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/output.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "util/overloaded.h"
#include <utility>

namespace util {

namespace detail {

template <class F>
constexpr decltype(auto) asVisitor(F&& f) noexcept {
	return std::forward<F>(f);
}

template <class F1, class F2, class... Rest>
constexpr auto asVisitor(F1&& f1, F2&& f2, Rest&&... rest) {
	return Overloaded{std::forward<F1>(f1), std::forward<F2>(f2), std::forward<Rest>(rest)...};
}

} // namespace detail

/// Exhaustive, zero-overhead pattern match on a closed `Clip` hierarchy (`InstrumentClip` | `AudioClip`).
/// Compiles to a single `switch (clip.type)` without RTTI or manual `static_cast`s.
template <class... Fs>
inline decltype(auto) match(Clip& clip, Fs&&... fs) {
	decltype(auto) visitor = detail::asVisitor(std::forward<Fs>(fs)...);
	switch (clip.type) {
	case ClipType::INSTRUMENT:
		return visitor(static_cast<InstrumentClip&>(clip));
	case ClipType::AUDIO:
		return visitor(static_cast<AudioClip&>(clip));
	}
	FREEZE_WITH_ERROR("MTCH");
	__builtin_trap();
}

template <class... Fs>
inline decltype(auto) match(Clip const& clip, Fs&&... fs) {
	decltype(auto) visitor = detail::asVisitor(std::forward<Fs>(fs)...);
	switch (clip.type) {
	case ClipType::INSTRUMENT:
		return visitor(static_cast<InstrumentClip const&>(clip));
	case ClipType::AUDIO:
		return visitor(static_cast<AudioClip const&>(clip));
	}
	FREEZE_WITH_ERROR("MTCH");
	__builtin_trap();
}

/// Exhaustive, zero-overhead pattern match on a closed `Output` hierarchy
/// (`SoundInstrument` | `Kit` | `MIDIInstrument` | `CVInstrument` | `AudioOutput`).
template <class... Fs>
inline decltype(auto) match(Output& output, Fs&&... fs) {
	decltype(auto) visitor = detail::asVisitor(std::forward<Fs>(fs)...);
	switch (output.type) {
	case OutputType::SYNTH:
		return visitor(static_cast<SoundInstrument&>(output));
	case OutputType::KIT:
		return visitor(static_cast<Kit&>(output));
	case OutputType::MIDI_OUT:
		return visitor(static_cast<MIDIInstrument&>(output));
	case OutputType::CV:
		return visitor(static_cast<CVInstrument&>(output));
	case OutputType::AUDIO:
		return visitor(static_cast<AudioOutput&>(output));
	case OutputType::NONE:
		break;
	}
	FREEZE_WITH_ERROR("MTCH");
	__builtin_trap();
}

template <class... Fs>
inline decltype(auto) match(Output const& output, Fs&&... fs) {
	decltype(auto) visitor = detail::asVisitor(std::forward<Fs>(fs)...);
	switch (output.type) {
	case OutputType::SYNTH:
		return visitor(static_cast<SoundInstrument const&>(output));
	case OutputType::KIT:
		return visitor(static_cast<Kit const&>(output));
	case OutputType::MIDI_OUT:
		return visitor(static_cast<MIDIInstrument const&>(output));
	case OutputType::CV:
		return visitor(static_cast<CVInstrument const&>(output));
	case OutputType::AUDIO:
		return visitor(static_cast<AudioOutput const&>(output));
	case OutputType::NONE:
		break;
	}
	FREEZE_WITH_ERROR("MTCH");
	__builtin_trap();
}

/// Exhaustive, zero-overhead pattern match on a closed `Drum` hierarchy (`SoundDrum` | `MIDIDrum` | `GateDrum`).
template <class... Fs>
inline decltype(auto) match(Drum& drum, Fs&&... fs) {
	decltype(auto) visitor = detail::asVisitor(std::forward<Fs>(fs)...);
	switch (drum.type) {
	case DrumType::SOUND:
		return visitor(static_cast<SoundDrum&>(drum));
	case DrumType::MIDI:
		return visitor(static_cast<MIDIDrum&>(drum));
	case DrumType::GATE:
		return visitor(static_cast<GateDrum&>(drum));
	}
	FREEZE_WITH_ERROR("MTCH");
	__builtin_trap();
}

template <class... Fs>
inline decltype(auto) match(Drum const& drum, Fs&&... fs) {
	decltype(auto) visitor = detail::asVisitor(std::forward<Fs>(fs)...);
	switch (drum.type) {
	case DrumType::SOUND:
		return visitor(static_cast<SoundDrum const&>(drum));
	case DrumType::MIDI:
		return visitor(static_cast<MIDIDrum const&>(drum));
	case DrumType::GATE:
		return visitor(static_cast<GateDrum const&>(drum));
	}
	FREEZE_WITH_ERROR("MTCH");
	__builtin_trap();
}

} // namespace util
