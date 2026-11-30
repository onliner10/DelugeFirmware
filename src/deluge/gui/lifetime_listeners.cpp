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

// The UI's side of model/lifetime.h: every raw pointer a UI keeps to a Clip, Output or Drum of the song is forgotten
// here when that thing goes. A new such pointer belongs here too, and in checkUiPointers().

#include "definitions_cxx.hpp"
#include "gui/context_menu/clip_settings/clip_settings.h"
#include "gui/context_menu/clip_settings/launch_style.h"
#include "gui/context_menu/clip_settings/overlay_guide.h"
#include "gui/ui/rename/rename_clip_ui.h"
#include "gui/ui/rename/rename_output_ui.h"
#include "gui/ui/save/save_kit_row_ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/lifetime.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"

namespace lifetime {

namespace {

using deluge::gui::context_menu::clip_settings::clipSettings;
using deluge::gui::context_menu::clip_settings::launchStyle;
using deluge::gui::context_menu::clip_settings::overlayGuide;

/// Ends a MIDI learn press whose target is going. Only state: the press's release then does nothing
void endMidiLearnPress() {
	view.thingPressedForMidiLearn = MidiLearn::NONE;
	view.learnedThing = nullptr;
}

void forgetDrum(Drum* drum) {
	saveKitRowUI.forgetDrum(drum);
	// loadInstrumentPresetUI.soundDrumToReplace is left alone: that UI deletes and replaces the drum itself, and null
	// there means "replace the whole instrument"
	if (view.thingPressedForMidiLearn == MidiLearn::DRUM_INPUT && view.drumPressedForMIDILearn == drum) {
		endMidiLearnPress();
	}
	if (view.thingPressedForMidiLearn == MidiLearn::NOTEROW_MUTE && view.learnedThing == &drum->muteMIDICommand) {
		endMidiLearnPress();
	}
	if (view.drumPressedForMIDILearn == drum) {
		view.drumPressedForMIDILearn = nullptr;
	}
}

void forgetClip(Clip* clip) {
	sessionView.forgetClip(clip);
	instrumentClipView.forgetClip(clip);
	if (renameClipUI.clip == clip) {
		renameClipUI.clip = nullptr;
	}
	if (clipSettings.clip == clip) {
		clipSettings.clip = nullptr;
	}
	if (launchStyle.clip == clip) {
		launchStyle.clip = nullptr;
	}
	if (overlayGuide.clip == clip) {
		overlayGuide.clip = nullptr;
	}
	if (view.thingPressedForMidiLearn == MidiLearn::CLIP && view.learnedThing == &clip->muteMIDICommand) {
		endMidiLearnPress();
	}
}

/// output is going; replacement, if any, takes its place in the song
void forgetOutput(Output* output, Output* replacement) {
	if (arrangerView.lastAuditionedOutput == output) {
		arrangerView.lastAuditionedOutput = replacement;
	}
	// Only compared, while a held audition pad previews it; the preview ends once the pad is no longer over it
	if (arrangement.previewOutput == output) {
		arrangement.previewOutput = replacement;
	}
	if (renameOutputUI.output == output) {
		renameOutputUI.output = replacement;
	}
	if ((view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT
	     && static_cast<Output*>(view.instrumentPressedForMIDILearn) == output)
	    || (view.thingPressedForMidiLearn == MidiLearn::DRUM_INPUT
	        && static_cast<Output*>(view.kitPressedForMIDILearn) == output)) {
		endMidiLearnPress();
	}
	if (static_cast<Output*>(view.instrumentPressedForMIDILearn) == output) {
		view.instrumentPressedForMIDILearn = nullptr;
	}
	if (static_cast<Output*>(view.kitPressedForMIDILearn) == output) {
		view.kitPressedForMIDILearn = nullptr;
	}
	// Its drums go with it (or, hibernating, out of the song)
	if (output->type == OutputType::KIT) {
		for (Drum* drum = static_cast<Kit*>(output)->firstDrum; drum != nullptr; drum = drum->next) {
			forgetDrum(drum);
		}
	}
}

} // namespace

void notifyUi(LifetimeEvent const& event) {
	switch (event.type) {
	case LifetimeEventType::CLIP_LEAVING:
		forgetClip(event.clip);
		break;
	case LifetimeEventType::OUTPUT_LEAVING:
		forgetOutput(event.output, nullptr);
		break;
	case LifetimeEventType::OUTPUT_REPLACED:
		forgetOutput(event.output, event.replacement);
		break;
	case LifetimeEventType::DRUM_LEAVING:
		forgetDrum(event.drum);
		break;
	}
}

#if DELUGE_CHECK_INVARIANTS

namespace {

bool clipInSong(Song& song, Clip const* clip) {
	return song.sessionClips.getIndexForClip(clip) >= 0 || song.arrangementOnlyClips.getIndexForClip(clip) >= 0;
}

bool outputInSong(Song& song, Output const* output) {
	for (Output* o = song.firstOutput; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

} // namespace

char const* checkUiPointers(Song& song) {
	auto clipOk = [&](Clip const* clip) { return clip == nullptr || clipInSong(song, clip); };
	auto outputOk = [&](Output const* output) { return output == nullptr || outputInSong(song, output); };

	if (!clipOk(sessionView.clipForPulsing())) {
		return "session view pulsing a clip not in the song";
	}
	if (!clipOk(instrumentClipView.noteSelectionClip())) {
		return "note selection on a clip not in the song";
	}
	if (!clipOk(renameClipUI.clip)) {
		return "clip rename UI on a clip not in the song";
	}
	if (!clipOk(clipSettings.clip) || !clipOk(launchStyle.clip) || !clipOk(overlayGuide.clip)) {
		return "clip settings menu on a clip not in the song";
	}
	if (!outputOk(arrangerView.lastAuditionedOutput)) {
		return "arranger's last auditioned output not in the song";
	}
	if (!outputOk(arrangement.previewOutput)) {
		return "arranger previewing an output not in the song";
	}
	if (!outputOk(renameOutputUI.output)) {
		return "output rename UI on an output not in the song";
	}
	if (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT && !outputOk(view.instrumentPressedForMIDILearn)) {
		return "MIDI learn on an instrument not in the song";
	}
	if (view.thingPressedForMidiLearn == MidiLearn::DRUM_INPUT && !outputOk(view.kitPressedForMIDILearn)) {
		return "MIDI learn on a kit not in the song";
	}
	return nullptr;
}

#endif

} // namespace lifetime
