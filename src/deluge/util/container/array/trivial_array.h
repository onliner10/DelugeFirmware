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

#include "util/container/array/ordered_resizeable_array.h"
#include "util/container/array/resizeable_array.h"
#include <cstdint>
#include <type_traits>

/// Type-safe zero-overhead wrapper over `ResizeableArray` for trivially copyable element types.
///
/// `ResizeableArray` moves, clones, and erases elements via raw `memcpy`/`memmove` without invoking constructors or
/// destructors. Constraining `T` to `std::is_trivially_copyable_v<T>` makes storing non-trivial types (such as types
/// with destructors, `String`, virtual tables, or owning handles) a compile-time error while keeping all allocation and
/// ring-buffer logic in the non-template `ResizeableArray` base (zero code bloat).
template <typename T>
requires std::is_trivially_copyable_v<T>
class TrivialArray : public ResizeableArray {
public:
	using value_type = T;

	explicit TrivialArray(int32_t maxNumEmptySpacesToKeep = 16, int32_t numExtraSpacesToAllocate = 15)
	    : ResizeableArray(sizeof(T), maxNumEmptySpacesToKeep, numExtraSpacesToAllocate) {}

	/// Unchecked typed pointer to element at `index`, using the compile-time constant `sizeof(T)` stride.
	[[gnu::always_inline]] [[nodiscard]] inline T* elementAtUnchecked(int32_t index) noexcept {
		int32_t absoluteIndex = index + memoryStart;
		if (absoluteIndex >= memorySize) {
			absoluteIndex -= memorySize;
		}
		return static_cast<T*>(memory) + absoluteIndex;
	}

	[[gnu::always_inline]] [[nodiscard]] inline T const* elementAtUnchecked(int32_t index) const noexcept {
		int32_t absoluteIndex = index + memoryStart;
		if (absoluteIndex >= memorySize) {
			absoluteIndex -= memorySize;
		}
		return static_cast<T const*>(memory) + absoluteIndex;
	}

	/// Bounds-checked typed pointer to element at `index`, or `nullptr` if out of range.
	[[nodiscard]] inline T* getElement(int32_t index) noexcept {
		if (index < 0 || index >= numElements) {
			return nullptr;
		}
		return elementAtUnchecked(index);
	}

	[[nodiscard]] inline T const* getElement(int32_t index) const noexcept {
		if (index < 0 || index >= numElements) {
			return nullptr;
		}
		return elementAtUnchecked(index);
	}

	[[nodiscard]] inline T* getFirst() noexcept { return getElement(0); }
	[[nodiscard]] inline T const* getFirst() const noexcept { return getElement(0); }

	[[nodiscard]] inline T* getLast() noexcept { return getElement(numElements - 1); }
	[[nodiscard]] inline T const* getLast() const noexcept { return getElement(numElements - 1); }

	[[gnu::always_inline]] [[nodiscard]] inline T& operator[](int32_t index) noexcept {
		return *elementAtUnchecked(index);
	}

	[[gnu::always_inline]] [[nodiscard]] inline T const& operator[](int32_t index) const noexcept {
		return *elementAtUnchecked(index);
	}

	[[nodiscard]] inline Error insertValueAtIndex(T const& value, int32_t index) {
		Error error = insertAtIndex(index);
		if (error != Error::NONE) {
			return error;
		}
		*elementAtUnchecked(index) = value;
		return Error::NONE;
	}

	[[nodiscard]] inline Error pushBack(T const& value) { return insertValueAtIndex(value, numElements); }

	inline void setValueAtIndex(T const& value, int32_t index) noexcept { *elementAtUnchecked(index) = value; }
};

/// Type-safe zero-overhead wrapper over `OrderedResizeableArrayWith32bitKey` for trivially copyable element types
/// whose leading 32 bits store the signed sort key (e.g. `Positionable` subclasses `Note`, `ClipInstance`,
/// `ParamNode`).
template <typename T>
requires(std::is_trivially_copyable_v<T> && sizeof(T) >= sizeof(int32_t))
class OrderedArray : public OrderedResizeableArrayWith32bitKey {
public:
	using value_type = T;

	explicit OrderedArray(int32_t maxNumEmptySpacesToKeep = 16, int32_t numExtraSpacesToAllocate = 15)
	    : OrderedResizeableArrayWith32bitKey(sizeof(T), maxNumEmptySpacesToKeep, numExtraSpacesToAllocate) {}

	/// Unchecked typed pointer to element at `index`, using the compile-time constant `sizeof(T)` stride.
	[[gnu::always_inline]] [[nodiscard]] inline T* elementAtUnchecked(int32_t index) noexcept {
		int32_t absoluteIndex = index + memoryStart;
		if (absoluteIndex >= memorySize) {
			absoluteIndex -= memorySize;
		}
		return static_cast<T*>(memory) + absoluteIndex;
	}

	[[gnu::always_inline]] [[nodiscard]] inline T const* elementAtUnchecked(int32_t index) const noexcept {
		int32_t absoluteIndex = index + memoryStart;
		if (absoluteIndex >= memorySize) {
			absoluteIndex -= memorySize;
		}
		return static_cast<T const*>(memory) + absoluteIndex;
	}

	/// Bounds-checked typed pointer to element at `index`, or `nullptr` if out of range.
	/// Kept out of line, as the per-type getElement() of NoteVector, ClipInstanceVector and ParamNodeVector were before
	/// this wrapper: inlined, GCC sees the nullptr path in every caller that indexes in range without a null check
	/// (loops over 0..getNumElements()) and -Werror=null-dereference fails the Release build.
	[[gnu::noinline]] [[nodiscard]] T* getElement(int32_t index) noexcept {
		if (index < 0 || index >= numElements) {
			return nullptr;
		}
		return elementAtUnchecked(index);
	}

	[[gnu::noinline]] [[nodiscard]] T const* getElement(int32_t index) const noexcept {
		if (index < 0 || index >= numElements) {
			return nullptr;
		}
		return elementAtUnchecked(index);
	}

	[[nodiscard]] inline T* getFirst() noexcept { return getElement(0); }
	[[nodiscard]] inline T const* getFirst() const noexcept { return getElement(0); }

	[[nodiscard]] inline T* getLast() noexcept { return getElement(numElements - 1); }
	[[nodiscard]] inline T const* getLast() const noexcept { return getElement(numElements - 1); }

	[[gnu::always_inline]] [[nodiscard]] inline T& operator[](int32_t index) noexcept {
		return *elementAtUnchecked(index);
	}

	[[gnu::always_inline]] [[nodiscard]] inline T const& operator[](int32_t index) const noexcept {
		return *elementAtUnchecked(index);
	}
};
