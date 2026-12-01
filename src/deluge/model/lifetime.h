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

#include "util/exceptions.h"
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

/// Checks that only cost time (Song::checkInvariants()): in debug and emulator builds, never in release ones
#if defined(ENABLE_TEXT_OUTPUT) && ENABLE_TEXT_OUTPUT
#define DELUGE_CHECK_INVARIANTS 1
#else
#define DELUGE_CHECK_INVARIANTS 0
#endif

#include <variant>

class Clip;
class Output;
class Drum;
class Song;
class Kit;

/// Lifetime of the song's Clips, Outputs and Drums, as far as the things that keep raw pointers to them need to know.
namespace lifetime {

inline uint32_t serialCounter = 0;

/// A number no other Clip or Output has had before (never 0)
inline uint32_t nextSerial() {
	uint32_t serial = ++serialCounter;
	if (serial == 0) {
		serial = ++serialCounter;
	}
	return serial;
}

/// Tells apart two objects that had the same address at different times: something that kept a pointer can compare
/// the serial it saw with the one the object at that address has now. Each object, copies included, gets its own.
class Serial {
public:
	Serial() : value_(nextSerial()) {}
	Serial(Serial const&) : value_(nextSerial()) {}
	Serial& operator=(Serial const&) { return *this; } // An object keeps its own
	~Serial() = default;
	[[nodiscard]] uint32_t value() const { return value_; }

private:
	uint32_t value_;
};

/// clip leaves the song (deleted, or kept only by the undo history)
struct ClipLeaving {
	Clip* clip;
	explicit constexpr ClipLeaving(Clip& c) noexcept : clip(&c) {}
};

/// output leaves the song's list of outputs (deleted, hibernated, or kept only by the undo history), or an output
/// that isn't in it is about to be deleted
struct OutputLeaving {
	Output* output;
	explicit constexpr OutputLeaving(Output& o) noexcept : output(&o) {}
};

/// output is being replaced in the song by replacement (preset or type change), then deleted or hibernated
struct OutputReplaced {
	Output* output;
	Output* replacement;
	constexpr OutputReplaced(Output& oldOutput, Output& newOutput) noexcept
	    : output(&oldOutput), replacement(&newOutput) {}
};

/// drum is leaving its kit, and is about to be deleted
struct DrumLeaving {
	Drum* drum;
	explicit constexpr DrumLeaving(Drum& d) noexcept : drum(&d) {}
};

using LifetimeEvent = std::variant<ClipLeaving, OutputLeaving, OutputReplaced, DrumLeaving>;

template <class T>
class Unattached;

/// Passkey for deleting a Clip, Output or Drum. Their destructors are protected or private (calling one elsewhere
/// doesn't compile); only the lifecycle code can make a key: the song (Song::retireClip() and friends, deleting
/// itself), a kit (Kit::retireDrum(), deleting itself), Clip (for Clip::cloneUnattached()) and Unattached<T>.
class LifetimeKey {
private:
	LifetimeKey() = default;
	friend class ::Song;
	friend class ::Kit;
	friend class ::Clip;
	template <class T>
	friend class Unattached;
	template <class T, class... Args>
	friend Unattached<T> makeUnattached(Args&&... args);
};

/// Runs the destructor and frees the memory (got from GeneralMemoryAllocator). Defined in model/song/song_lifetime.cpp
void destroy(Clip* clip, LifetimeKey key);
void destroy(Output* output, LifetimeKey key);
void destroy(Drum* drum, LifetimeKey key);

/// Owns a Clip, Output or Drum which isn't (yet) part of the song: just made, cloned or loaded. Deleted when this goes
/// out of scope, so an error path can just return. Once something in the song keeps it, release() hands it over
/// (the song deletes it from then on, through Song::retireClip() and friends).
template <class T>
class [[nodiscard]] Unattached {
public:
	Unattached() = default;
	Unattached(std::nullptr_t /*empty*/) {}
	/// Taking ownership of a raw pointer is lifecycle code's business
	Unattached(T* object, LifetimeKey /*key*/) : object_(object) {}
	Unattached(Unattached&& other) noexcept : object_(other.release()) {}
	template <class U>
	requires std::is_convertible_v<U*, T*>
	Unattached(Unattached<U>&& other) noexcept : object_(other.release()) {}
	Unattached& operator=(Unattached&& other) noexcept {
		if (this != &other) {
			reset();
			object_ = other.release();
		}
		return *this;
	}
	Unattached(Unattached const&) = delete;
	Unattached& operator=(Unattached const&) = delete;
	~Unattached() { reset(); }

	[[nodiscard]] T* get() const { return object_; }
	T* operator->() const { return object_; }
	T& operator*() const { return *object_; }
	explicit operator bool() const { return object_ != nullptr; }

	/// Hands the object over to whatever in the song keeps it now
	[[nodiscard]] T* release() { return std::exchange(object_, nullptr); }

private:
	void reset() {
		if (object_ != nullptr) {
			destroy(std::exchange(object_, nullptr), LifetimeKey{});
		}
	}
	T* object_ = nullptr;
};

/// Memory for makeUnattached() (GeneralMemoryAllocator, max speed), and giving it back
[[nodiscard]] void* allocateUnattached(size_t size);
void freeUnattached(void* memory);

/// Allocates and constructs a T. Empty if out of RAM, including if the constructor ran out
template <class T, class... Args>
Unattached<T> makeUnattached(Args&&... args) {
	void* memory = allocateUnattached(sizeof(T));
	if (memory == nullptr) {
		return nullptr;
	}
	try {
		return Unattached<T>(new (memory) T(std::forward<Args>(args)...), LifetimeKey{});
	} catch (deluge::exception) {
		freeUnattached(memory);
		return nullptr;
	}
}

/// Clears the raw pointers the UI keeps to what's going (defined in gui/lifetime_listeners.cpp). Only clears pointers
/// (or ends a press that used one): nothing it does may change the song. Called before the thing is freed, so it may
/// still be looked at.
void notifyUi(LifetimeEvent const& event);

#if DELUGE_CHECK_INVARIANTS
/// The UI's raw pointers into the song all point at things in it. On failure, returns what's wrong
[[nodiscard]] char const* checkUiPointers(Song& song);
#endif

} // namespace lifetime
