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

// The song's lifetime hooks: Song::clipLeaving() and friends

#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/lifetime.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include <cstdint>

using lifetime::LifetimeEventType;

void Song::clipLeaving(Clip& clip) {
	arrangementVersion.clipLeaving(&clip);
	if (currentClip == &clip) {
		currentClip = nullptr;
	}
	if (syncScalingClip == &clip) {
		if (this == currentSong) {
			setInputTickScaleClip(nullptr); // Puts the tick magnitude back as if the user had unset it
		}
		else {
			syncScalingClip = nullptr; // Still loading: setting it properly happens at the end of that
		}
	}
	for (SessionMacro& m : sessionMacros) {
		if (m.kind == CLIP_LAUNCH && m.clip == &clip) {
			m.kind = NO_MACRO;
		}
	}
	lifetime::notifyUi({.type = LifetimeEventType::CLIP_LEAVING, .clip = &clip});
}

void Song::outputLeaving(Output& output) {
	arrangementVersion.outputLeaving(this, &output);
	forgetOutputReferences(output);
}

void Song::forgetOutputReferences(Output& output) {
	clearRecordingFromReferencesTo(&output);
	for (SessionMacro& m : sessionMacros) {
		if (m.kind == OUTPUT_CYCLE && m.output == &output) {
			m.kind = NO_MACRO;
		}
	}
	lifetime::notifyUi({.type = LifetimeEventType::OUTPUT_LEAVING, .output = &output});
}

void Song::outputReplaced(Output& oldOutput, Output& newOutput) {
	arrangementVersion.outputReplaced(&oldOutput, &newOutput);
	retargetRecordingFromReferences(&oldOutput, &newOutput);
	for (SessionMacro& m : sessionMacros) {
		if (m.kind == OUTPUT_CYCLE && m.output == &oldOutput) {
			m.output = &newOutput; // Its clips came over
		}
	}
	lifetime::notifyUi({.type = LifetimeEventType::OUTPUT_REPLACED, .output = &oldOutput, .replacement = &newOutput});
}
