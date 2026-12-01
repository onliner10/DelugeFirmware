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

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace util {

/// A zero-overhead strongly-typed index guaranteed to be in [0, Limit).
///
/// Cannot be default-constructed or created from an unchecked integer; callers must go through:
///   - `literal<V>()` (compile-time checked via `requires (V < Limit)`),
///   - `tryFrom(v)` (returns `std::optional<BoundedIndex>`), or
///   - `all()` (range-based iteration over all valid indices [0, Limit)).
///
/// Combined with `IndexedArray<T, Index>`, indexing with a raw integer (such as an unvalidated XML value
/// or a sentinel like 255 / -1 / 128) or with a different domain's index becomes a compile-time error.
template <typename Tag, std::size_t Limit, std::unsigned_integral Rep = std::uint8_t>
requires(Limit > 0 && Limit - 1 <= static_cast<std::size_t>(static_cast<Rep>(-1)))
class BoundedIndex {
public:
	using tag_type = Tag;
	using value_type = Rep;
	static constexpr std::size_t kLimit = Limit;

	BoundedIndex() = delete;

	template <std::size_t V>
	requires(V < Limit)
	[[nodiscard]] static consteval BoundedIndex literal() noexcept {
		return BoundedIndex{static_cast<Rep>(V)};
	}

	template <std::integral Int>
	[[nodiscard]] static constexpr std::optional<BoundedIndex> tryFrom(Int value) noexcept {
		if (std::cmp_greater_equal(value, 0) && std::cmp_less(value, Limit)) {
			return BoundedIndex{static_cast<Rep>(value)};
		}
		return std::nullopt;
	}

	[[nodiscard]] constexpr Rep raw() const noexcept { return value_; }
	[[nodiscard]] constexpr std::size_t index() const noexcept { return static_cast<std::size_t>(value_); }

	constexpr bool operator==(BoundedIndex const&) const noexcept = default;
	constexpr auto operator<=>(BoundedIndex const&) const noexcept = default;

	class Iterator {
	public:
		constexpr explicit Iterator(std::size_t pos) noexcept : pos_(pos) {}
		[[nodiscard]] constexpr BoundedIndex operator*() const noexcept { return BoundedIndex{static_cast<Rep>(pos_)}; }
		constexpr Iterator& operator++() noexcept {
			++pos_;
			return *this;
		}
		constexpr bool operator==(Iterator const&) const noexcept = default;

	private:
		std::size_t pos_;
	};

	struct Range {
		[[nodiscard]] constexpr Iterator begin() const noexcept { return Iterator{0}; }
		[[nodiscard]] constexpr Iterator end() const noexcept { return Iterator{Limit}; }
	};

	/// Iterates over every valid index in [0, Limit) without ever producing an out-of-range value.
	[[nodiscard]] static constexpr Range all() noexcept { return {}; }

private:
	template <typename Index, typename Index::value_type Sentinel>
	friend class OptionalBoundedIndex;

	constexpr explicit BoundedIndex(Rep value) noexcept : value_(value) {}
	Rep value_;
};

/// Zero-overhead 1-byte optional for `BoundedIndex` using a niche sentinel value outside [0, Limit)
/// (analogous to Rust's `Option<NonMaxU8>`).
///
/// Guarantees `sizeof(OptionalBoundedIndex<Index>) == sizeof(Index::value_type)` while still
/// preventing direct array indexing or accidental arithmetic on sentinel values at compile time.
template <typename Index, typename Index::value_type Sentinel = static_cast<typename Index::value_type>(-1)>
class OptionalBoundedIndex {
	static_assert(Sentinel >= Index::kLimit, "OptionalBoundedIndex sentinel must not collide with valid [0, kLimit)");

public:
	using index_type = Index;
	using value_type = typename Index::value_type;
	static constexpr value_type kSentinel = Sentinel;

	constexpr OptionalBoundedIndex() noexcept = default;
	constexpr OptionalBoundedIndex(std::nullopt_t) noexcept : value_(Sentinel) {}
	constexpr OptionalBoundedIndex(Index idx) noexcept : value_(idx.raw()) {}
	constexpr OptionalBoundedIndex(std::optional<Index> opt) noexcept : value_(opt ? opt->raw() : Sentinel) {}

	template <std::integral Int>
	[[nodiscard]] static constexpr OptionalBoundedIndex tryFrom(Int value) noexcept {
		if (auto idx = Index::tryFrom(value)) {
			return OptionalBoundedIndex{*idx};
		}
		return std::nullopt;
	}

	[[nodiscard]] constexpr bool has_value() const noexcept { return value_ < Index::kLimit; }
	[[nodiscard]] constexpr explicit operator bool() const noexcept { return has_value(); }

	/// Caller must check `has_value()` first (just like `std::optional::operator*`).
	[[nodiscard]] constexpr Index operator*() const noexcept { return Index{value_}; }
	[[nodiscard]] constexpr Index value() const noexcept { return Index{value_}; }
	[[nodiscard]] constexpr Index value_or(Index fallback) const noexcept {
		return has_value() ? Index{value_} : fallback;
	}
	[[nodiscard]] constexpr value_type raw() const noexcept { return value_; }

	template <class F>
	requires std::invocable<F, Index> && (!std::is_void_v<std::invoke_result_t<F, Index>>)
	[[nodiscard]] constexpr auto transform(F&& f) const {
		using Value = std::remove_cvref_t<std::invoke_result_t<F, Index>>;
		if (has_value()) {
			return std::optional<Value>(std::invoke(std::forward<F>(f), Index{value_}));
		}
		return std::optional<Value>{std::nullopt};
	}

	template <class F>
	requires std::invocable<F, Index>
	constexpr void ifPresent(F&& f) const {
		if (has_value()) {
			std::invoke(std::forward<F>(f), Index{value_});
		}
	}

	constexpr void reset() noexcept { value_ = Sentinel; }

	constexpr bool operator==(OptionalBoundedIndex const&) const noexcept = default;
	constexpr bool operator==(std::nullopt_t) const noexcept { return !has_value(); }
	constexpr bool operator==(Index rhs) const noexcept { return value_ == rhs.raw(); }

private:
	value_type value_{Sentinel};
};

/// Fixed-size array that can ONLY be indexed by its matching `BoundedIndex` type.
/// Raw integers (`int`, `uint8_t`, `size_t`), `OptionalBoundedIndex`, and other `BoundedIndex` tags
/// are rejected at compile time.
template <typename T, typename Index>
class IndexedArray {
public:
	using value_type = T;
	using index_type = Index;
	static constexpr std::size_t kSize = Index::kLimit;

	[[nodiscard]] constexpr T& operator[](Index i) noexcept { return data_[i.index()]; }
	[[nodiscard]] constexpr T const& operator[](Index i) const noexcept { return data_[i.index()]; }

	// Explicitly delete unchecked integer indexing for a clear compile error message.
	template <std::integral Int>
	T& operator[](Int) = delete;
	template <std::integral Int>
	T const& operator[](Int) const = delete;

	[[nodiscard]] constexpr auto begin() noexcept { return data_.begin(); }
	[[nodiscard]] constexpr auto end() noexcept { return data_.end(); }
	[[nodiscard]] constexpr auto begin() const noexcept { return data_.begin(); }
	[[nodiscard]] constexpr auto end() const noexcept { return data_.end(); }
	[[nodiscard]] constexpr std::size_t size() const noexcept { return kSize; }
	[[nodiscard]] constexpr T* data() noexcept { return data_.data(); }
	[[nodiscard]] constexpr T const* data() const noexcept { return data_.data(); }
	[[nodiscard]] constexpr std::span<T, kSize> span() noexcept { return data_; }
	[[nodiscard]] constexpr std::span<T const, kSize> span() const noexcept { return data_; }

	constexpr void fill(T const& value) { data_.fill(value); }

	constexpr bool operator==(IndexedArray const& other) const
	requires std::equality_comparable<T>
	{
		return data_ == other.data_;
	}

private:
	std::array<T, kSize> data_{};
};

/// Fixed-size array that can ONLY be indexed by its exact enum type `Enum`.
/// Rejects raw integers and unrelated enums at compile time with zero runtime overhead.
template <typename T, typename Enum, std::size_t Count>
requires(std::is_enum_v<Enum> && Count > 0)
class EnumIndexedArray {
public:
	using value_type = T;
	using index_type = Enum;
	static constexpr std::size_t kSize = Count;

	[[nodiscard]] constexpr T& operator[](Enum e) noexcept { return data_[static_cast<std::size_t>(e)]; }
	[[nodiscard]] constexpr T const& operator[](Enum e) const noexcept { return data_[static_cast<std::size_t>(e)]; }

	template <std::integral Int>
	T& operator[](Int) = delete;
	template <std::integral Int>
	T const& operator[](Int) const = delete;

	[[nodiscard]] constexpr auto begin() noexcept { return data_.begin(); }
	[[nodiscard]] constexpr auto end() noexcept { return data_.end(); }
	[[nodiscard]] constexpr auto begin() const noexcept { return data_.begin(); }
	[[nodiscard]] constexpr auto end() const noexcept { return data_.end(); }
	[[nodiscard]] constexpr std::size_t size() const noexcept { return kSize; }
	[[nodiscard]] constexpr T* data() noexcept { return data_.data(); }
	[[nodiscard]] constexpr T const* data() const noexcept { return data_.data(); }
	[[nodiscard]] constexpr std::span<T, kSize> span() noexcept { return data_; }
	[[nodiscard]] constexpr std::span<T const, kSize> span() const noexcept { return data_; }

	constexpr void fill(T const& value) { data_.fill(value); }

	constexpr bool operator==(EnumIndexedArray const& other) const
	requires std::equality_comparable<T>
	{
		return data_ == other.data_;
	}

private:
	std::array<T, kSize> data_{};
};

} // namespace util
