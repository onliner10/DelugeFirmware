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

/// RAII guard for a static boolean lock flag whose underlying state is private to the guard.
/// Because the flag cannot be written directly, every acquisition is guaranteed to restore the
/// previous state on scope exit — including nested acquisitions and early error returns.
/// Zero overhead: compiles to a single 1-byte static bool in .bss and a load/store on entry/exit.
template <typename Tag>
class [[nodiscard]] ScopedFlagLock {
public:
	ScopedFlagLock() noexcept : previous_(std::exchange(locked_, true)) {}
	~ScopedFlagLock() noexcept { locked_ = previous_; }

	ScopedFlagLock(ScopedFlagLock const&) = delete;
	ScopedFlagLock& operator=(ScopedFlagLock const&) = delete;
	ScopedFlagLock(ScopedFlagLock&&) = delete;
	ScopedFlagLock& operator=(ScopedFlagLock&&) = delete;

	[[nodiscard]] static bool isLocked() noexcept { return locked_; }

private:
	inline static bool locked_ = false;
	bool previous_;
};

} // namespace util
