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

#include <utility>

namespace util {

/// RAII guard that temporarily sets `target` to a new value (or captures its current value) and
/// unconditionally restores the saved value when leaving scope — making forgotten restoration on
/// early returns impossible.
template <typename T>
class [[nodiscard]] ScopedValue {
public:
	explicit ScopedValue(T& target) : target_(target), saved_(target) {}

	template <typename U>
	ScopedValue(T& target, U&& newValue) : target_(target), saved_(std::exchange(target, std::forward<U>(newValue))) {}

	ScopedValue(ScopedValue const&) = delete;
	ScopedValue& operator=(ScopedValue const&) = delete;
	ScopedValue(ScopedValue&&) = delete;
	ScopedValue& operator=(ScopedValue&&) = delete;

	~ScopedValue() { target_ = std::move(saved_); }

	[[nodiscard]] T const& saved() const noexcept { return saved_; }

private:
	T& target_;
	T saved_;
};

template <typename T>
ScopedValue(T&) -> ScopedValue<T>;

template <typename T, typename U>
ScopedValue(T&, U&&) -> ScopedValue<T>;

} // namespace util
