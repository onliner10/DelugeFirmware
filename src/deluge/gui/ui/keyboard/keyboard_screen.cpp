/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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
#include "gui/ui/keyboard/keyboard_screen.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/context_menu/select_scale.h"
#include "gui/menu_item/multi_range.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/clip_overlay.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_instrument.h"
#include <cstring>

#include "gui/combos/gesture_list.h"
#include "gui/combos/tables.h"
#include "gui/ui/keyboard/layout.h"
#include "gui/ui/keyboard/layout/chord_keyboard.h"
#include "gui/ui/keyboard/layout/chord_library.h"
#include "gui/ui/keyboard/layout/column_control_state.h"
#include "gui/ui/keyboard/layout/in_key.h"
#include "gui/ui/keyboard/layout/isomorphic.h"
#include "gui/ui/keyboard/layout/norns.h"
#include "gui/ui/keyboard/layout/piano.h"
#include "gui/ui/keyboard/layout/velocity_drums.h"
#include "model/song/note_spelling.h"
#include "util/functions.h"

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

// Gestures handled in this view, for command search (gui/combos/gesture_list.h)
namespace {
PLACE_SDRAM_RODATA constexpr deluge::gui::combos::Gesture const* kGestures[] = {
    &deluge::gui::combos::gesture::keyboard::SelectScale,
    &deluge::gui::combos::gesture::keyboard::ScaleMode,
    &deluge::gui::combos::gesture::keyboard::RootNote,
    &deluge::gui::combos::gesture::keyboard::CycleScales,
    &deluge::gui::combos::gesture::keyboard::RootNoteTurn,
    &deluge::gui::combos::gesture::keyboard::BackToClip,
    &deluge::gui::combos::gesture::keyboard::Layout,
    &deluge::gui::combos::gesture::keyboard::SongView,
    &deluge::gui::combos::gesture::keyboard::ToggleOverlay,
    &deluge::gui::combos::gesture::keyboard::ReturnTarget,
    &deluge::gui::combos::gesture::keyboard::ToKit,
    &deluge::gui::combos::gesture::keyboard::ToSynth,
    &deluge::gui::combos::gesture::keyboard::ToMidi,
    &deluge::gui::combos::gesture::keyboard::ToCv,
    &deluge::gui::combos::gesture::keyboard::NewSynth,
    &deluge::gui::combos::gesture::keyboard::NewKit,
    &deluge::gui::combos::gesture::keyboard::BrowseDrumSample,
    &deluge::gui::combos::gesture::keyboard::Resample,
    &deluge::gui::combos::gesture::keyboard::Colours,
    &deluge::gui::combos::gesture::keyboard::RowInterval,
    &deluge::gui::combos::gesture::keyboard::ChordMode,
    &deluge::gui::combos::gesture::keyboard::DrumZoom,
    &deluge::gui::combos::gesture::keyboard::DrumZoomX,
    &deluge::gui::combos::gesture::keyboard::ChordVoicing,
    &deluge::gui::combos::gesture::keyboard::ColumnFunction,
    &deluge::gui::combos::gesture::keyboard::ColumnSetting,
    &deluge::gui::combos::gesture::keyboard::ChordMemory,
};
} // namespace

deluge::gui::combos::Gestures deluge::gui::combos::keyboardGestures() {
	return kGestures;
}

PLACE_SDRAM_BSS deluge::gui::ui::keyboard::KeyboardScreen keyboardScreen{};

namespace deluge::gui::ui::keyboard {

PLACE_SDRAM_DATA layout::KeyboardLayoutIsomorphic keyboard_layout_isomorphic{};
PLACE_SDRAM_DATA layout::KeyboardLayoutVelocityDrums keyboard_layout_velocity_drums{};
PLACE_SDRAM_DATA layout::KeyboardLayoutInKey keyboard_layout_in_key{};
PLACE_SDRAM_DATA layout::KeyboardLayoutPiano keyboard_layout_piano{};
PLACE_SDRAM_DATA layout::KeyboardLayoutChord keyboard_layout_chord{};
PLACE_SDRAM_DATA layout::KeyboardLayoutChordLibrary keyboard_layout_chord_library{};
PLACE_SDRAM_DATA layout::KeyboardLayoutNorns keyboard_layout_norns{};
PLACE_SDRAM_DATA std::array<KeyboardLayout*, KeyboardLayoutType::KeyboardLayoutTypeMaxElement> layout_list = {nullptr};

void KeyboardScreen::onScaleChanged() {
	layout_list[clip().keyboardState.currentLayout]->precalculate();
	requestRendering();
}

InstrumentClip& KeyboardScreen::clip() {
	return currentSong->requireInstrumentClip();
}

KeyboardScreen::KeyboardScreen() {
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeIsomorphic] = &keyboard_layout_isomorphic;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeInKey] = &keyboard_layout_in_key;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypePiano] = &keyboard_layout_piano;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeChord] = &keyboard_layout_chord;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeChordLibrary] = &keyboard_layout_chord_library;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeDrums] = &keyboard_layout_velocity_drums;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeNorns] = &keyboard_layout_norns;

	memset(&pressedPads, 0, sizeof(pressedPads));
	currentNotesState = {0};
	lastNotesState = {0};
}

static const uint32_t padActionUIModes[] = {UI_MODE_AUDITIONING, UI_MODE_RECORD_COUNT_IN,
                                            0}; // Careful - this is referenced in two places // I'm always careful ;)

void KeyboardScreen::killColumnSwitchKey(int32_t column) {
	if (column != kDisplayWidth && column != kDisplayWidth + 1) {
		return;
	}
	for (auto& pressedPad : pressedPads) {
		// kill the pad so it doesn't get used on release or hold
		if (pressedPad.x == column && pressedPad.y == 7) {
			pressedPad.dead = true;
			return;
		}
	}
}
ActionResult KeyboardScreen::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (sdRoutineLock && !allowSomeUserActionsEvenWhenInCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Allow some of the time when in card routine.
	}

	// Handle overruling shortcut presses
	ActionResult soundEditorResult = soundEditor.potentialShortcutPadAction(x, y, velocity);
	if (soundEditorResult != ActionResult::NOT_DEALT_WITH) {
		return soundEditorResult;
	}

	int32_t markDead = -1;

	// Pad pressed down, add to list if not full
	if (velocity != 0) {
		// TODO: Logic should be inverted as part of a bigger rewrite
		if (currentUIMode == UI_MODE_IMPLODE_ANIMATION || currentUIMode == UI_MODE_ANIMATION_FADE
		    || currentUIMode == UI_MODE_INSTRUMENT_CLIP_COLLAPSING) {
			return ActionResult::DEALT_WITH;
		}

		int32_t freeSlotIdx = -1;
		for (int32_t idx = 0; idx < kMaxNumKeyboardPadPresses; ++idx) {
			// Free slot found
			if (!pressedPads[idx].active) {
				freeSlotIdx = idx;
				continue;
			}

			// Pad was already active
			if (pressedPads[idx].active && pressedPads[idx].x == x && pressedPads[idx].y == y) {
				freeSlotIdx = -1; // If a free slot was found previously, reset it so we don't write a second entry
				if ((AudioEngine::audioSampleTimer - pressedPads[idx].timeLastPadPress) > FlashStorage::holdTime) {
					pressedPads[idx].padPressHeld = true;
				}
				break;
			}
		}

		// Store active press in the free slot
		if (freeSlotIdx != -1) {
			pressedPads[freeSlotIdx].x = x;
			pressedPads[freeSlotIdx].y = y;
			pressedPads[freeSlotIdx].active = true;
			pressedPads[freeSlotIdx].dead = false;
			pressedPads[freeSlotIdx].padPressHeld = false;
			pressedPads[freeSlotIdx].timeLastPadPress = AudioEngine::audioSampleTimer;
		}
	}

	// Pad released, remove from list
	else {
		for (int32_t idx = 0; idx < kMaxNumKeyboardPadPresses; ++idx) {
			// Pad was already active
			if (pressedPads[idx].active && pressedPads[idx].x == x && pressedPads[idx].y == y) {
				pressedPads[idx].active = false;
				pressedPads[idx].padPressHeld = false;
				markDead = idx;
				break;
			}
		}
	}

	evaluateActiveNotes();

	if (markDead != -1) {
		pressedPads[markDead].dead = true;
	}

	// Handle setting root note
	if (currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		// We probably couldn't have got this far if it was a Kit, but let's just check
		if (currentOutputType() != OutputType::KIT && lastNotesState.count == 0 && currentNotesState.count == 1) {
			deluge::gui::combos::used(deluge::gui::combos::gesture::keyboard::RootNote);
			toggleScaleModeOnButtonRelease = false;
			if (clip().inScaleMode) {
				instrumentClipView.setupChangingOfRootNote(currentNotesState.notes[0].note);
				requestRendering();
				currentSong->displayCurrentRootNoteAndScaleName();
			}
			else {
				enterScaleMode(currentNotesState.notes[0].note);
			}
		}
	}
	else {
		updateActiveNotes();
	}

	// The main pad grid only changes when the set of active notes changes, but rendering it re-transmits the whole
	// grid over UART. During rapid pressing that competes with reading incoming pad events; the reporter of #3168
	// specifically saw redundant redraws (e.g. a second finger on an already-lit note, or lifting one of two
	// fingers on the same note - both leave the highlight unchanged). Skip the main render for those no-op events,
	// but always refresh the sidebar since column-control pads can change it. uiNeedsRendering OR-accumulates, so
	// this can never suppress a render another code path already requested.
	uint32_t mainRowsToRender = (currentNotesState.states != lastNotesState.states) ? 0xFFFFFFFF : 0;
	uiNeedsRendering(this, mainRowsToRender, 0xFFFFFFFF);
	return ActionResult::DEALT_WITH;
}

void KeyboardScreen::evaluateActiveNotes() {
	lastNotesState = currentNotesState;
	layout_list[clip().keyboardState.currentLayout]->evaluatePads(pressedPads);
	currentNotesState = layout_list[clip().keyboardState.currentLayout]->getNotesState();
}

void KeyboardScreen::updateActiveNotes() {
	Instrument* activeInstrument = &currentSong->requireInstrument();
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	bool clipIsActiveOnInstrument = makeCurrentClipActiveOnInstrumentIfPossible(modelStack);

	// Map from the current index of a note to its index in the previous note state.
	//
	// -1 if the note was not present in the previous (so this must be signed: the "< 0" test below relies on it)
	std::array<int32_t, kMaxNumActiveNotes> currentToLastIdx;
	{
		size_t currentIdx;
		for (currentIdx = 0; currentIdx < currentNotesState.count; ++currentIdx) {
			auto& currentNote = currentNotesState.notes[currentIdx];
			size_t lastIdx;

			// Minor optimization: if we know the note can't be enabled, immediately write -1 and go next
			if (!lastNotesState.noteEnabled(currentNote.note)) {
				currentToLastIdx[currentIdx] = -1;
				continue;
			}

			static_assert(kMaxNumActiveNotes < 12, "N2 loop below, performance will suffer");
			for (lastIdx = 0; lastIdx < lastNotesState.count; ++lastIdx) {
				auto& lastNote = lastNotesState.notes[lastIdx];

				if (lastNote.note == currentNote.note) {
					currentToLastIdx[currentIdx] = lastIdx;
					break;
				}
			}

			if (lastIdx == lastNotesState.count) {
				// Failed to find in previous notes
				currentToLastIdx[currentIdx] = -1;
			}
		}

		for (; currentIdx < currentToLastIdx.size(); ++currentIdx) {
			currentToLastIdx[currentIdx] = -1;
		}
	}

	// Send note-offs for things we're going to retrigger
	for (auto idx = 0; idx < currentNotesState.count; ++idx) {
		if (currentToLastIdx[idx] < 0) {
			// Note was not on in the last pass, can not require retriggering.
			continue;
		}
		auto& currentNote = currentNotesState.notes[idx];
		auto& oldNote = lastNotesState.notes[currentToLastIdx[idx]];
		if (oldNote.activationCount < currentNote.activationCount) {
			// Retrigger required.
			noteOff(*modelStack, *activeInstrument, clipIsActiveOnInstrument, currentNote.note);
		}
	}

	// Handle added notes
	for (uint8_t idx = 0; idx < currentNotesState.count; ++idx) {
		auto& newNoteState = currentNotesState.notes[idx];
		auto newNote = newNoteState.note;

		if (currentToLastIdx[idx] == -1) {
			// This is a completely new note, handle stuff that we don't want to do for retriggers
			//
			// Flash Song button if another clip with the same instrument is currently playing
			if (!clipIsActiveOnInstrument && currentNotesState.count > 0) {
				indicator_leds::indicateAlertOnLed(IndicatorLED::SESSION_VIEW);
			}

			// If note range menu is open and row is
			if (currentNotesState.count == 1 && !currentNotesState.notes[idx].generatedNote
			    && activeInstrument->type == OutputType::SYNTH) {
				if (getCurrentUI() == &soundEditor && soundEditor.getCurrentMenuItem() == &menu_item::multiRangeMenu) {
					menu_item::multiRangeMenu.noteOnToChangeRange(newNote
					                                              + ((SoundInstrument*)activeInstrument)->transpose);
				}
			}
		}
		else {
			NoteState& oldNote = lastNotesState.notes[currentToLastIdx[idx]];
			if (oldNote.activationCount >= newNoteState.activationCount) {
				continue;
			}
		}

		// Ensure the note the user is trying to sound isn't already sounding
		NoteRow* noteRow = ((InstrumentClip*)activeInstrument->getActiveClip())->getNoteRowForYNote(newNote);
		if (noteRow) {
			if (noteRow->sequenced) {
				continue;
			}
		}

		// Actually sounding the note
		if (activeInstrument->type == OutputType::KIT) {
			unscrolledPadAudition(currentNotesState.notes[idx].velocity, newNote, false);
		}
		else {
			((MelodicInstrument*)activeInstrument)
			    ->beginAuditioningForNote(modelStack, newNote, currentNotesState.notes[idx].velocity,
			                              currentNotesState.notes[idx].mpeValues);
		}

		// Post sound logic for non-retrigger events
		if (currentToLastIdx[idx] == -1) {
			if (!currentNotesState.notes[idx].generatedNote) {
				drawNoteCode(newNote);
			}
			enterUIMode(UI_MODE_AUDITIONING);

			// Begin resampling - yup this is even allowed if we're in the card routine!
			if (deluge::gui::combos::kPad.is(deluge::gui::combos::gesture::keyboard::Resample)
			    && audioRecorder.recordingSource == AudioInputChannel::NONE) {
				audioRecorder.beginOutputRecording();
				Buttons::recordButtonPressUsedUp = true;
			}
		}

		// Recording - this only works *if* the Clip that we're viewing right now is the Instrument's activeClip
		if (activeInstrument->type != OutputType::KIT && clipIsActiveOnInstrument
		    && playbackHandler.shouldRecordNotesNow() && currentSong->isClipActive(&clip())
		    && clip().armedForRecording) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(&clip());

			// If count-in is on, we only got here if it's very nearly finished, so pre-empt that note.
			// This is basic. For MIDI input, we do this in a couple more cases - see noteMessageReceived()
			// in MelodicInstrument and Kit
			if (isUIModeActive(UI_MODE_RECORD_COUNT_IN)) { // It definitely will be auditioning if we're here
				ModelStackWithNoteRow* modelStackWithNoteRow = modelStackWithTimelineCounter->addNoteRow(0, NULL);
				static_cast<MelodicInstrument*>(activeInstrument)
				    ->rememberEarlyNote(newNote,
				                        {
				                            .velocity = static_cast<uint8_t>(currentNotesState.notes[idx].velocity),
				                            .still_active = clip().allowNoteTails(modelStackWithNoteRow),
				                        });
			}

			else {
				ModelStackWithNoteRow* modelStackWithNoteRow =
				    clip().getOrCreateNoteRowForYNote(newNote, modelStackWithTimelineCounter);
				NoteRow* thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
				if (thisNoteRow) {
					clip().recordNoteOn(modelStackWithNoteRow, currentNotesState.notes[idx].velocity);
				}
			}
		}
	}

	// Handle removed notes
	for (uint8_t idx = 0; idx < lastNotesState.count; ++idx) {
		uint8_t oldNote = lastNotesState.notes[idx].note;
		if (currentNotesState.noteEnabled(oldNote)) {
			continue;
		} // Note is still enabled

		noteOff(*modelStack, *activeInstrument, clipIsActiveOnInstrument, oldNote);
	}

	if (lastNotesState.count != 0 && currentNotesState.count == 0) {
		exitUIMode(UI_MODE_AUDITIONING);

		if (display->haveOLED()) {
			deluge::hid::display::OLED::removePopup();
		}
		else {
			redrawNumericDisplay();
		}
	}
}

void KeyboardScreen::noteOff(ModelStack& modelStack, Instrument& activeInstrument, bool clipIsActiveOnInstrument,
                             int32_t note) {
	NoteRow* noteRow = (static_cast<InstrumentClip*>(activeInstrument.getActiveClip()))->getNoteRowForYNote(note);
	if (noteRow) {
		if (noteRow->sequenced) {
			return; // Note was activated by sequence
		}
	}

	if (activeInstrument.type == OutputType::KIT) {
		unscrolledPadAudition(0, note, false);
	}
	else {
		(static_cast<MelodicInstrument*>(&activeInstrument))->endAuditioningForNote(&modelStack, note);
	}

	// Recording - this only works *if* the Clip that we're viewing right now is the Instrument's activeClip
	if (activeInstrument.type != OutputType::KIT && clipIsActiveOnInstrument && playbackHandler.shouldRecordNotesNow()
	    && currentSong->isClipActive(&clip())) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack.addTimelineCounter(&clip());
		ModelStackWithNoteRow* modelStackWithNoteRow = clip().getNoteRowForYNote(note, modelStackWithTimelineCounter);
		if (modelStackWithNoteRow->getNoteRowAllowNull()) {
			clip().recordNoteOff(modelStackWithNoteRow);
		}
	}
}

ActionResult KeyboardScreen::handleButton(deluge::gui::combos::ButtonInput const& in) {
	using namespace deluge::gui::combos;
	bool on = in.on();
	bool inCardRoutine = in.inCardRoutine();

	if (inCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	// Scale mode button
	if (in.is(gesture::keyboard::ScaleMode) && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		if ((currentOutputType() == OutputType::KIT)) {
			// Kits can't do scales!
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_KEYBOARD_VIEW_CANT_ENTER_SCALE));
			return ActionResult::DEALT_WITH;
		}

		bool inScaleMode = clip().inScaleMode;

		if (on) {
			if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {

				// If user holding shift and we're already in scale mode, pick a scale from a list
				if (in.is(gesture::keyboard::SelectScale) && inScaleMode) {
					if (gui::context_menu::selectScale.setupAndCheckAvailability()) {
						openUI(&gui::context_menu::selectScale);
					}
				}

				// Or, no shift button - normal behaviour
				else {
					currentUIMode = UI_MODE_SCALE_MODE_BUTTON_PRESSED;
					toggleScaleModeOnButtonRelease = true;
					scaleButtonPressTime = AudioEngine::audioSampleTimer;
					// if you're already in scale mode, display the current scale
					if (inScaleMode) {
						currentSong->displayCurrentRootNoteAndScaleName();
					}
					// if (!clip().inScaleMode) {
					// 	calculateDefaultRootNote(); // Calculate it now so we can show the user even before they've
					// released the button 	flashDefaultRootNoteOn = false; 	flashDefaultRootNote();
					// }
				}
			}

			// If user is auditioning just one note, we can go directly into Scale Mode and set that root note
			else if (currentUIMode == UI_MODE_AUDITIONING && currentNotesState.count == 1 && !inScaleMode) {
				deluge::gui::combos::used(deluge::gui::combos::gesture::keyboard::RootNote);
				exitAuditionMode();
				enterScaleMode(currentNotesState.notes[0].note);
			}
		}
		else {
			// Button release
			if (currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
				currentUIMode = UI_MODE_NONE;
			}

			if (toggleScaleModeOnButtonRelease && isShortPress(scaleButtonPressTime)) {
				toggleScaleModeOnButtonRelease = false;
				if (inScaleMode) {
					display->cancelPopup();
					exitScaleMode();
				}
				else {
					enterScaleMode(currentSong->key.rootNote);
				}
			}
			else if (inScaleMode && display->have7SEG()) {
				displayCurrentScaleName();
			}
		}
	}

	// Keyboard button - exit mode
	else if (in.is(gesture::keyboard::BackToClip)) {
		if (on) { // Reset used flag on key up
			keyboardButtonUsed = false;
		}
		// Store active flag
		keyboardButtonActive = on;
		if (currentUIMode == UI_MODE_NONE && !keyboardButtonActive
		    && !keyboardButtonUsed) { // Leave if key up and not used

			instrumentClipView.recalculateColours();
			if (clip().onAutomationClipView) {
				changeRootUI(&automationView);
			}
			else {
				changeRootUI(&instrumentClipView);
			}

			keyboardButtonUsed = false;
		}
	}

	// Song view button
	else if (in.is(gesture::keyboard::SongView) && on && currentUIMode == UI_MODE_NONE) {
		ClipMinder::transitionToArrangerOrSession();
	}

	// Shift + Clip view: toggle track overlay (or open Overlay menu if none set)
	// Only where there's an overlay: on a kit this falls through to Clip view's own action below
	else if (in.is(gesture::keyboard::ToggleOverlay) && deluge::overlay::isEligibleOutputType(currentOutputType())) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			ClipOverlay::toggleOrOpenMenu();
		}
	}

	// toggle UI to go back to after you exit keyboard mode between automation instrument clip view and regular
	// instrument clip view
	else if (in.is(gesture::keyboard::ReturnTarget)) {
		if (on) {
			if (clip().onAutomationClipView) {
				clip().onAutomationClipView = false;
				indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, true);
			}
			else {
				clip().onAutomationClipView = true;
				indicator_leds::blinkLed(IndicatorLED::CLIP_VIEW);
			}
		}
	}

	// Kit button
	else if (in.is(gesture::keyboard::ToKit) && currentUIMode == UI_MODE_NONE) {
		if (on) {
			// With shift, handleInstrumentChange makes a new one
			used(in.is(gesture::keyboard::NewKit) ? gesture::keyboard::NewKit : gesture::keyboard::ToKit);
			if (instrumentClipView.handleInstrumentChange(OutputType::KIT)) {
				selectLayout(0);
			}
		}
	}

	else if (in.is(gesture::keyboard::ToSynth) && currentUIMode == UI_MODE_NONE) {
		if (on) {
			// With shift, handleInstrumentChange makes a new one
			used(in.is(gesture::keyboard::NewSynth) ? gesture::keyboard::NewSynth : gesture::keyboard::ToSynth);
			if (instrumentClipView.handleInstrumentChange(OutputType::SYNTH)) {
				selectLayout(0);
			}
		}
	}

	else if (in.is(gesture::keyboard::ToMidi) && currentUIMode == UI_MODE_NONE) {
		if (on) {
			if (changeOutputType(OutputType::MIDI_OUT)) {
				selectLayout(0);
			}
		}
	}

	else if (in.is(gesture::keyboard::ToCv) && currentUIMode == UI_MODE_NONE) {
		if (on) {
			if (changeOutputType(OutputType::CV)) {
				selectLayout(0);
			}
		}
	}

	else if (in.is(gesture::keyboard::CycleScales) && on && clip().inScaleMode
	         && currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
		toggleScaleModeOnButtonRelease = false;
		cycleThroughScales();
		onScaleChanged();
		if (display->haveOLED() && getCurrentUI() == this) {
			renderUIsForOled();
		}
	}

	// store if the user is holding the x encoder
	else if (in.is(route::KeyboardXPushed)
	         && (!on
	             || (currentUIMode != UI_MODE_HOLDING_SAVE_BUTTON && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON))) {
		xEncoderActive = on;
	}

	// Load / kit button if auditioning
	else if (currentUIMode == UI_MODE_AUDITIONING
	         && (in.is(gesture::keyboard::BrowseDrumSample) || in.is(route::BrowseRowSampleKit))
	         && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn)) {

		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			InstrumentClip& instrumentClip = clip();
			Output* output = instrumentClip.output;

			// Auditioning drum
			if (output->type == OutputType::KIT) {
				Kit* kit = (Kit*)output;
				if (kit->selectedDrum) {
					deluge::gui::combos::used(deluge::gui::combos::gesture::keyboard::BrowseDrumSample);
					exitAuditionMode();

					char modelStackMemory[MODEL_STACK_MAX_SIZE];

					ModelStackWithTimelineCounter* modelStack =
					    currentSong->setupModelStackWithCurrentClip(modelStackMemory);

					ModelStackWithNoteRow* modelStackWithNoteRow =
					    instrumentClip.getNoteRowForDrum(modelStack, kit->selectedDrum);

					instrumentClipView.enterDrumCreator(modelStackWithNoteRow, false);
				}
			}
		}
	}

	else {
		ActionResult result = InstrumentClipMinder::handleButton(in);
		if (result != ActionResult::NOT_DEALT_WITH) {
			return result;
		}

		// This might potentially do something while inCardRoutine but the condition above discards the call anyway
		return view.handleButton(in);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult KeyboardScreen::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	if (inCardRoutine && !allowSomeUserActionsEvenWhenInCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Allow sometimes.
	}

	if (deluge::gui::combos::kTurnY.is(deluge::gui::combos::gesture::keyboard::Colours)
	    && currentUIMode == UI_MODE_NONE) {
		clip().shiftColourOffset(offset);
		layout_list[clip().keyboardState.currentLayout]->precalculate();
	}
	else {
		layout_list[clip().keyboardState.currentLayout]->handleVerticalEncoder(offset);
		if (isUIModeWithinRange(padActionUIModes)) {
			evaluateActiveNotes();
			updateActiveNotes();
		}
	}

	requestRendering();
	return ActionResult::DEALT_WITH;
}

ActionResult KeyboardScreen::horizontalEncoderAction(int32_t offset) {

	layout_list[clip().keyboardState.currentLayout]->handleHorizontalEncoder(
	    offset, (held(deluge::gui::combos::route::Shift) && isUIModeWithinRange(padActionUIModes)), pressedPads,
	    xEncoderActive);

	if (isUIModeWithinRange(padActionUIModes)) {
		evaluateActiveNotes();
		updateActiveNotes();
	}

	requestRendering();
	return ActionResult::DEALT_WITH;
}

void KeyboardScreen::selectLayout(int8_t offset) {
	KeyboardLayoutType lastLayout = clip().keyboardState.currentLayout;

	int32_t nextLayout = clip().keyboardState.currentLayout + offset;

	uint32_t searchCount = 0;
	while (searchCount < KeyboardLayoutType::KeyboardLayoutTypeMaxElement) {
		if (nextLayout < 0) {
			nextLayout = KeyboardLayoutType::KeyboardLayoutTypeMaxElement - 1;
		}
		if (nextLayout >= KeyboardLayoutType::KeyboardLayoutTypeMaxElement) {
			nextLayout = 0;
		}

		if ((runtimeFeatureSettings.get(RuntimeFeatureSettingType::DisplayNornsLayout) == RuntimeFeatureStateToggle::Off
		     && nextLayout == KeyboardLayoutType::KeyboardLayoutTypeNorns)
		    || (runtimeFeatureSettings.get(RuntimeFeatureSettingType::DisplayChordKeyboard)
		            == RuntimeFeatureStateToggle::Off
		        && nextLayout == KeyboardLayoutType::KeyboardLayoutTypeChordLibrary)
		    || (runtimeFeatureSettings.get(RuntimeFeatureSettingType::DisplayChordKeyboard)
		            == RuntimeFeatureStateToggle::Off
		        && nextLayout == KeyboardLayoutType::KeyboardLayoutTypeChord)

		) {
			// Don't check the next conditions, this one is already lost
		}
		else if (currentOutputType() == OutputType::KIT && layout_list[nextLayout]->supportsKit()) {
			break;
		}
		else if (currentOutputType() != OutputType::KIT && layout_list[nextLayout]->supportsInstrument()) {
			break;
		}

		// Use sign of offset as search step so fast spinning still scans one layout at a time.
		nextLayout += (offset >= 0) ? 1 : -1;
		++searchCount;
	}

	if (searchCount >= KeyboardLayoutType::KeyboardLayoutTypeMaxElement) {
		nextLayout = 0;
	}

	clip().keyboardState.currentLayout = (KeyboardLayoutType)nextLayout;
	if (clip().keyboardState.currentLayout != lastLayout) {
		display->displayPopup(l10n::get(layout_list[clip().keyboardState.currentLayout]->name()));
	}

	// Ensure scale mode is as expected
	if (currentOutputType() != OutputType::KIT) {
		auto requiredScaleMode = layout_list[clip().keyboardState.currentLayout]->requiredScaleMode();
		if (requiredScaleMode == RequiredScaleMode::Enabled && !clip().inScaleMode) {
			clip().yScroll = instrumentClipView.setupForEnteringScaleMode(currentSong->key.rootNote);
			setLedStates();
		}
		else if (requiredScaleMode == RequiredScaleMode::Disabled) {
			exitScaleMode();
			setLedStates();
		}
	}

	// Ensure scroll values are calculated in bounds
	layout_list[clip().keyboardState.currentLayout]->handleHorizontalEncoder(0, false, pressedPads, xEncoderActive);

	// Precalculate because changing instruments can change pad colours
	layout_list[clip().keyboardState.currentLayout]->precalculate();
	requestRendering();
	if (display->haveOLED() && getCurrentUI() == this) {
		renderUIsForOled();
	}
}

void KeyboardScreen::selectEncoderAction(int8_t offset) {
	if (keyboardButtonActive) {
		deluge::gui::combos::used(deluge::gui::combos::gesture::keyboard::Layout);
		keyboardButtonUsed = true;
		selectLayout(offset);
	}
	else if (currentOutputType() != OutputType::KIT && currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED
	         && clip().inScaleMode) {

		deluge::gui::combos::used(deluge::gui::combos::gesture::keyboard::RootNoteTurn);
		toggleScaleModeOnButtonRelease = false;
		// offset can be more than an octave down (a fast turn), and C's % keeps the sign, so wrap into 0..11 properly
		int32_t newRootNote = (((currentSong->key.rootNote + offset) % kOctaveSize) + kOctaveSize) % kOctaveSize;
		instrumentClipView.setupChangingOfRootNote(newRootNote);
		bool useSharps = useSharpsForNoteNames(); // Of the new key

		char noteName[3] = {0};
		noteName[0] = useSharps ? noteCodeToNoteLetter[newRootNote] : noteCodeToNoteLetterFlats[newRootNote];
		if (display->haveOLED()) {
			if (noteCodeIsSharp[newRootNote]) {
				char accidential = useSharps ? '#' : FLAT_CHAR;
				noteName[1] = accidential;
			}
		}
		display->displayPopup(noteName, 3, false, (noteCodeIsSharp[newRootNote] ? 0 : 255));
		layout_list[clip().keyboardState.currentLayout]->handleHorizontalEncoder(0, false, pressedPads, xEncoderActive);
		layout_list[clip().keyboardState.currentLayout]->precalculate();
		requestRendering();
		if (display->haveOLED() && getCurrentUI() == this) {
			renderUIsForOled();
		}
	}
	else if (currentUIMode != UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
		InstrumentClipMinder::selectEncoderAction(offset);
		// Ensure scroll values are calculated in bounds
		layout_list[clip().keyboardState.currentLayout]->handleHorizontalEncoder(0, false, pressedPads, xEncoderActive);
		layout_list[clip().keyboardState.currentLayout]->precalculate();
		requestRendering();
	}
}

void KeyboardScreen::exitAuditionMode() {
	memset(&pressedPads, 0, sizeof(pressedPads));
	evaluateActiveNotes();
	updateActiveNotes();

	exitUIMode(UI_MODE_AUDITIONING);
	if (display->have7SEG()) {
		redrawNumericDisplay();
	}
}

bool KeyboardScreen::opened() {
	focusRegained();
	openedInBackground();
	return true;
}

void KeyboardScreen::focusRegained() {
	keyboardButtonUsed = true; // Ensure we don't leave the mode on button up
	InstrumentClipMinder::focusRegained();
	setLedStates();
	updateOverlayChordState(false);

	selectLayout(0); // Make sure we get a valid layout from the loaded file
}

void KeyboardScreen::displayOrLanguageChanged() {
	InstrumentClipMinder::displayOrLanguageChanged();
}

void KeyboardScreen::openedInBackground() {
	clip().onKeyboardScreen = true;
	updateOverlayChordState(false);

	// Ensure scroll values are calculated in bounds
	layout_list[clip().keyboardState.currentLayout]->handleHorizontalEncoder(0, false, pressedPads, xEncoderActive);
	layout_list[clip().keyboardState.currentLayout]->precalculate();
	requestRendering(); // This one originally also included sidebar, the other ones didn't
}

void KeyboardScreen::updateOverlayChordState(bool requestRenderIfChanged) {
	InstrumentClip* clip = &KeyboardScreen::clip();
	if (clip == nullptr || currentSong == nullptr) {
		if (overlayActive || overlayChordState.hasAny()) {
			overlayActive = false;
			overlayChordState = {};
			if (requestRenderIfChanged) {
				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}
		}
		return;
	}
	bool nextActive = false;
	auto nextState = ClipOverlay::computeChordState(*clip, *currentSong, nextActive);
	if (nextActive != overlayActive || nextState != overlayChordState) {
		overlayActive = nextActive;
		overlayChordState = nextState;
		if (requestRenderIfChanged) {
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
		}
	}
}

void KeyboardScreen::checkNewInstrument(Instrument* newInstrument) {
	layout_list[clip().keyboardState.currentLayout]->checkNewInstrument(newInstrument);
}

bool KeyboardScreen::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	PadLEDs::RenderingLock lock;

	// We assume the whole screen is occupied
	memset(occupancyMask, 64, sizeof(uint8_t) * kDisplayHeight * (kDisplayWidth + kSideBarWidth));

	layout_list[clip().keyboardState.currentLayout]->renderPads(image);

	return true;
}

bool KeyboardScreen::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	layout_list[clip().keyboardState.currentLayout]->renderSidebarPads(image);

	if (occupancyMask) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			PadLEDs::refreshSidebarOccupancy(image[y], occupancyMask[y]);
		}
	}

	return true;
}

void KeyboardScreen::flashDefaultRootNote() {
	uiTimerManager.setTimer(TimerName::DEFAULT_ROOT_NOTE, kFlashTime);
	flashDefaultRootNoteOn = !flashDefaultRootNoteOn;
	requestRendering();
}

void KeyboardScreen::enterScaleMode(int32_t selectedRootNote) {
	auto requiredScaleMode = layout_list[clip().keyboardState.currentLayout]->requiredScaleMode();
	if (requiredScaleMode == RequiredScaleMode::Disabled) {
		return;
	}

	clip().yScroll = instrumentClipView.setupForEnteringScaleMode(selectedRootNote);

	if (display->haveOLED()) {
		currentSong->displayCurrentRootNoteAndScaleName();
	}
	else {
		displayCurrentScaleName();
	}

	evaluateActiveNotes();
	updateActiveNotes();

	requestRendering();
	setLedStates();
	if (display->haveOLED() && getCurrentUI() == this) {
		renderUIsForOled();
	}
}

void KeyboardScreen::exitScaleMode() {
	auto requiredScaleMode = layout_list[clip().keyboardState.currentLayout]->requiredScaleMode();
	if (requiredScaleMode == RequiredScaleMode::Enabled) {
		return;
	}

	clip().yScroll += instrumentClipView.setupForExitingScaleMode();

	evaluateActiveNotes();
	updateActiveNotes();

	requestRendering();
	setLedStates();
	if (display->haveOLED() && getCurrentUI() == this) {
		renderUIsForOled();
	}
}

void KeyboardScreen::setLedStates() {
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, true);
	InstrumentClipMinder::setLedStates();
}

void KeyboardScreen::drawNoteCode(int32_t noteCode) {
	// Might not want to actually do this...
	if (!getCurrentUI()->toClipMinder()) {
		return;
	}

	if (currentOutputType() != OutputType::KIT) {
		drawActualNoteCode(noteCode);
	}
}

bool KeyboardScreen::getAffectEntire() {
	return clip().affectEntire;
}

void KeyboardScreen::unscrolledPadAudition(int32_t velocity, int32_t note, bool shiftButtonDown) {
	// Ideally evaluateActiveNotes and InstrumentClipView::auditionPadAction should be harmonized
	// (even in the original keyboard_screen most of the non kit sounding was a copy from auditionPadAction)
	// but this refactor needs to wait for another day.
	// Until then we set the scroll to 0 during the auditioning
	int32_t yScrollBackup = clip().yScroll;
	clip().yScroll = trunc(note / 8) * 8;
	instrumentClipView.auditionPadAction(velocity, note % 8, shiftButtonDown);
	clip().yScroll = yScrollBackup;
}

uint8_t keyboardTickSquares[kDisplayHeight] = {255, 255, 255, 255, 255, 255, 255, 255};
const uint8_t keyboardTickColoursBasicRecording[kDisplayHeight] = {0, 0, 0, 0, 0, 0, 0, 0};
const uint8_t keyboardTickColoursLinearRecording[kDisplayHeight] = {0, 0, 0, 0, 0, 0, 0, 2};

void KeyboardScreen::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	InstrumentClip& curClip = clip();
	Output* output = curClip.output;
	deluge::hid::display::OLED::clearMainImage();

	// Top row: Output type + Section / clip name
	int32_t topY = OLED_MAIN_TOPMOST_PIXEL + 1;
	char const* typeLabel = (output->type == OutputType::KIT)        ? "KIT"
	                        : (output->type == OutputType::MIDI_OUT) ? "MIDI"
	                        : (output->type == OutputType::CV)       ? "CV"
	                                                                 : "SYNTH";
	canvas.drawString(typeLabel, 2, topY, kTextSpacingX, kTextSpacingY);
	char secBuf[20];
	bool white = curClip.isArrangementOnlyClip(); // No section: its section number is just a marker
	if (curClip.name.isEmpty()) {
		if (white) {
			snprintf(secBuf, sizeof(secBuf), "White");
		}
		else {
			snprintf(secBuf, sizeof(secBuf), "Sec %d", static_cast<int>(curClip.section + 1));
		}
	}
	else if (white) {
		snprintf(secBuf, sizeof(secBuf), "W:%s", curClip.name.get());
	}
	else {
		snprintf(secBuf, sizeof(secBuf), "%d:%s", static_cast<int>(curClip.section + 1), curClip.name.get());
	}
	canvas.drawStringAlignRight(secBuf, topY, kTextSpacingX, kTextSpacingY, OLED_MAIN_WIDTH_PIXELS - 2);

	// Middle: Output name
	int32_t nameY = (OLED_MAIN_HEIGHT_PIXELS == 64) ? (OLED_MAIN_TOPMOST_PIXEL + 17) : (OLED_MAIN_TOPMOST_PIXEL + 13);
	char nameBuffer[12];
	char const* name = view.getOutputDisplayName(output, nameBuffer, typeLabel);
	if (canvas.getStringWidthInPixels(name, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(name, nameY, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawString(name, 0, nameY, kTextTitleSpacingX, kTextTitleSizeY);
		deluge::hid::display::OLED::setupSideScroller(0, name, 0, OLED_MAIN_WIDTH_PIXELS, nameY,
		                                              nameY + kTextTitleSizeY, kTextTitleSpacingX, kTextTitleSizeY,
		                                              false);
	}

	// Bottom status bar: active keyboard layout + scale/chromatic + overlay badge
	int32_t dividerY = OLED_MAIN_HEIGHT_PIXELS - 10;
	for (int32_t x = 0; x < OLED_MAIN_WIDTH_PIXELS; x += 2) {
		canvas.drawPixel(x, dividerY);
	}
	int32_t botY = OLED_MAIN_HEIGHT_PIXELS - 7;
	char const* layoutName = deluge::l10n::get(layout_list[curClip.keyboardState.currentLayout]->name());
	canvas.drawString(layoutName, 2, botY, kTextSmallSpacingX, kTextSmallSizeY, 0, 62);

	int32_t rightX = OLED_MAIN_WIDTH_PIXELS - 2;
	if (!ClipOverlay::effectiveTarget(curClip, *currentSong).empty()) {
		constexpr char const* kOvl = "OVL";
		int32_t w = 3 * kTextSmallSpacingX + 3;
		rightX -= w;
		canvas.drawString(kOvl, rightX + 2, botY, kTextSmallSpacingX, kTextSmallSizeY);
		canvas.invertArea(rightX, w, botY - 1, botY + kTextSmallSizeY);
		rightX -= 3;
	}

	if (output->type != OutputType::KIT) {
		DEF_STACK_STRING_BUF(scaleBuf, 28);
		if (curClip.inScaleMode) {
			currentSong->getCurrentRootNoteAndScaleName(scaleBuf);
		}
		else {
			scaleBuf.append("Chromatic");
		}
		int32_t scaleW = static_cast<int32_t>(scaleBuf.size()) * kTextSmallSpacingX;
		int32_t scaleX = std::max<int32_t>(64, rightX - scaleW);
		canvas.drawString(scaleBuf.c_str(), scaleX, botY, kTextSmallSpacingX, kTextSmallSizeY, 0, rightX);
	}
	deluge::hid::display::OLED::markChanged();
}

void KeyboardScreen::graphicsRoutine() {
	updateOverlayChordState(true);

	int32_t newTickSquare;

	const uint8_t* colours = keyboardTickColoursBasicRecording;

	if (!playbackHandler.isEitherClockActive() || !currentSong->isClipActive(&clip())
	    || currentUIMode == UI_MODE_EXPLODE_ANIMATION || currentUIMode == UI_MODE_IMPLODE_ANIMATION
	    || playbackHandler.ticksLeftInCountIn) {
		newTickSquare = 255;
	}
	else {
		newTickSquare =
		    (uint64_t)(clip().lastProcessedPos + playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick())
		    * kDisplayWidth / clip().loopLength;
		if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
			newTickSquare = 255;
		}

		if (clip().getCurrentlyRecordingLinearly()) {
			colours = keyboardTickColoursLinearRecording;
		}
	}

	keyboardTickSquares[kDisplayHeight - 1] = newTickSquare;

	PadLEDs::setTickSquares(keyboardTickSquares, colours);
}

} // namespace deluge::gui::ui::keyboard
