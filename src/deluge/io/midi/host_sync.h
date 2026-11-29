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

#include <cstddef>
#include <cstdint>

class MIDICable;

/// Tells a subscribed host which song is open, so it can follow song changes.
///
/// Host -> Deluge: F0 00 21 7B 01 06 00 F7 subscribe (reply: hello), F0 00 21 7B 01 06 01 F7 unsubscribe.
/// Deluge -> host: F0 00 21 7B 01 06 40 {"r":"<reason>","path":"SONGS/X.XML","name":"X","saved":1} F7
namespace HostSync {

enum class Reason : uint8_t { NONE, HELLO, LOAD, NEW, SAVE };

constexpr uint8_t kSubscribe = 0x00;
constexpr uint8_t kUnsubscribe = 0x01;
constexpr uint8_t kSongInfo = 0x40;
/// Whole SysEx message, F0 to F7. Below the 1024-byte DIN and USB send buffers, so it can always fit once they drain.
constexpr size_t kMaxMessageSize = 768;

/// Payload starts at the command byte (0x06), as for the other Deluge SysEx handlers.
void sysexReceived(MIDICable& cable, uint8_t* data, int32_t len);
/// Only sets a flag, so it may be called from anywhere (e.g. during a song swap). The last reason set wins.
void songChanged(Reason reason);
/// Main-loop task: sends whatever is pending, once the subscriber's cable has room.
void routine();

namespace detail {

inline char const* reasonName(Reason reason) {
	switch (reason) {
	case Reason::HELLO:
		return "hello";
	case Reason::LOAD:
		return "load";
	case Reason::NEW:
		return "new";
	case Reason::SAVE:
		return "save";
	default:
		return nullptr;
	}
}

/// Appends a raw string. False if it doesn't fit before `end`.
inline bool put(uint8_t*& out, uint8_t const* end, char const* s) {
	while (*s) {
		if (out >= end) {
			return false;
		}
		*out++ = static_cast<uint8_t>(*s++);
	}
	return true;
}

/// Appends `s` escaped for a JSON string, stopping (never mid-escape) before `end`. Returns false if cut short.
inline bool putEscaped(uint8_t*& out, uint8_t const* end, char const* s) {
	static char const hex[] = "0123456789abcdef";
	for (; *s; s++) {
		auto c = static_cast<uint8_t>(*s);
		if (c == '"' || c == '\\') {
			if (end - out < 2) {
				return false;
			}
			*out++ = '\\';
			*out++ = c;
		}
		else if (c < 0x20 || c >= 0x80) {
			if (end - out < 6) {
				return false;
			}
			*out++ = '\\';
			*out++ = 'u';
			*out++ = '0';
			*out++ = '0';
			*out++ = hex[c >> 4];
			*out++ = hex[c & 0xF];
		}
		else {
			if (out >= end) {
				return false;
			}
			*out++ = c;
		}
	}
	return true;
}

} // namespace detail

/// Builds the whole song-info SysEx message into `buffer`. The path is dir + "/" + name + ".XML", or "" when the song
/// has no name (never loaded or saved). The name is cut short if needed; the path never is.
/// Returns the message length, or 0 if it can't fit in `capacity` even with an empty name.
inline size_t buildSongInfoMessage(uint8_t* buffer, size_t capacity, Reason reason, char const* dirPath,
                                   char const* songName) {
	using namespace detail;
	char const* reasonText = reasonName(reason);
	if (!reasonText || !buffer) {
		return 0;
	}
	if (!dirPath) {
		dirPath = "";
	}
	if (!songName) {
		songName = "";
	}
	bool const saved = (*songName != 0);

	static char const kTail[] = "\",\"saved\":0}"; // Same length for 0 and 1
	size_t const tailSize = sizeof(kTail) - 1 + 1; // + F7
	if (capacity < tailSize) {
		return 0;
	}
	uint8_t* out = buffer;
	uint8_t const* end = buffer + capacity - tailSize; // Keep room for the tail

	uint8_t const header[] = {0xF0, 0x00, 0x21, 0x7B, 0x01, 0x06, kSongInfo};
	if (static_cast<size_t>(end - out) < sizeof(header)) {
		return 0;
	}
	for (uint8_t b : header) {
		*out++ = b;
	}

	if (!put(out, end, "{\"r\":\"") || !put(out, end, reasonText) || !put(out, end, "\",\"path\":\"")) {
		return 0;
	}
	if (saved) {
		if (!putEscaped(out, end, dirPath) || !put(out, end, "/") || !putEscaped(out, end, songName)
		    || !put(out, end, ".XML")) {
			return 0;
		}
	}
	if (!put(out, end, "\",\"name\":\"")) {
		return 0;
	}
	putEscaped(out, end, songName); // Cut short if it doesn't fit; the tail is still reserved

	end = buffer + capacity;
	if (!put(out, end, saved ? "\",\"saved\":1}" : kTail)) {
		return 0;
	}
	*out++ = 0xF7;
	return static_cast<size_t>(out - buffer);
}

} // namespace HostSync
