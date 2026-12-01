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
#include <concepts>
#include <cstddef>
#include <functional>
#include <optional>
#include <type_traits>
#include <utility>

namespace util {

template <class T>
class Maybe;

namespace detail {
template <class T>
inline constexpr bool is_maybe_or_optional_v = false;
template <class U>
inline constexpr bool is_maybe_or_optional_v<Maybe<U>> = true;
template <class U>
inline constexpr bool is_maybe_or_optional_v<std::optional<U>> = true;
} // namespace detail

/// Says whether a T is really a U (U derives from T), for Maybe<T>::as<U>(). Specialise it next to the types, e.g.
/// `template <> struct KindOf<InstrumentClip, Clip> { static bool is(Clip const& c); };`. There's no default, so a
/// downcast nobody taught it is a compile error rather than an unchecked static_cast.
template <class U, class T>
struct KindOf;

/// A pointer that may be null and can only be used after you've looked. It has no operator->: test it first
/// (`if (auto clip = currentInstrumentClip()) { (*clip).foo(); }`), use monadic helpers (`and_then`, `transform`,
/// `ifPresent`) to receive a guaranteed non-null `T&`, or say you know it's there with `*`, which freezes with an
/// error instead of reading through null. `orNull()` hands the raw pointer to code that already checks it.
///
/// Zero overhead: it's one pointer, and everything is inline.
template <class T>
class [[nodiscard]] Maybe {
public:
	constexpr Maybe() = default;
	/// From a pointer that may be null: wrapping is always safe, it is unwrapping that has to look
	constexpr Maybe(T* p) : p_(p) {} // NOLINT(google-explicit-constructor)

	/// A Maybe<Derived> is a Maybe<Base>.
	template <class D>
	requires(std::is_convertible_v<D*, T*> && !std::is_same_v<D, T>)
	constexpr Maybe(Maybe<D> other) : p_(other.orNull()) {} // NOLINT(google-explicit-constructor)

	constexpr explicit operator bool() const { return p_ != nullptr; }

	/// The object, which must be there: freezes with an error (MAYB) if it isn't, rather than read through null.
	/// A freeze can be continued from on the device, but there's no object to hand back, so that's a trap (the
	/// fault handler reports it) instead of a read of whatever sits at the null page.
	T& operator*() const {
		if (p_ == nullptr) [[unlikely]] {
			FREEZE_WITH_ERROR("MAYB");
			__builtin_trap();
		}
		return *p_;
	}

	/// The raw pointer, null if there isn't one. For handing to code that takes a pointer and checks it.
	[[nodiscard]] constexpr T* orNull() const { return p_; }

	/// Is this exactly that object (a null `other` matches an empty Maybe)? Any pointer along T's inheritance chain
	template <class U>
	requires(std::is_convertible_v<T*, U const*> || std::is_convertible_v<U*, T const*>)
	constexpr bool operator==(U const* other) const {
		if constexpr (std::is_convertible_v<T*, U const*>) {
			return static_cast<U const*>(p_) == other;
		}
		else {
			return p_ == static_cast<T const*>(other);
		}
	}
	constexpr bool operator==(std::nullptr_t) const { return p_ == nullptr; }

	/// The same object as a U, if it is one: upcasts always work, downcasts ask KindOf<U, T>.
	template <class U>
	requires(std::is_convertible_v<T*, U*> || std::is_base_of_v<T, U>) // Only along an inheritance chain
	[[nodiscard]] Maybe<U> as() const {
		if constexpr (std::is_convertible_v<T*, U*>) {
			return Maybe<U>(p_);
		}
		else {
			if (p_ != nullptr && KindOf<U, T>::is(*p_)) {
				return Maybe<U>(static_cast<U*>(p_));
			}
			return Maybe<U>();
		}
	}

	/// Chains a fallible lookup/computation returning `Maybe<U>` or `std::optional<U>`.
	template <class F>
	requires std::invocable<F, T&> && detail::is_maybe_or_optional_v<std::remove_cvref_t<std::invoke_result_t<F, T&>>>
	[[nodiscard]] constexpr auto and_then(F&& f) const {
		using Result = std::remove_cvref_t<std::invoke_result_t<F, T&>>;
		if (p_ != nullptr) {
			return std::invoke(std::forward<F>(f), *p_);
		}
		return Result{};
	}

	/// Maps the contained object if present. Returning an lvalue reference `U&` yields `Maybe<U>`;
	/// returning a value `V` yields `std::optional<V>`.
	template <class F>
	requires std::invocable<F, T&> && (!std::is_void_v<std::invoke_result_t<F, T&>>)
	[[nodiscard]] constexpr auto transform(F&& f) const {
		using RawResult = std::invoke_result_t<F, T&>;
		if constexpr (std::is_lvalue_reference_v<RawResult>) {
			using Target = std::remove_reference_t<RawResult>;
			if (p_ != nullptr) {
				return Maybe<Target>(&std::invoke(std::forward<F>(f), *p_));
			}
			return Maybe<Target>{};
		}
		else {
			using Value = std::remove_cvref_t<RawResult>;
			if (p_ != nullptr) {
				return std::optional<Value>(std::invoke(std::forward<F>(f), *p_));
			}
			return std::optional<Value>{std::nullopt};
		}
	}

	/// Returns `*this` if present, otherwise invokes `f()` to obtain a fallback `Maybe<T>`.
	template <class F>
	requires std::invocable<F> && std::convertible_to<std::invoke_result_t<F>, Maybe<T>>
	[[nodiscard]] constexpr Maybe<T> or_else(F&& f) const {
		if (p_ != nullptr) {
			return *this;
		}
		return std::invoke(std::forward<F>(f));
	}

	/// Runs `f(T&)` with a guaranteed non-null reference if present; does nothing when empty.
	template <class F>
	requires std::invocable<F, T&>
	constexpr void ifPresent(F&& f) const {
		if (p_ != nullptr) {
			std::invoke(std::forward<F>(f), *p_);
		}
	}

	/// No operator->: `maybe->x` is the bug this type exists to stop.
	T* operator->() const = delete;

private:
	T* p_ = nullptr;
};

} // namespace util

using util::Maybe;
