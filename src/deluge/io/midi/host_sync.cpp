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

#include "io/midi/host_sync.h"
#include "io/midi/midi_device.h"
#include "model/song/song.h"

namespace HostSync {

namespace {
MIDICable* subscriber = nullptr;
// Set by hooks that may run mid song-swap; read and cleared only by routine(), so nothing is built or sent from there
volatile Reason pendingChange = Reason::NONE;
volatile bool pendingHello = false;
uint8_t messageBuffer[kMaxMessageSize];
} // namespace

void sysexReceived(MIDICable& cable, uint8_t* data, int32_t len) {
	if (len < 3) { // Command, subcommand, F7
		return;
	}
	switch (data[1]) {
	case kSubscribe:
		subscriber = &cable; // A subscribe from another cable takes over
		pendingHello = true;
		break;

	case kUnsubscribe:
		subscriber = nullptr;
		pendingHello = false;
		pendingChange = Reason::NONE;
		break;

	default:
		break;
	}
}

void songChanged(Reason reason) {
	if (subscriber) { // With nobody listening, there's nothing to tell later: subscribing brings a hello anyway
		pendingChange = reason;
	}
}

void routine() {
	if (!subscriber) {
		pendingChange = Reason::NONE;
		pendingHello = false;
		return;
	}
	Reason reason = pendingChange;
	if (reason == Reason::NONE) {
		if (!pendingHello) {
			return;
		}
		reason = Reason::HELLO;
	}
	// No song while one is being loaded in place of another: wait for it
	if (!currentSong) {
		return;
	}

	size_t len = buildSongInfoMessage(messageBuffer, sizeof(messageBuffer), reason, currentSong->dirPath.get(),
	                                  currentSong->name.get());
	if (len && subscriber->sendBufferSpace() < len) {
		return; // No room yet: keep it pending and try again next time
	}
	if (len) {
		subscriber->sendSysex(messageBuffer, static_cast<int32_t>(len));
	}
	// Sent, or impossible to send (path too long for a message): either way it's done
	if (reason == Reason::HELLO) {
		pendingHello = false;
	}
	else {
		pendingChange = Reason::NONE;
	}
}

} // namespace HostSync
