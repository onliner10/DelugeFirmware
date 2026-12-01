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

#include "model/song/section_id.h"
#include "util/maybe.h"
#include "util/overloaded.h"
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

class Clip;
class Output;

enum SessionMacroKind : int8_t {
	NO_MACRO = 0,
	CLIP_LAUNCH,
	OUTPUT_CYCLE,
	SECTION,
	NUM_KINDS,
};

/// A session macro pad binding: empty, a Clip to launch, an Output to cycle, or a Section to arm.
/// Modeled as a sum type so the payload is always valid for the active kind (non-null Clip*/Output*, or in-range
/// SectionId) and takes half the RAM of storing all fields side by side.
class SessionMacro {
public:
	struct None {
		constexpr bool operator==(None const&) const noexcept = default;
	};
	struct ClipLaunch {
		Clip* clip;
		explicit constexpr ClipLaunch(Clip& c) noexcept : clip(&c) {}
		constexpr bool operator==(ClipLaunch const&) const noexcept = default;
	};
	struct OutputCycle {
		Output* output;
		explicit constexpr OutputCycle(Output& o) noexcept : output(&o) {}
		constexpr bool operator==(OutputCycle const&) const noexcept = default;
	};
	struct SectionLaunch {
		SectionId section;
		explicit constexpr SectionLaunch(SectionId s) noexcept : section(s) {}
		constexpr bool operator==(SectionLaunch const&) const noexcept = default;
	};

	using Value = std::variant<None, ClipLaunch, OutputCycle, SectionLaunch>;

	static_assert(std::is_same_v<std::variant_alternative_t<NO_MACRO, Value>, None>);
	static_assert(std::is_same_v<std::variant_alternative_t<CLIP_LAUNCH, Value>, ClipLaunch>);
	static_assert(std::is_same_v<std::variant_alternative_t<OUTPUT_CYCLE, Value>, OutputCycle>);
	static_assert(std::is_same_v<std::variant_alternative_t<SECTION, Value>, SectionLaunch>);
	static_assert(std::variant_size_v<Value> == NUM_KINDS);

	constexpr SessionMacro() noexcept = default;
	constexpr SessionMacro(None) noexcept : value_(None{}) {}
	constexpr SessionMacro(ClipLaunch v) noexcept : value_(v) {}
	constexpr SessionMacro(OutputCycle v) noexcept : value_(v) {}
	constexpr SessionMacro(SectionLaunch v) noexcept : value_(v) {}

	[[nodiscard]] static constexpr SessionMacro none() noexcept { return {}; }
	[[nodiscard]] static constexpr SessionMacro clipLaunch(Clip& clip) noexcept { return ClipLaunch{clip}; }
	[[nodiscard]] static constexpr SessionMacro outputCycle(Output& output) noexcept { return OutputCycle{output}; }
	[[nodiscard]] static constexpr SessionMacro sectionLaunch(SectionId section) noexcept {
		return SectionLaunch{section};
	}

	constexpr void clear() noexcept { value_ = None{}; }

	[[nodiscard]] constexpr bool isEmpty() const noexcept { return std::holds_alternative<None>(value_); }

	[[nodiscard]] constexpr SessionMacroKind kind() const noexcept {
		return static_cast<SessionMacroKind>(value_.index());
	}

	[[nodiscard]] constexpr Maybe<Clip> clip() const noexcept {
		if (auto const* c = std::get_if<ClipLaunch>(&value_)) {
			return Maybe<Clip>{c->clip};
		}
		return {};
	}

	[[nodiscard]] constexpr Maybe<Output> output() const noexcept {
		if (auto const* o = std::get_if<OutputCycle>(&value_)) {
			return Maybe<Output>{o->output};
		}
		return {};
	}

	[[nodiscard]] constexpr std::optional<SectionId> section() const noexcept {
		if (auto const* s = std::get_if<SectionLaunch>(&value_)) {
			return s->section;
		}
		return std::nullopt;
	}

	template <class... Fs>
	constexpr decltype(auto) visit(Fs&&... fs) const {
		if constexpr (sizeof...(Fs) == 1) {
			return std::visit((std::forward<Fs>(fs), ...), value_);
		}
		else {
			return std::visit(util::Overloaded{std::forward<Fs>(fs)...}, value_);
		}
	}

	template <class... Fs>
	constexpr decltype(auto) visit(Fs&&... fs) {
		if constexpr (sizeof...(Fs) == 1) {
			return std::visit((std::forward<Fs>(fs), ...), value_);
		}
		else {
			return std::visit(util::Overloaded{std::forward<Fs>(fs)...}, value_);
		}
	}

	constexpr bool operator==(SessionMacro const&) const noexcept = default;

private:
	Value value_{None{}};
};
