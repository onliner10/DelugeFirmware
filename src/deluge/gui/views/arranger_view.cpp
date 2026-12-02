/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "gui/views/arranger_view.h"
#include "definitions_cxx.hpp"
#include "dsp/compressor/rms_feedback.h"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/section_colour.h"
#include "gui/context_menu/arranger_time_menu.h"
#include "gui/context_menu/audio_input_selector.h"
#include "gui/context_menu/confirm_action.h"
#include "gui/context_menu/stem_export/cancel_stem_export.h"
#include "gui/menu_item/colour.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "gui/ui/rename/rename_output_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_viewport.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/debug/log.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_engine.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/arranger_clip_helpers.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/consequence/consequence_arranger_params_time_inserted.h"
#include "model/consequence/consequence_clip_existence.h"
#include "model/consequence/consequence_clip_instance_change.h"
#include "model/consequence/consequence_clip_move_to_session.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/file_item.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include "util/functions.h"
#include "util/try.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <new>

extern "C" {
extern uint8_t currentlyAccessingCard;
#include "RZA1/uart/sio_char.h"
}
#include "gui/combos/gesture_list.h"
#include "gui/combos/tables.h"

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

// Gestures handled in this view, for command search (gui/combos/gesture_list.h)
namespace {
PLACE_SDRAM_RODATA constexpr deluge::gui::combos::Gesture const* kGestures[] = {
    &deluge::gui::combos::gesture::arranger::SongView,
    &deluge::gui::combos::gesture::arranger::ClipToSession,
    &deluge::gui::combos::gesture::arranger::ArrangerAutomation,
    &deluge::gui::combos::gesture::arranger::AffectEntire,
    &deluge::gui::combos::gesture::arranger::FollowPlayhead,
    &deluge::gui::combos::gesture::arranger::ExportMixdown,
    &deluge::gui::combos::gesture::arranger::RecordArming,
    &deluge::gui::combos::gesture::arranger::DeleteTrack,
    &deluge::gui::combos::gesture::arranger::TrackToAudio,
    &deluge::gui::combos::gesture::arranger::SongFx,
    &deluge::gui::combos::gesture::arranger::TrackType,
    &deluge::gui::combos::gesture::arranger::TrackPreset,
    &deluge::gui::combos::gesture::arranger::ClearArrangement,
    &deluge::gui::combos::gesture::arranger::PerformanceView,
    &deluge::gui::combos::gesture::arranger::RenameTrack,
    &deluge::gui::combos::gesture::arranger::SoloTrack,
    &deluge::gui::combos::gesture::arranger::MuteTrack,
    &deluge::gui::combos::gesture::arranger::MakeUnique,
    &deluge::gui::combos::gesture::arranger::MakeSection,
    &deluge::gui::combos::gesture::arranger::InstanceLength,
    &deluge::gui::combos::gesture::arranger::CopyInstance,
    &deluge::gui::combos::gesture::arranger::InstanceClip,
    &deluge::gui::combos::gesture::arranger::DragInstance,
    &deluge::gui::combos::gesture::arranger::TrackPresetTurn,
    &deluge::gui::combos::gesture::arranger::InsertTime,
    &deluge::gui::combos::gesture::arranger::TransposeSong,
    &deluge::gui::combos::gesture::arranger::MoveTrack,
    &deluge::gui::combos::gesture::arranger::PlayFromPad,
    &deluge::gui::combos::gesture::arranger::SwitchToArrangement,
    &deluge::gui::combos::gesture::arranger::SelectTime,
    &deluge::gui::combos::gesture::arranger::CutTime,
    &deluge::gui::combos::gesture::arranger::SelectionTime,
    &deluge::gui::combos::gesture::arranger::ClearTime,
    &deluge::gui::combos::gesture::arranger::EndTimeSelection,
    &deluge::gui::combos::gesture::arranger::MoveTime,
    &deluge::gui::combos::gesture::arranger::CopyTime,
    &deluge::gui::combos::gesture::arranger::LoopTime,
    &deluge::gui::combos::gesture::arranger::OpenClipInLoop,
    &deluge::gui::combos::gesture::arranger::SelectPart,
    &deluge::gui::combos::gesture::arranger::NamePart,
    &deluge::gui::combos::gesture::arranger::SwitchVersion,
    &deluge::gui::combos::gesture::arranger::DeleteVersion,
    &deluge::gui::combos::gesture::arranger::SelectionActions,
    &deluge::gui::combos::gesture::arranger::DeselectTime,
    &deluge::gui::combos::gesture::arranger::OpenHeldClip,
    &deluge::gui::combos::gesture::arranger::EditPadAlone,
    &deluge::gui::combos::gesture::arranger::InstanceActions,
};
} // namespace

deluge::gui::combos::Gestures deluge::gui::combos::arrangerGestures() {
	return kGestures;
}

using namespace deluge;
using namespace gui;

PLACE_SDRAM_BSS ArrangerView arrangerView{};

ArrangerView::ArrangerView() {
	doingAutoScrollNow = false;

	lastInteractedOutputIndex = 0;
	lastInteractedPos = -1;
	lastInteractedSection = 0;
	lastInteractedClipInstance = nullptr;

	lastInteractedArrangementPos = -1;
}

namespace {
constexpr uint32_t timeSelectionScreenUIModes[] = {UI_MODE_MIDI_LEARN, UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                                   UI_MODE_HORIZONTAL_ZOOM, 0};
} // namespace

void ArrangerView::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	if (stemExport.processStarted) {
		if (stemExport.exportMixdown) {
			stemExport.displayStemExportProgressOLED(StemExportType::MIXDOWN);
		}
		else {
			stemExport.displayStemExportProgressOLED(StemExportType::TRACK);
		}
	}
	else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		Output* output = outputsOnScreen[yPressedEffective];
		view.displayOutputName(output);
		renderAuditionOverlayOLED(canvas, output);
	}
	else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {
		renderHeldInstanceOLED(canvas);
	}
	else if (uniqueSliceAnchor.active && currentUIMode == UI_MODE_NONE && uniqueSliceAnchorOutputValid()) {
		renderUniqueSliceAnchorOLED(canvas);
	}
	else if (shiftMarkerShown && currentUIMode == UI_MODE_NONE) {
		renderShiftMarkerOLED(canvas);
	}
	else if (currentUIMode == UI_MODE_MIDI_LEARN && !timeSelectionActive) {
		renderLearnHintOLED(canvas);
	}
	else if (timeSelectionActive && isUIModeWithinRange(timeSelectionScreenUIModes)) {
		// Zooming (◄► held and turned) re-renders here, so keep the selection screen up through it
		renderTimeSelectionOLED(canvas);
	}
	else {
		renderNormalOLED(canvas);
	}
}

void ArrangerView::moveClipToSession() {
	Output* output = outputsOnScreen[yPressedEffective];
	ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);
	Clip* clip = clipInstance->clip;

	// Empty ClipInstance - can't do
	if (!clip) {
		display->displayPopup(
		    deluge::l10n::get(deluge::l10n::String::STRING_FOR_EMPTY_CLIP_INSTANCES_CANT_BE_MOVED_TO_THE_SESSION));
	}

	else {
		// Clip already exists in session - just go to it
		if (!clip->isArrangementOnlyClip()) {
			int32_t index = currentSong->sessionClips.getIndexForClip(clip);
			currentSong->songViewYScroll = index - yPressedEffective;
		}

		// Or, arrangement-only Clip needs moving to session
		else {
			int32_t intendedIndex = currentSong->songViewYScroll + yPressedEffective;

			if (intendedIndex < 0) {
				currentSong->songViewYScroll -= intendedIndex;
				intendedIndex = 0;
			}

			else if (intendedIndex > currentSong->sessionClips.getNumElements()) {
				currentSong->songViewYScroll -= intendedIndex - currentSong->sessionClips.getNumElements();
				intendedIndex = currentSong->sessionClips.getNumElements();
			}

			Error error = moveArrangementOnlyClipToSession(
			    clip, intendedIndex, currentSong->getLowestSectionWithNoSessionClipForOutput(output));
			if (error != Error::NONE) {
				display->displayError(error);
				return;
			}
		}

		goToSongView();

		if (currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeRows) {
			currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
			sessionView.selectedClipYDisplay = yPressedEffective;
			sessionView.selectedClipPressYDisplay = yPressedActual;
			sessionView.selectedClipPressXDisplay = xPressed;
		}
		else {
			currentUIMode = UI_MODE_NONE;
		}

		sessionView.performActionOnPadRelease = false;
		view.setActiveModControllableTimelineCounter(clip);
	}
}

/// Turns an arrangement-only (white) clip into a session clip in the first section where this output has no clip,
/// staying in the arranger. Returns false, with a popup, if it couldn't.
bool ArrangerView::makeClipIntoSectionClip(Output* output, Clip* clip) {
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
		return false;
	}

	// Not getLowestSectionWithNoSessionClipForOutput(): that returns section 1 when there's no free one
	std::array<bool, kMaxNumSections> section_used{};
	int32_t insert_index = currentSong->sessionClips.getNumElements();
	for (int32_t c = 0; c < currentSong->sessionClips.getNumElements(); c++) {
		Clip* session_clip = currentSong->sessionClips.getClipAtIndex(c);
		if (session_clip->output == output) {
			if (session_clip->section < kMaxNumSections) {
				section_used[session_clip->section] = true;
			}
			insert_index = c + 1; // Keep this output's clips together in rows layout
		}
	}

	int32_t section = 0;
	while (section < kMaxNumSections && section_used[section]) {
		section++;
	}
	if (section == kMaxNumSections) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_FREE_SECTION));
		return false;
	}

	Error error = moveArrangementOnlyClipToSession(clip, insert_index, section);
	if (error != Error::NONE) {
		display->displayError(error);
		return false;
	}
	return true;
}

/// Moves an arrangement-only clip into sessionClips, giving it a section, as one undoable step
Error ArrangerView::moveArrangementOnlyClipToSession(Clip* clip, int32_t session_index, uint8_t section) {
	int32_t arrangement_only_index = currentSong->arrangementOnlyClips.getIndexForClip(clip);
	if (arrangement_only_index == -1) {
		return Error::BUG;
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();

	Error error = currentSong->sessionClips.insertClipAtIndex(clip, session_index);
	if (error != Error::NONE) {
		return error;
	}
	currentSong->arrangementOnlyClips.deleteAtIndex(arrangement_only_index);
	clip->section = section;

	if (action.addNew<ConsequenceClipMoveToSession>(clip, arrangement_only_index, session_index) == nullptr) {
		// Earlier undo steps would no longer match the song
		actionLogger.resetHistory(UndoBarrier::LOW_MEMORY);
		return Error::NONE;
	}

	// The clip moved within the "all clips" order that the action's per-clip view states are indexed by
	action.dropClipStates();

	return Error::NONE;
}

void ArrangerView::goToSongView() {
	onLeaveArrangerToSession(); // It lasts through a visit to a clip, not leaving the arranger
	currentSong->xScroll[NAVIGATION_CLIP] = currentSong->xScrollForReturnToSongView;
	currentSong->xZoom[NAVIGATION_CLIP] = currentSong->xZoomForReturnToSongView;
	changeRootUI(&sessionView);
}

ActionResult ArrangerView::handleButton(deluge::gui::combos::ButtonInput const& in) {
	using namespace deluge::gui::combos;
	bool on = in.on();
	bool inCardRoutine = in.inCardRoutine();

	// when stem export process has started,
	// do not action anybutton presses except BACK to cancel the process
	if (!in.is(route::CancelStemExport) && stemExport.processStarted) {
		return ActionResult::DEALT_WITH;
	}

	if (uniqueSliceAnchor.active) {
		if (in.is(route::Shift)) {
			if (!on) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}
				commitPendingUniqueAnchor();
			}
			return ActionResult::NOT_DEALT_WITH; // Let Buttons::commandToggleShift run
		}
		if (in.is(route::CancelUniqueSlice)) {
			if (on) {
				cancelPendingUniqueAnchor(true);
			}
			return ActionResult::DEALT_WITH;
		}
		if (in.is(route::EditUniqueSlice)) {
			if (on) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}
				editPendingUniqueAnchor();
			}
			return ActionResult::DEALT_WITH;
		}
		if (on) {
			cancelPendingUniqueAnchor(false);
		}
	}

	OutputType newOutputType;

	// Learn: Learn + pads select time; a tap on its own ends the selection
	if (in.is(gesture::arranger::EndTimeSelection)) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		timeSelectionLearnButton(on);
		ActionResult result = TimelineView::handleButton(in);
		if (!on && timeSelectionActive) {
			indicator_leds::setLedState(IndicatorLED::LEARN, true);
		}
		if (!on) {
			uiNeedsRendering(this, 0xFFFFFFFF, 0); // The parts shown while Learn was held go
			if (pendingPartName) {
				openPartNameEditor();
			}
			else {
				renderDisplay();
			}
		}
		else {
			if (currentSong->arrangerParts.size() > 0) {
				uiNeedsRendering(this, 0xFFFFFFFF, 0); // Show the parts
			}
			renderDisplay(); // Show Learn hints on OLED
		}
		return result;
	}

	// Learn + Select names the selection as a part
	if (in.is(gesture::arranger::NamePart) && on && currentUIMode == UI_MODE_MIDI_LEARN) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (partsSelectButton()) {
			return ActionResult::DEALT_WITH;
		}
	}

	// Back with a selection just made ends it (after that, Back undoes as always)
	if (in.is(gesture::arranger::DeselectTime) && on && timeSelectionActive) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (timeSelectionBackButton()) {
			return ActionResult::DEALT_WITH;
		}
	}

	// Select with a selection opens what can be done with it
	if (in.is(gesture::arranger::SelectionActions) && on && timeSelectionActive && !held(route::Shift)) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (timeSelectionSelectButton()) {
			return ActionResult::DEALT_WITH;
		}
	}

	// Play while holding a pad in the selection loops it
	if (in.is(gesture::arranger::LoopTime) && on && timeSelectionGrab.held) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (timeSelectionPlayButton()) {
			return ActionResult::DEALT_WITH;
		}
	}

	// Shift + Save/Delete cuts the selected time out
	if (in.is(gesture::arranger::CutTime) && currentUIMode == UI_MODE_NONE && timeSelectionActive) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (on) {
			editSelectedTime(TimeEdit::CUT);
		}
		return ActionResult::DEALT_WITH;
	}

	// Learn + Song switches arrangement versions A and B
	if (in.is(gesture::arranger::SwitchVersion) && on && currentUIMode == UI_MODE_MIDI_LEARN) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (versionSongButton(in)) {
			return ActionResult::DEALT_WITH;
		}
	}

	// Song button
	if (in.is(gesture::arranger::SongView)) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (currentUIMode == UI_MODE_NONE) {
				goToSongView();
			}
			else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && in.is(gesture::arranger::ClipToSession)) {
				moveClipToSession();
			}
		}
	}

	// Clip button: enters automation view, or opens the held clip instance (even if 1 pad wide)
	else if (in.is(gesture::arranger::ArrangerAutomation)) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && in.is(gesture::arranger::OpenHeldClip)) {
				openHeldClipInstance();
			}
			else if (currentUIMode == UI_MODE_NONE) {
				automationView.onArrangerView = true;
				changeRootUI(&automationView);
			}
		}
	}

	// Affect-entire button
	else if (in.is(gesture::arranger::AffectEntire)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			currentSong->affectEntire = !currentSong->affectEntire;
			// setLedStates();
			view.setActiveModControllableTimelineCounter(currentSong);
		}
	}

	// Cross-screen button
	else if (in.is(gesture::arranger::FollowPlayhead)) {
		if (!on && currentUIMode == UI_MODE_NONE) {
			// if another button wasn't pressed while cross screen was held
			if (Buttons::considerCrossScreenReleaseForCrossScreenMode) {

				// Following, but scrolled away from the playhead: go back to it rather than stop following
				if (currentSong->arrangerAutoScrollModeActive && !doingAutoScrollNow && arrangement.hasPlaybackActive()
				    && !playbackHandler.ticksLeftInCountIn) {
					jumpToPlayhead();
					return ActionResult::DEALT_WITH;
				}

				currentSong->arrangerAutoScrollModeActive = !currentSong->arrangerAutoScrollModeActive;
				indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, currentSong->arrangerAutoScrollModeActive);

				if (currentSong->arrangerAutoScrollModeActive) {
					reassessWhetherDoingAutoScroll();
				}
				else {
					doingAutoScrollNow = false;
				}
			}
		}
	}

	// Record button - adds to what MatrixDriver does with it
	else if (in.is(gesture::arranger::RecordArming)) {
		if (on) {
			// trigger stem export when pressing record while holding save
			if (isUIModeActive(UI_MODE_HOLDING_SAVE_BUTTON) && in.is(gesture::arranger::ExportMixdown)) {
				if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
				}
				else {
					if (inCardRoutine) {
						return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
					}
					if (stemExport.exportMixdown) {
						stemExport.startStemExportProcess(StemExportType::MIXDOWN);
					}
					else {
						stemExport.startStemExportProcess(StemExportType::TRACK);
					}
					return ActionResult::DEALT_WITH;
				}
			}

			else {
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, 500);
				blinkOn = true;
			}
		}
		else {
			if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
				currentUIMode = UI_MODE_NONE;
				PadLEDs::reassessGreyout(false);
				uiNeedsRendering(this, 0, 0xFFFFFFFF);
			}
		}
		return ActionResult::NOT_DEALT_WITH; // Make the MatrixDriver do its normal thing with it too
	}

	// cancel stem export process
	else if (in.is(route::CancelStemExport) && isUIModeActive(UI_MODE_STEM_EXPORT)) {
		if (on) {
			bool available = context_menu::cancelStemExport.setupAndCheckAvailability();

			if (available) {
				display->setNextTransitionDirection(1);
				openUI(&context_menu::cancelStemExport);
			}
		}
	}

	// Save/delete button with row held
	else if (in.is(gesture::arranger::DeleteTrack)
	         && (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION
	             || currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (on) {
			if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {
				deleteHeldClipInstance();
			}
			else {
				deleteOutput();
			}
		}
	}

	// Select encoder button
	else if (in.is(gesture::arranger::SongFx) && !held(route::Shift)) {
		if (on && currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && in.is(gesture::arranger::TrackToAudio)) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			changeOutputToAudio();
		}
		else if (on && currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && in.is(gesture::arranger::InstanceActions)) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			openInstanceMenu();
		}
		// open Song / Arranger menu
		else if (on && currentUIMode == UI_MODE_NONE) {
			display->setNextTransitionDirection(1);
			soundEditor.setup();
			openUI(&soundEditor);
		}
	}

	// Which-instrument-type buttons
	else if (in.is(gesture::arranger::TrackType)) {
		newOutputType = OutputType::SYNTH;

doChangeOutputType:
		if (on && currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && !held(route::Shift)) {

			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			Output* output = outputsOnScreen[yPressedEffective];

			// Don't allow converting audio output to instrument
			if (output->type == OutputType::AUDIO) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CONVERT_TYPE));
			}

			// Instruments - just change type
			else {
				// don't allow clip type change if any clip instances belong to this
				// output are not empty
				// only impose this restriction if switching to/from kit clip
				if (((output->type == OutputType::KIT) || (newOutputType == OutputType::KIT)) && !output->isEmpty()) {
					display->displayPopup(display->haveOLED() ? "Clear track to switch Kit" : "CLER");
					return ActionResult::DEALT_WITH;
				}

				// If load button held, go into LoadInstrumentPresetUI
				// (the entry names the synth one; kit, MIDI and CV go the same way)
				if (in.is(gesture::arranger::TrackPreset) || held(route::TrackTypePreset)) {

					// Can't do that for MIDI or CV tracks though
					if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
						goto doActualSimpleChange;
					}

					if (!output) {
						return ActionResult::DEALT_WITH;
					}

					currentUIMode = UI_MODE_NONE;
					endAudition(output);

					loadInstrumentPresetUI.setupLoadInstrument(newOutputType, (Instrument*)output, nullptr);
					openUI(&loadInstrumentPresetUI);
				}

				// Otherwise, just change the instrument type
				else {
doActualSimpleChange:
					changeOutputType(newOutputType);
				}
			}
		}
	}

	else if (in.is(route::TrackTypeKit)) {
		newOutputType = OutputType::KIT;
		goto doChangeOutputType;
	}

	else if (in.is(route::TrackTypeMidi)) {
		newOutputType = OutputType::MIDI_OUT;
		goto doChangeOutputType;
	}

	else if (in.is(route::TrackTypeCv)) {
		newOutputType = OutputType::CV;
		goto doChangeOutputType;
	}

	// Back button with <> button held
	else if (in.is(gesture::arranger::ClearArrangement) && currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			// With a time selection, only what's in it
			if (timeSelectionActive && in.is(gesture::arranger::ClearTime)) {
				editSelectedTime(TimeEdit::CLEAR);
			}
			else {
				requestClearArrangement();
			}
		}
	}

	else if (in.is(gesture::arranger::PerformanceView)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			performanceView.timeKeyboardShortcutPress = AudioEngine::audioSampleTimer;
			changeRootUI(&performanceView);
		}
	}

	else if (in.is(route::ShowScaleButton)) {
		if (on && !held(route::Shift)) {
			// The arranger's OLED doesn't keep the key on screen (the minimap is there), so always show it
			currentSong->displayCurrentRootNoteAndScaleName();
		}
	}

	else {
		return TimelineView::handleButton(in);
	}

	return ActionResult::DEALT_WITH;
}

void ArrangerView::deleteOutput() {

	Output* output = outputsOnScreen[yPressedEffective];
	if (!output) {
		return;
	}

	if (currentSong->getNumOutputs() <= 1) {
		display->displayPopup(display->haveOLED() ? "Can't delete final track" : "LAST");
		return;
	}

	for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
		if (output->clipInstances.getElement(i)->clip) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_DELETE_ALL_TRACKS_CLIPS_FIRST));
			return;
		}
	}

	if (currentSong->getSessionClipWithOutput(output)) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_TRACK_STILL_HAS_CLIPS_IN_SESSION));
		return;
	}

	// The other arrangement version still plays it
	if (currentSong->arrangementVersion.usesOutput(output)) {
		char buffer[40];
		char other = (currentSong->arrangementVersion.liveLetter() == 'A') ? 'B' : 'A';
		snprintf(buffer, sizeof(buffer), display->haveOLED() ? "Track is used in arrangement %c" : "USED", other);
		display->displayPopup(buffer);
		return;
	}

	auditionEnded();
	deluge::gui::context_menu::confirmAction.openDeleteArrangerTrack(output);
}

void ArrangerView::confirmDeleteOutput(Output* output) {
	if (!currentSong || !output) {
		return;
	}

	bool found = false;
	for (Output* o = currentSong->firstOutput; o; o = o->next) {
		if (o == output) {
			found = true;
			break;
		}
	}
	if (!found || currentSong->getNumOutputs() <= 1) {
		return;
	}

	for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
		if (output->clipInstances.getElement(i)->clip) {
			return;
		}
	}

	if (currentSong->getSessionClipWithOutput(output) || currentSong->arrangementVersion.usesOutput(output)) {
		return;
	}

	// Undo steps can still point at this track (e.g. a white clip's instance deleted earlier) and would revert onto it
	// once it's freed. As with deleting a session clip, the history can't reach past this
	actionLogger.resetHistory(UndoBarrier::DELETE_CLIP);

	output->clipInstances.empty(); // Because none of these have Clips, this is ok
	output->cutAllSound();
	currentSong->retireOutput(*output, OutputFate::DELETE_OR_HIBERNATE);

	repopulateOutputsOnScreen(true);
}

void ArrangerView::clearArrangement() {

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGEMENT_CLEARED));

	if (arrangement.hasPlaybackActive()) {
		playbackHandler.endPlayback();
	}

	ActionScope actionScope(ActionType::ARRANGEMENT_CLEAR, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	recordArrangerPartsForUndo(action);
	currentSong->arrangerParts.clear();

	// if this setting is on, clearing of automation is restricted to automation view
	if (!FlashStorage::automationClear) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		currentSong->paramManager.deleteAllAutomation(action, modelStack);
	}

	// We go through deleting the ClipInstances one by one. This is actually quite inefficient, but complicated to
	// improve on because the deletion of the Clips themselves, where there are arrangement-only ones, causes the
	// calling of output->pickAnActiveClipIfPossible. So we have to ensure that extra ClipInstances don't exist at any
	// instant in time, or else it'll look at those to pick the new activeClip, which might not exist anymore.
	for (Output* output = currentSong->firstOutput; output; output = output->next) {
		for (int32_t i = output->clipInstances.getNumElements() - 1; i >= 0; i--) {
			deleteClipInstance(output, i, output->clipInstances.getElement(i), action, false);
		}
	}

	if (currentSong->xScroll[NAVIGATION_ARRANGEMENT] > 0) {
		scrollToPos(0, true);
		action.updateAfterState();
	}

	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

void ArrangerView::requestClearArrangement() {
	if (!arrangementHasContent()) {
		display->displayPopup(display->haveOLED() ? "Already empty" : "EMPT");
		return;
	}
	if (currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		currentUIMode = UI_MODE_NONE;
	}
	context_menu::arrangerConfirmMenu.open(context_menu::ArrangerConfirmMenu::Action::CLEAR_ARRANGEMENT);
}

void ArrangerView::clearArrangementConfirmed() {
	clearArrangement();
	renderDisplay();
}

void ArrangerView::renderAuditionOverlayOLED(deluge::hid::display::oled_canvas::Canvas& canvas, Output* output) {
	if (output == nullptr) {
		return;
	}
#if OLED_MAIN_HEIGHT_PIXELS == 64
	constexpr int32_t kBottomY = OLED_MAIN_TOPMOST_PIXEL + 44;
#else
	constexpr int32_t kBottomY = OLED_MAIN_TOPMOST_PIXEL + 31;
#endif
	char info[36];
	if (arrangement.isPreviewing() && arrangement.previewOutput == output) {
		char range[24];
		formatTimeRange(arrangement.previewStartPos, arrangement.previewEndPos, range, sizeof(range));
		snprintf(info, sizeof(info), "Preview: %s", range);
		if (canvas.getStringWidthInPixels(info, kTextSpacingY) > OLED_MAIN_WIDTH_PIXELS) {
			snprintf(info, sizeof(info), "Play: %s", range);
		}
	}
	else {
		snprintf(info, sizeof(info), "%s",
		         (output->type == OutputType::AUDIO) ? "^v:move  Sel:mode" : "^v:move  Sel:preset");
	}
	canvas.drawStringCentred(info, kBottomY, kTextSpacingX, kTextSpacingY);
	deluge::hid::display::OLED::markChanged();
}

void ArrangerView::renderHeldInstanceOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	if (pressedClipInstanceOutput == nullptr || pressedClipInstanceIndex < 0
	    || pressedClipInstanceIndex >= pressedClipInstanceOutput->clipInstances.getNumElements()) {
		sessionView.renderOLED(canvas);
		return;
	}
	ClipInstance* clipInstance = pressedClipInstanceOutput->clipInstances.getElement(pressedClipInstanceIndex);
	if (clipInstance == nullptr) {
		sessionView.renderOLED(canvas);
		return;
	}

	deluge::hid::display::OLED::clearMainImage();
	char const* title = pressedClipInstanceOutput->name.isEmpty() ? "Track" : pressedClipInstanceOutput->name.get();
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
	if (canvas.getStringWidthInPixels(title, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(title, yPos, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawStringCentred(title, yPos + 1, kTextSpacingX, kTextSpacingY);
	}

	yPos += kTextTitleSizeY + 3;
	char lenText[20];
	formatTimeLength(clipInstance->length, lenText, sizeof(lenText));
	char line0[36];
	Clip* clip = clipInstance->clip;
	if (clip == nullptr) {
		snprintf(line0, sizeof(line0), "Empty  %s", lenText);
	}
	else if (clip->isArrangementOnlyClip()) {
		snprintf(line0, sizeof(line0), "White  %s", lenText);
	}
	else {
		snprintf(line0, sizeof(line0), "Sec %d  %s", static_cast<int>(clip->section) + 1, lenText);
	}

	bool singlePad = clipInstance->pos >= getPosFromSquare(xPressed)
	                 && clipInstance->pos + clipInstance->length <= getPosFromSquare(xPressed + 1);
	char const* actionHint = singlePad     ? "Tap: del  Clip: open"
	                         : pressedHead ? "Tap: del  Pad: resize"
	                                       : "Tap: open  Pad: size";
	char const* lines[3] = {
	    line0,
	    "Select: clip actions",
	    actionHint,
	};
	for (char const* line : lines) {
		canvas.drawString(line, 0, yPos, kTextSpacingX, kTextSpacingY);
		yPos += kTextSpacingY;
	}
	deluge::hid::display::OLED::markChanged();
}

namespace {

ClipInstance* findValidInstance(Output* output, int32_t instancePos, int32_t* outIndex = nullptr) {
	if (output == nullptr || currentSong == nullptr) {
		return nullptr;
	}
	bool outputExists = false;
	for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
		if (o == output) {
			outputExists = true;
			break;
		}
	}
	if (!outputExists) {
		return nullptr;
	}
	int32_t i = output->clipInstances.search(instancePos, GREATER_OR_EQUAL);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (clipInstance == nullptr || clipInstance->pos != instancePos) {
		return nullptr;
	}
	if (outIndex != nullptr) {
		*outIndex = i;
	}
	return clipInstance;
}

} // namespace

void ArrangerView::openHeldClipInstance() {
	if (pressedClipInstanceOutput == nullptr || pressedClipInstanceIndex < 0
	    || pressedClipInstanceIndex >= pressedClipInstanceOutput->clipInstances.getNumElements()) {
		return;
	}
	Output* output = pressedClipInstanceOutput;
	ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);
	if (clipInstance == nullptr) {
		return;
	}
	actionOnDepress = false;
	if (!clipInstance->clip) {
		createNewClipForClipInstance(output, clipInstance);
	}
	if (clipInstance->clip) {
		transitionToClipView(clipInstance, getPosFromSquare(xPressed));
	}
}

void ArrangerView::deleteHeldClipInstance() {
	if (!pressedClipInstanceIsInValidPosition || pressedClipInstanceOutput == nullptr || pressedClipInstanceIndex < 0
	    || pressedClipInstanceIndex >= pressedClipInstanceOutput->clipInstances.getNumElements()) {
		return;
	}
	Output* output = pressedClipInstanceOutput;
	ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);
	if (clipInstance == nullptr) {
		return;
	}
	actionOnDepress = false;
	deleteClipInstance(output, clipInstance);
	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGER_CLIP_DELETED));
}

void ArrangerView::openInstanceMenu() {
	if (!pressedClipInstanceIsInValidPosition || pressedClipInstanceOutput == nullptr || pressedClipInstanceIndex < 0
	    || pressedClipInstanceIndex >= pressedClipInstanceOutput->clipInstances.getNumElements()) {
		return;
	}
	Output* output = pressedClipInstanceOutput;
	ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);
	if (clipInstance == nullptr) {
		return;
	}
	int32_t instancePos = clipInstance->pos;
	int32_t squareStart = getPosFromSquare(xPressed);
	int32_t splitPos = (squareStart > instancePos) ? squareStart : getPosFromSquare(xPressed + 1);
	int8_t y = yPressedEffective;
	actionOnDepress = false;
	exitSubModeWithoutAction();
	context_menu::arrangerInstanceMenu.open(output, instancePos, splitPos, y);
}

bool ArrangerView::canDoInstanceAction(Output* output, int32_t instancePos, int32_t splitPos,
                                       InstanceAction action) const {
	ClipInstance* clipInstance = findValidInstance(output, instancePos);
	if (clipInstance == nullptr) {
		return false;
	}
	Clip* clip = clipInstance->clip;
	switch (action) {
	case InstanceAction::OPEN_CLIP:
	case InstanceAction::DELETE_INSTANCE:
		return true;
	case InstanceAction::SPLIT_HERE:
		return splitPos > instancePos && splitPos < instancePos + clipInstance->length
		       && (clip == nullptr || !clip->getCurrentlyRecordingLinearly());
	case InstanceAction::TOGGLE_UNIQUE:
		return clip != nullptr && !clip->getCurrentlyRecordingLinearly();
	case InstanceAction::MOVE_TO_SESSION:
		return clip != nullptr;
	}
	return false;
}

bool ArrangerView::isInstanceClipUnique(Output* output, int32_t instancePos) const {
	ClipInstance* clipInstance = findValidInstance(output, instancePos);
	return clipInstance != nullptr && clipInstance->clip != nullptr && clipInstance->clip->isArrangementOnlyClip();
}

void ArrangerView::toggleClipInstanceUnique(Output* output, int32_t instancePos, int8_t yDisplay) {
	ClipInstance* clipInstance = findValidInstance(output, instancePos);
	if (clipInstance == nullptr || clipInstance->clip == nullptr
	    || clipInstance->clip->getCurrentlyRecordingLinearly()) {
		return;
	}
	Clip* oldClip = clipInstance->clip;
	if (oldClip->isArrangementOnlyClip()) {
		if (makeClipIntoSectionClip(output, oldClip)) {
			uiNeedsRendering(this);
			char buffer[40];
			snprintf(buffer, sizeof(buffer), display->haveOLED() ? "White clip is now section %d" : "SEC%d",
			         static_cast<int>(oldClip->section) + 1);
			display->displayPopup(buffer);
		}
		return;
	}
	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	if (!action) {
		actionLogger.resetHistory(UndoBarrier::LOW_MEMORY); // Can't record it, and earlier steps would no longer match
	}
	Error error = arrangement.doUniqueCloneOnClipInstance(clipInstance, clipInstance->length, true, action);
	if (error != Error::NONE) {
		display->displayError(error);
	}
	else {
		if (yDisplay >= 0 && yDisplay < kDisplayHeight) {
			uiNeedsRendering(this, 1 << yDisplay, 0);
		}
		else {
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
		}
		display->displayPopup(display->haveOLED() ? "Made unique (white clip)" : "UNIQ");
	}
}

void ArrangerView::moveClipInstanceToSession(Output* output, int32_t instancePos, int8_t yDisplay) {
	int32_t idx = -1;
	ClipInstance* clipInstance = findValidInstance(output, instancePos, &idx);
	if (clipInstance == nullptr || clipInstance->clip == nullptr || yDisplay < 0 || yDisplay >= kDisplayHeight
	    || outputsOnScreen[yDisplay] != output) {
		return;
	}
	yPressedEffective = yDisplay;
	yPressedActual = yDisplay;
	pressedClipInstanceOutput = output;
	pressedClipInstanceIndex = idx;
	moveClipToSession();
	// Unlike the hold-pad + Song chord, no pad is held after picking from the menu: don't latch clip-pressed mode
	if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		currentUIMode = UI_MODE_NONE;
	}
}

void ArrangerView::deleteClipInstanceAt(Output* output, int32_t instancePos) {
	int32_t idx = -1;
	ClipInstance* clipInstance = findValidInstance(output, instancePos, &idx);
	if (clipInstance == nullptr) {
		return;
	}
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);
	arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, clipInstance->clip,
	                      nullptr);
	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	deleteClipInstance(output, idx, clipInstance, actionScope.ref());
	actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);
	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGER_CLIP_DELETED));
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
}

void ArrangerView::doInstanceAction(Output* output, int32_t instancePos, int32_t splitPos, int8_t yDisplay,
                                    InstanceAction action) {
	switch (action) {
	case InstanceAction::OPEN_CLIP: {
		ClipInstance* clipInstance = findValidInstance(output, instancePos);
		if (clipInstance == nullptr) {
			return;
		}
		yPressedEffective = yDisplay;
		if (!clipInstance->clip) {
			createNewClipForClipInstance(output, clipInstance);
		}
		if (clipInstance->clip) {
			transitionToClipView(clipInstance, splitPos);
		}
		break;
	}
	case InstanceAction::SPLIT_HERE:
		splitClipInstanceAt(output, instancePos, splitPos);
		break;
	case InstanceAction::TOGGLE_UNIQUE:
		toggleClipInstanceUnique(output, instancePos, yDisplay);
		break;
	case InstanceAction::MOVE_TO_SESSION:
		moveClipInstanceToSession(output, instancePos, yDisplay);
		break;
	case InstanceAction::DELETE_INSTANCE:
		deleteClipInstanceAt(output, instancePos);
		break;
	}
}

bool ArrangerView::opened() {
	automationView.onArrangerView = false;
	pendingPartName = false; // A Learn + Select left over from before must not open the name editor later
	// A selection (and its loop) stays while a clip is visited, so a looped part can be worked on in context
	if (timeSelectionSong != currentSong) {
		timeSelectionActive = false;
		arrangement.clearLoop();
	}
	timeSelectionGesture.hasAnchor = false;
	timeSelectionGrab.held = false;
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;

	mustRedrawTickSquares = true;

	focusRegained();

	bool renderingToStore = (currentUIMode == UI_MODE_ANIMATION_FADE);
	if (renderingToStore) {
		renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
		renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
	}
	else {
		uiNeedsRendering(this);
	}

	return true;
}

void ArrangerView::setLedStates() {

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, currentSong->arrangerAutoScrollModeActive);

#ifdef currentClipStatusButtonX
	view.switchOffCurrentClipPad();
#endif
}

void ArrangerView::focusRegained() {
	pendingPartName = false;
	currentSong->clearPlayWindows(); // Loop view only lives inside a Clip
	view.focusRegained();
	// A UI opened on top (e.g. the sound editor) may have eaten the held pad's release, which would leave a later
	// plain tap moving the selection
	timeSelectionGrab.held = false;
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;
	if (timeSelectionActive) {
		indicator_leds::setLedState(IndicatorLED::LEARN, true);
	}

	repopulateOutputsOnScreen(false);

	renderDisplay();
	if (currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW) {
		view.setActiveModControllableTimelineCounter(currentSong);
	}

	indicator_leds::setLedState(IndicatorLED::BACK, false);

	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	setLedStates();

	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);

	currentSong->lastClipInstanceEnteredStartPos = 0;

	if (!doingAutoScrollNow) {
		reassessWhetherDoingAutoScroll(); // Can start, but can't stop
	}
}

void ArrangerView::repopulateOutputsOnScreen(bool doRender) {
	// First, clear out the Outputs onscreen
	memset(outputsOnScreen, 0, sizeof(outputsOnScreen));

	Output* output = currentSong->firstOutput;
	int32_t row = 0 - currentSong->arrangementYScroll;
	while (output) {
		if (row >= kDisplayHeight) {
			break;
		}
		if (row >= 0) {
			outputsOnScreen[row] = output;
		}
		row++;
		output = output->next;
	}

	mustRedrawTickSquares = true;

	if (doRender) {
		// use root UI in case this is called from performance view
		requestRendering(getRootUI());
	}
}

bool ArrangerView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (view.potentiallyRenderVUMeter(image)) {
		return true;
	}

	for (int32_t i = 0; i < kDisplayHeight; i++) {
		if (whichRows & (1 << i)) {
			drawMuteSquare(i, image[i]);
			drawAuditionSquare(i, image[i]);
		}
	}
	return true;
}

void ArrangerView::drawMuteSquare(int32_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth];

	// If no Instrument, black
	if (!outputsOnScreen[yDisplay]) {
		thisColour = colours::black;
	}

	else if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING && outputsOnScreen[yDisplay]->armedForRecording) {
		if (blinkOn) {
			if (outputsOnScreen[yDisplay]->wantsToBeginArrangementRecording()) {
				thisColour = {255, 1, 0};
			}
			else {
				thisColour = {60, 25, 15};
			}
		}
		else {
			thisColour = colours::black;
		}
	}

	// Soloing - blue
	else if (outputsOnScreen[yDisplay]->soloingInArrangementMode) {
		thisColour = menu_item::soloColourMenu.getRGB();
	}

	// Or if not soloing...
	else {

		// Muted - yellow
		if (outputsOnScreen[yDisplay]->mutedInArrangementMode) {
			thisColour = menu_item::mutedColourMenu.getRGB();
		}

		// Otherwise, green
		else {
			thisColour = menu_item::activeColourMenu.getRGB();
		}

		if (currentSong->getAnyOutputsSoloingInArrangement()) {
			thisColour = thisColour.dull();
		}
	}
}

void ArrangerView::drawAuditionSquare(int32_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth + 1];

	if (view.midiLearnFlashOn) {
		Output* output = outputsOnScreen[yDisplay];

		if (!output || output->type == OutputType::AUDIO) {
			goto drawNormally;
		}

		Instrument* melodicInstrument = (Instrument*)output;

		// If MIDI command already assigned...
		if (melodicInstrument->midiInput.containsSomething()) {
			thisColour = colours::midi_command;
		}

		// Or if not assigned but we're holding it down...
		else if (view.isLearningInstrumentInput(melodicInstrument)) {
			thisColour = colours::red.dim();
		}
		else {
			goto drawNormally;
		}
	}

	else {
drawNormally:
		if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && yDisplay == yPressedEffective) {
			thisColour = colours::red;
		}
		else {
			thisColour = colours::black;
		}
	}
}

ModelStackWithNoteRow* ArrangerView::getNoteRowForAudition(ModelStack* modelStack, Kit* kit) {

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(kit->getActiveClip());

	ModelStackWithNoteRow* modelStackWithNoteRow;

	if (kit->getActiveClip()) {

		InstrumentClip* instrumentClip = (InstrumentClip*)kit->getActiveClip();
		modelStackWithNoteRow = instrumentClip->getNoteRowForDrumName(modelStackWithTimelineCounter, "SNAR");
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
			if (kit->selectedDrum) {
				modelStackWithNoteRow =
				    instrumentClip->getNoteRowForDrum(modelStackWithTimelineCounter, kit->selectedDrum);
			}
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
				modelStackWithNoteRow =
				    modelStackWithTimelineCounter->addNoteRow(0, instrumentClip->noteRows.getElement(0));
			}
		}
	}
	else {
		modelStackWithNoteRow = modelStackWithTimelineCounter->addNoteRow(0, nullptr);
	}

	return modelStackWithNoteRow;
}

Drum* ArrangerView::getDrumForAudition(Kit* kit) {
	Drum* drum = kit->getDrumFromName("SNAR");
	if (!drum) {
		drum = kit->selectedDrum;
		if (!drum) {
			drum = kit->firstDrum;
		}
	}

	return drum;
}

// The row's clip to play when its audition pad is held: the first one on screen, else the next one to the right, else
// the last one to the left
ClipInstance* ArrangerView::getClipInstanceToPreview(Output* output) {
	int32_t screenStart = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	ClipInstance* lastBefore = nullptr;
	for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
		ClipInstance* clipInstance = output->clipInstances.getElement(i);
		if (!clipInstance->clip || clipInstance->length <= 0) {
			continue;
		}
		if (clipInstance->pos + clipInstance->length > screenStart) {
			return clipInstance;
		}
		lastBefore = clipInstance;
	}
	return lastBefore;
}

// Holding an audition pad while stopped plays that row's clip, alone and looped, so you can hear what the track is.
// Rows without a clip keep the single audition note.
bool ArrangerView::startClipPreview(Output* output) {
	if (playbackHandler.isPlaying() || playbackHandler.recording != RecordingMode::OFF || stemExport.processStarted
	    || held(deluge::gui::combos::route::Shift)) {
		return false;
	}
	ClipInstance* clipInstance = getClipInstanceToPreview(output);
	if (!clipInstance) {
		return false;
	}
	arrangement.previewOutput = output;
	arrangement.previewStartPos = clipInstance->pos;
	arrangement.previewEndPos = clipInstance->pos + clipInstance->length;
	arrangement.previewReachedEnd = false;
	startingClipPreview = true; // setupPlayback() calls the audio routine with playback off, which can get us called
	playbackHandler.setupArrangementPreviewPlayback(clipInstance->pos);
	startingClipPreview = false;
	return true;
}

void ArrangerView::stopClipPreview() {
	if (!arrangement.isPreviewing()) {
		return;
	}
	if (playbackHandler.isPlaying()) {
		playbackHandler.endPlayback(); // Still previewing here, so no MIDI stop goes out
	}
	arrangement.previewOutput = nullptr;
	arrangement.previewReachedEnd = false;
}

// Loops the preview once it reaches the end of its clip, and forgets it if something else stopped playback
void ArrangerView::clipPreviewRoutine() {
	if (!arrangement.isPreviewing() || startingClipPreview || sdRoutineLock) {
		return;
	}
	bool stillHeld = isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)
	                 && outputsOnScreen[yPressedEffective] == arrangement.previewOutput;
	if (playbackHandler.isPlaying()) {
		if (!stillHeld) {
			stopClipPreview();
		}
		return;
	}
	if (arrangement.previewReachedEnd && stillHeld) {
		arrangement.previewReachedEnd = false;
		startingClipPreview = true;
		playbackHandler.setupArrangementPreviewPlayback(arrangement.previewStartPos);
		startingClipPreview = false;
	}
	else {
		stopClipPreview();
	}
}

void ArrangerView::beginAudition(Output* output) {

	lastAuditionedOutput = output;

	if (startClipPreview(output)) {
		return;
	}

	if (output->type == OutputType::AUDIO) {
		return;
	}

	Instrument* instrument = (Instrument*)output;

	if (!playbackHandler.isPlaying() && !held(deluge::gui::combos::route::Shift)) {

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		if (instrument->type == OutputType::KIT) {

			Kit* kit = (Kit*)instrument;
			ModelStackWithNoteRow* modelStackWithNoteRow = getNoteRowForAudition(modelStack, kit);

			Drum* drum;
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			if (noteRow) {
				drum = noteRow->drum;
				if (drum && drum->type == DrumType::SOUND && !noteRow->paramManager.containsAnyMainParamCollections()) {
					FREEZE_WITH_ERROR("E324"); // Vinz got this! I may have since fixed.
				}
			}
			else {
				drum = getDrumForAudition(kit);
			}

			if (drum) {
				kit->beginAuditioningforDrum(modelStackWithNoteRow, drum, kit->defaultVelocity, zeroMPEValues);
			}
		}
		else {
			int32_t note = (currentSong->key.rootNote + 120) % 12;
			note += 60;
			// Its samples may not have been loaded yet (see SoundInstrument::loadAudioFilesLazily())
			if (instrument->type == OutputType::SYNTH) {
				static_cast<SoundInstrument*>(instrument)->loadZonesForNoteNow(currentSong, note);
			}
			((MelodicInstrument*)instrument)
			    ->beginAuditioningForNote(modelStack, note, instrument->defaultVelocity, zeroMPEValues);
		}
	}
}

void ArrangerView::endAudition(Output* output, bool evenIfPlaying) {

	// A clip preview stands in for the audition note
	if (arrangement.isPreviewing()) {
		stopClipPreview();
		return;
	}

	if (output->type == OutputType::AUDIO) {
		return;
	}

	Instrument* instrument = (Instrument*)output;

	if (!playbackHandler.isPlaying() || evenIfPlaying) {

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		if (instrument->type == OutputType::KIT) {

			Kit* kit = (Kit*)instrument;
			ModelStackWithNoteRow* modelStackWithNoteRow = getNoteRowForAudition(modelStack, kit);

			Drum* drum;
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			if (noteRow) {
				drum = noteRow->drum;
			}
			else {
				drum = getDrumForAudition(kit);
			}

			if (drum) {
				kit->endAuditioningForDrum(modelStackWithNoteRow, drum);
			}
		}
		else {
			int32_t note = (currentSong->key.rootNote + 120) % 12;
			note += 60;
			((MelodicInstrument*)instrument)->endAuditioningForNote(modelStack, note);
		}
	}
}

// Loads from file, etc - doesn't truly "create"
Instrument* ArrangerView::createNewInstrument(OutputType newOutputType, bool* instrumentAlreadyInSong) {
	Error error = Browser::currentDir.set(getInstrumentFolder(newOutputType));
	if (error != Error::NONE) {
		display->displayError(error);
		return nullptr;
	}

	FileItem* fileItem = D_TRY_CATCH(loadInstrumentPresetUI.findAnUnlaunchedPresetIncludingWithinSubfolders(
	                                     currentSong, newOutputType, Availability::INSTRUMENT_UNUSED),
	                                 error, {
		                                 display->displayError(error);
		                                 return nullptr;
	                                 });

	Instrument* newInstrument = fileItem->instrument;
	bool isHibernating = newInstrument && !fileItem->instrumentAlreadyInSong;
	*instrumentAlreadyInSong = newInstrument && fileItem->instrumentAlreadyInSong;

	if (!newInstrument) {
		String newPresetName;
		// On failure the name would keep its ".XML" extension, so don't load under it
		error = fileItem->getFilenameWithoutExtension(&newPresetName);
		if (error == Error::NONE) {
			error =
			    StorageManager::loadInstrumentFromFile(currentSong, nullptr, newOutputType, false, &newInstrument,
			                                           &fileItem->filePointer, &newPresetName, &Browser::currentDir);
		}
	}

	Browser::emptyFileItems();

	if (error != Error::NONE) {
		display->displayError(error);
		return nullptr;
	}

	if (isHibernating) {
		currentSong->removeInstrumentFromHibernationList(newInstrument);
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	newInstrument->setupWithoutActiveClip(modelStack);

	return newInstrument;
}

void ArrangerView::auditionPadAction(bool on, int32_t y, UI* ui) {

	int32_t note = (currentSong->key.rootNote + 120) % 12;
	note += 60;

	// Press on
	if (on) {

		if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
			endAudition(outputsOnScreen[yPressedEffective]);
			indicator_leds::setLedState(IndicatorLED::SYNTH, false);
			indicator_leds::setLedState(IndicatorLED::KIT, false);
			indicator_leds::setLedState(IndicatorLED::MIDI, false);
			indicator_leds::setLedState(IndicatorLED::CV, false);

			currentUIMode = UI_MODE_NONE;

			uiNeedsRendering(ui, 0x00000000, 0xFFFFFFFF);

			goto doNewPress;
		}

		if (currentUIMode == UI_MODE_NONE) {
doNewPress:

			Output* output = outputsOnScreen[y];

			yPressedEffective = y;
			yPressedActual = y;

			// If nothing on this row yet, we'll add a brand new Instrument
			if (!output) {

				int32_t minY = -currentSong->arrangementYScroll - 1;
				int32_t maxY = -currentSong->arrangementYScroll + currentSong->getNumOutputs();

				yPressedEffective = std::max((int32_t)yPressedEffective, minY);
				yPressedEffective = std::min((int32_t)yPressedEffective, maxY);

				bool instrumentAlreadyInSong; // Will always end up false

				output = createNewInstrument(OutputType::SYNTH, &instrumentAlreadyInSong);
				if (!output) {
					return;
				}

				if (!instrumentAlreadyInSong) {
					currentSong->addOutput(
					    output,
					    (yPressedEffective == -currentSong->arrangementYScroll - 1)); // This should always be triggered
				}

				outputsOnScreen[yPressedEffective] = output;
			}

			currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;

			view.displayOutputName(output);

			beginAudition(output);
			if (display->haveOLED() && getCurrentUI() == this) {
				renderDisplay();
			}

			if (output->getActiveClip()) {
				view.setActiveModControllableTimelineCounter(output->getActiveClip());
			}
			else {
				view.setActiveModControllableWithoutTimelineCounter(output->toModControllable(),
				                                                    output->getParamManager(currentSong));
			}

			uiNeedsRendering(ui, 0, 1 << yPressedEffective);
		}
	}

	// Release press
	else {
		if (y == yPressedActual) {
			exitSubModeWithoutAction(ui);
		}
	}
}

void ArrangerView::auditionEnded() {
	setNoSubMode();
	setLedStates();

	if (getRootUI() == &automationView) {
		if (automationView.inAutomationEditor()) {
			automationView.displayAutomation(true, !display->have7SEG());
		}
		else {
			automationView.renderDisplay();
		}
	}
	else {
		renderDisplay();
	}

	view.setActiveModControllableTimelineCounter(currentSong);
}

ActionResult ArrangerView::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	// don't interact with sidebar if VU Meter is displayed
	// and you're in the volume/pan mod knob mode (0)
	if (x >= kDisplayWidth && view.displayVUMeter && (view.getModKnobMode() == 0)) {
		return ActionResult::DEALT_WITH;
	}

	// Time selection takes grid pads pressed with Learn held, and any pad that ends a selection
	if (std::optional<ActionResult> result = timeSelectionPadAction(x, y, velocity)) {
		return *result;
	}

	// Audition pad
	if (x == kDisplayWidth + 1) {
		return handleAuditionPadAction(y, velocity, this);
	}

	// Status pad
	else if (x == kDisplayWidth) {
		return handleStatusPadAction(y, velocity, this);
	}

	// Edit pad
	else {
		return handleEditPadAction(x, y, velocity);
	}
}

ActionResult ArrangerView::handleEditPadAction(int32_t x, int32_t y, int32_t velocity) {
	Output* output = outputsOnScreen[y];

	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		if (velocity != 0) {
			// NAME shortcut
			if (x == 11 && y == 5) {
				deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::RenameTrack);
				Output* output = outputsOnScreen[yPressedEffective];
				if (output && output->type != OutputType::CV) {
					endAudition(output);
					currentUIMode = UI_MODE_NONE;
					renameOutputUI.output = output;
					openUI(&renameOutputUI);
					uiNeedsRendering(this, 0, 0xFFFFFFFF); // Stop audition pad being illuminated
				}
			}
		}
	}
	else {
		if (output) {
			editPadAction(x, y, velocity);
		}
	}
	return ActionResult::DEALT_WITH;
}

ActionResult ArrangerView::handleStatusPadAction(int32_t y, int32_t velocity, UI* ui) {
	Output* output = outputsOnScreen[y];

	if (!output) {
		return ActionResult::DEALT_WITH;
	}

	if (velocity != 0) {
		uint32_t rowsToRedraw = 1 << y;

		switch (currentUIMode) {
		case UI_MODE_VIEWING_RECORD_ARMING:
			output->armedForRecording = !output->armedForRecording;
			PadLEDs::reassessGreyout(true);
			return ActionResult::DEALT_WITH; // No need to draw anything

#ifdef soloButtonX
		case UI_MODE_SOLO_BUTTON_HELD:
#else
		case UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON:
#endif // Soloing
			deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::SoloTrack);
			if (!output->soloingInArrangementMode) {

				if (arrangement.hasPlaybackActive()) {

					// If other Instruments were already soloing, or if they weren't but this instrument was muted,
					// we'll need to tell it to start playing
					if (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode) {
						outputActivated(output);
					}
				}

				// If we're the first Instrument to be soloing, need to tell others they've been inadvertedly
				// deactivated
				if (!currentSong->getAnyOutputsSoloingInArrangement()) {
					for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {
						if (thisOutput != output && !thisOutput->mutedInArrangementMode) {
							outputDeactivated(thisOutput);
						}
					}
				}

				// If no other soloing previously...
				if (!currentSong->anyOutputsSoloingInArrangement) {
					currentSong->anyOutputsSoloingInArrangement = true;
					rowsToRedraw = 0xFFFFFFFF; // Redraw other mute pads
				}

				output->soloingInArrangementMode = true;
			}

			// Unsoloing
			else {
doUnsolo:
				output->soloingInArrangementMode = false;
				currentSong->reassessWhetherAnyOutputsSoloingInArrangement();

				// If no more soloing, redraw other mute pads
				if (!currentSong->anyOutputsSoloingInArrangement) {
					rowsToRedraw = 0xFFFFFFFF;
				}

				// If any other Instruments still soloing, or if we're "muted", deactivate us
				if (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode) {
					outputDeactivated(output);
				}

				if (arrangement.hasPlaybackActive()) {

					// If no other Instruments still soloing, re-activate all the other ones
					if (!currentSong->getAnyOutputsSoloingInArrangement()) {
						for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {
							if (thisOutput != output && !thisOutput->mutedInArrangementMode) {
								outputActivated(thisOutput);
							}
						}
					}
				}
			}
			break;

		case UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION:
			// If it's the mute pad for the same row we're auditioning, don't do anything. User might be subconsciously
			// repeating the "drag row" action for Kits in InstrumentClipView.
			if (y == yPressedEffective) {
				break;
			}
			goto regularMutePadPress; // Otherwise, do normal.

		case UI_MODE_NONE:
			// If the user was just quick and is actually holding the record button but the submode just hasn't changed
			// yet...
			if (velocity && held(deluge::gui::combos::route::RecordArmingPending)) {
				output->armedForRecording = !output->armedForRecording;
				timerCallback();                 // Get into UI_MODE_VIEWING_RECORD_ARMING
				return ActionResult::DEALT_WITH; // No need to draw anything
			}
			[[fallthrough]];

		case UI_MODE_HOLDING_ARRANGEMENT_ROW:
regularMutePadPress:
			deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::MuteTrack);
			// If it's soloing, unsolo.
			if (output->soloingInArrangementMode) {
				goto doUnsolo;
			}

			// Unmuting
			if (output->mutedInArrangementMode) {
				output->mutedInArrangementMode = false;
				if (arrangement.hasPlaybackActive() && !currentSong->getAnyOutputsSoloingInArrangement()) {
					outputActivated(output);
				}
			}

			// Muting
			else {
				if (!currentSong->getAnyOutputsSoloingInArrangement()) {
					outputDeactivated(output);
				}
				output->mutedInArrangementMode = true;
			}
			break;
		default:
			break;
		}

		uiNeedsRendering(ui, 0, rowsToRedraw);
		mustRedrawTickSquares = true;
	}
	return ActionResult::DEALT_WITH;
}

ActionResult ArrangerView::handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui) {
	Output* output = outputsOnScreen[y];

	switch (currentUIMode) {
	case UI_MODE_MIDI_LEARN:
		if (output) {
			if (output->type == OutputType::AUDIO) {
				if (velocity != 0) {
					view.endMIDILearn();
					context_menu::audioInputSelector.audioOutput = (AudioOutput*)output;
					context_menu::audioInputSelector.setupAndCheckAvailability();
					openUI(&context_menu::audioInputSelector);
				}
			}
			else {
				view.instrumentMidiLearnPadPressed(velocity, (MelodicInstrument*)output);
			}
		}
		break;

	default:
		auditionPadAction(velocity, y, ui);
		break;
	}
	return ActionResult::DEALT_WITH;
}

void ArrangerView::outputActivated(Output* output) {

	// During a clip preview only the previewed Output plays; mute pads on other rows just flip their flags
	if (output->recordingInArrangement || (arrangement.isPreviewing() && output != arrangement.previewOutput)) {
		return;
	}

	int32_t actualPos = arrangement.getLivePos();

	int32_t i = output->clipInstances.search(actualPos + 1, LESS);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (clipInstance && clipInstance->pos + clipInstance->length > actualPos) {
		arrangement.resumeClipInstancePlayback(clipInstance);
	}

	playbackHandler.expectEvent(); // In case it doesn't get called by the above call instead
}

void ArrangerView::outputDeactivated(Output* output) {

	if (arrangement.isPreviewing() && output != arrangement.previewOutput) {
		return; // Not playing anyway
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	output->stopAnyAuditioning(modelStack);

	if (arrangement.hasPlaybackActive()) {
		if (output->getActiveClip() && !output->recordingInArrangement) {
			output->getActiveClip()->expectNoFurtherTicks(currentSong);
			output->getActiveClip()->activeIfNoSolo = false;
		}
	}
}

// For now, we're always supplying clearingWholeArrangement as false, even when we are doing that
void ArrangerView::deleteClipInstance(Output* output, int32_t clipInstanceIndex, ClipInstance* clipInstance,
                                      ActionRef action, bool clearingWholeArrangement) {

	if (action) {
		action.recordClipInstanceExistenceChange(output, clipInstance, ExistenceChangeType::DELETE);
	}
	Clip* clip = clipInstance->clip;

	// Delete the ClipInstance
	if (!clearingWholeArrangement) {
		output->clipInstances.deleteAtIndex(clipInstanceIndex);
	}

	currentSong->deletingClipInstanceForClip(output, clip, action, !clearingWholeArrangement);
}

void ArrangerView::interactWithClipInstance(Output* output, int32_t yDisplay, ClipInstance* clipInstance) {
	Clip* clip = clipInstance->clip;

	if (clip) {
		// it looks like this variable isn't used anywhere
		originallyPressedClipActualLength = clipInstance->clip->loopLength;

		// we've changed the clip selected, so set clip to current
		currentSong->setCurrentClip(clip);
	}
	else {
		originallyPressedClipActualLength = clipInstance->length;
	}

	rememberInteractionWithClipInstance(yDisplay, clipInstance);

	view.displayOutputName(output, true, clip);
	if (display->haveOLED() && getCurrentUI() == this && currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {
		renderDisplay();
	}

	// this needs to be called after the current clip is set and after
	// the interaction with clip instance is remembered in order to ensure that
	// if midi follow feedback is enabled, it sends feedback for the right clip instance
	view.setActiveModControllableTimelineCounter(clip);
}

// While a pad is held, the arranger keeps the pressed ClipInstance by index (pressedClipInstanceIndex) and by pointer
// (lastInteractedClipInstance). Arrangement recording starting (playback started while the pad is held) inserts a
// ClipInstance into the same array, which shifts the ones after it and can move the whole array.
void ArrangerView::clipInstanceInsertedElsewhere(Output* output, int32_t index) {
	if (output == pressedClipInstanceOutput && pressedClipInstanceIndex >= index) {
		pressedClipInstanceIndex++;
	}
	if (lastInteractedClipInstance && output == currentSong->getOutputFromIndex(lastInteractedOutputIndex)) {
		ClipInstance* clipInstance =
		    output->clipInstances.getElement(output->clipInstances.search(lastInteractedPos, GREATER_OR_EQUAL));
		lastInteractedClipInstance = (clipInstance && clipInstance->pos == lastInteractedPos) ? clipInstance : nullptr;
	}
}

void ArrangerView::rememberInteractionWithClipInstance(int32_t yDisplay, ClipInstance* clipInstance) {
	lastInteractedOutputIndex = yDisplay + currentSong->arrangementYScroll;
	lastInteractedPos = clipInstance->pos;
	// Only section clips set the section new instances get. A white or empty instance would otherwise make every
	// following new instance, on any track, empty and white too.
	if (clipInstance->clip != nullptr && !clipInstance->clip->isArrangementOnlyClip()) {
		lastInteractedSection = clipInstance->clip->section;
	}
	lastInteractedClipInstance = clipInstance;
}

void ArrangerView::editPadAction(int32_t x, int32_t y, bool on) {
	Output* output = outputsOnScreen[y];
	uint32_t xScroll = currentSong->xScroll[NAVIGATION_ARRANGEMENT];

	// Shift button pressed - clone ClipInstance (or a 2-pad / time-selected slice of it) to white / unique
	if (deluge::gui::combos::kPad.is(deluge::gui::combos::gesture::arranger::MakeUnique)
	    && (currentUIMode == UI_MODE_NONE)) {
		if (on) {
			cloneClipInstanceToWhite(output, x, y, xScroll);
		}
		else if (uniqueSliceAnchor.active && uniqueSliceAnchor.padHeld && x == uniqueSliceAnchor.heldX
		         && y == uniqueSliceAnchor.heldY) {
			uniqueSliceAnchor.padHeld = false;
		}
	}

	else {
		// Press
		if (on) {

			int32_t squareStart = getPosFromSquare(x, xScroll);
			int32_t squareEnd = getPosFromSquare(x + 1, xScroll);

			if (squareStart >= squareEnd) {
				FREEZE_WITH_ERROR("E210");
			}

			// No previous press
			if (currentUIMode == UI_MODE_NONE) {
				createNewClipInstance(output, x, y, squareStart, squareEnd, xScroll);
				lastInteractedArrangementPos = squareStart;
			}

			// Already pressing - length edit
			else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {
				// Only when pressing on the same row. With Shift, an empty pad gets a copy of the held instance.
				// Otherwise, to the right of the held pad sets the end there; to the left, inside the held
				// instance, makes the pressed pad its last pad, and before it, its first pad.
				if (y != yPressedEffective || x == xPressed) {}
				else if (deluge::gui::combos::kPad.is(deluge::gui::combos::gesture::arranger::CopyInstance)) {
					copyClipInstanceToSquare(output, y, squareStart);
				}
				else if (x > xPressed) {
					deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::InstanceLength);
					adjustClipInstanceLength(output, xPressed, y, squareStart, squareEnd);
				}
				else {
					deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::InstanceLength);
					moveClipInstanceEdgeToSquare(output, y, squareStart, squareEnd);
				}
			}
		}

		// Release press
		else {

			if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {

				// If also stuttering, stop that
				if (isUIModeActive(UI_MODE_STUTTERING)) {
					((ModControllableAudio*)view.activeModControllableModelStack.modControllable)
					    ->endStutter((ParamManagerForTimeline*)view.activeModControllableModelStack.paramManager);
				}

				if (x == xPressed && y == yPressedEffective) {
					// An instance without a clip stays that way until the user enters it, so
					// that Select can still switch it to a section clip after the pad is released.

					// If no action to perform...
					if (!actionOnDepress || (int32_t)(AudioEngine::audioSampleTimer - pressTime) >= kShortPressTime) {
						return exitSubModeWithoutAction();
					}

					// Or if yes we do want to do some action...
					else {
						ClipInstance* clipInstance =
						    output->clipInstances.getElement(pressedClipInstanceIndex); // Can't fail, I think?

						// A tap on an instance's first pad deletes it (a 1-pad instance too: hold + CLIP opens that)
						if (pressedHead) {
							deleteClipInstance(output, clipInstance);
							display->displayPopup(
							    deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGER_CLIP_DELETED));
						}

						// On any other pad it opens the clip, at that pad
						else {

							// In this case, we leave the activeModControllableClip the same

							// If Clip wasn't created yet, create it first. This does both AudioClips and
							// InstrumentClips
							if (!clipInstance->clip) {
								createNewClipForClipInstance(output, clipInstance);
							}

							if (clipInstance->clip) {
								transitionToClipView(clipInstance, getPosFromSquare(x));
							}
						}
					}
				}
			}
		}
	}
}

/// called from ArrangerView::editPadAction
/// converts an existing clip instance (or a selected / 2-pad slice of it) to white when holding shift and pressing pads
void ArrangerView::cloneClipInstanceToWhite(Output* output, int32_t x, int32_t y, int32_t xScroll) {
	int32_t squareStart = getPosFromSquare(x, xScroll);
	int32_t squareEnd = getPosFromSquare(x + 1, xScroll);

	int32_t i = output->clipInstances.search(squareEnd, LESS);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (!clipInstance || clipInstance->pos + clipInstance->length <= squareStart) {
		return;
	}

	Clip* oldClip = clipInstance->clip;
	if (oldClip == nullptr || oldClip->getCurrentlyRecordingLinearly()) {
		return;
	}

	// A white clip goes the other way: it becomes a section clip
	if (oldClip->isArrangementOnlyClip()) {
		if (uniqueSliceAnchor.active) {
			commitPendingUniqueAnchor();
			i = output->clipInstances.search(squareEnd, LESS);
			clipInstance = output->clipInstances.getElement(i);
			if (clipInstance == nullptr || clipInstance->pos + clipInstance->length <= squareStart
			    || clipInstance->clip == nullptr || !clipInstance->clip->isArrangementOnlyClip()) {
				return;
			}
			oldClip = clipInstance->clip;
		}
		// The pad is held after this, so Select, a length press or Song act on this instance: point at it, and don't
		// let a stale flag from an earlier press delete or enter it when it's released.
		pressedClipInstanceIndex = i;
		pressedHead = (clipInstance->pos >= squareStart);
		actionOnDepress = false;

		deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::MakeSection);
		if (makeClipIntoSectionClip(output, oldClip)) {
			recordEditPadPress(output, clipInstance, x, y, xScroll);
			// Every instance of this clip changes colour
			uiNeedsRendering(this);
			// Shift + pad does the opposite on a white clip than on a section one: say which happened
			char buffer[40];
			snprintf(buffer, sizeof(buffer), display->haveOLED() ? "White clip is now section %d" : "SEC%d",
			         static_cast<int>(oldClip->section) + 1);
			display->displayPopup(buffer);
		}
		return;
	}

	// Active time selection and pad inside it: immediately slice this clip to the selected time range
	if (timeSelectionActive && squareStart < timeSelectionEnd && squareEnd > timeSelectionStart) {
		if (uniqueSliceAnchor.active) {
			commitPendingUniqueAnchor();
			i = output->clipInstances.search(squareEnd, LESS);
			clipInstance = output->clipInstances.getElement(i);
			if (clipInstance == nullptr || clipInstance->pos + clipInstance->length <= squareStart
			    || clipInstance->clip == nullptr || clipInstance->clip->isArrangementOnlyClip()) {
				return;
			}
		}
		deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::MakeUnique);
		makeClipInstanceRangeUnique(output, clipInstance->pos, timeSelectionStart, timeSelectionEnd,
		                            static_cast<int8_t>(y));
		return;
	}

	// Second Shift+pad on the same section clip instance: make [anchor..thisPad] unique (same pad = 1-pad slice)
	if (uniqueSliceAnchor.active && uniqueSliceAnchor.output == output
	    && uniqueSliceAnchor.instancePos == clipInstance->pos) {
		int32_t rangeStart = std::min(uniqueSliceAnchor.anchorStart, squareStart);
		int32_t rangeEnd = std::max(uniqueSliceAnchor.anchorEnd, squareEnd);
		uniqueSliceAnchor.active = false;
		uniqueSliceAnchor.padHeld = false;
		deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::MakeUnique);
		makeClipInstanceRangeUnique(output, clipInstance->pos, rangeStart, rangeEnd, static_cast<int8_t>(y));
		return;
	}

	// Tapping a different clip while another clip's anchor is pending commits the earlier clip as whole-clip unique
	if (uniqueSliceAnchor.active) {
		commitPendingUniqueAnchor();
		i = output->clipInstances.search(squareEnd, LESS);
		clipInstance = output->clipInstances.getElement(i);
		if (clipInstance == nullptr || clipInstance->pos + clipInstance->length <= squareStart
		    || clipInstance->clip == nullptr || clipInstance->clip->isArrangementOnlyClip()) {
			return;
		}
	}

	// If the entire instance fits within this single pad, no sub-slice is possible at this zoom: convert immediately
	bool fitsSinglePad = (clipInstance->pos >= squareStart && clipInstance->pos + clipInstance->length <= squareEnd);
	if (fitsSinglePad) {
		pressedClipInstanceIndex = i;
		pressedHead = (clipInstance->pos >= squareStart);
		actionOnDepress = false;

		deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::MakeUnique);
		ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
		ActionRef action = actionScope.ref();
		if (!action) {
			actionLogger.resetHistory(
			    UndoBarrier::LOW_MEMORY); // Can't record it, and earlier steps would no longer match
		}

		Error error = arrangement.doUniqueCloneOnClipInstance(clipInstance, clipInstance->length, true, action);
		if (error != Error::NONE) {
			display->displayError(error);
		}
		else {
			recordEditPadPress(output, clipInstance, x, y, xScroll);
			uiNeedsRendering(this, 1 << y, 0);
			display->displayPopup(display->haveOLED() ? "Made unique (white clip)" : "UNIQ");
		}
		return;
	}

	// Multi-pad section clip: arm the slice anchor. A second pad on this clip slices [pad1..pad2]; releasing Shift
	// (or tapping another clip) makes the whole clip unique as before.
	uniqueSliceAnchor.active = true;
	uniqueSliceAnchor.output = output;
	uniqueSliceAnchor.instancePos = clipInstance->pos;
	uniqueSliceAnchor.anchorStart = squareStart;
	uniqueSliceAnchor.anchorEnd = squareEnd;
	uniqueSliceAnchor.yDisplay = static_cast<int8_t>(y);
	uniqueSliceAnchor.padHeld = true;
	uniqueSliceAnchor.heldX = static_cast<int8_t>(x);
	uniqueSliceAnchor.heldY = static_cast<int8_t>(y);
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
}

// The anchor keeps an Output* while it waits for Shift to be released. An undo that doesn't go through this view's
// buttons (e.g. a MIDI-learned undo) can delete that track meanwhile: drop the anchor rather than use the pointer.
bool ArrangerView::uniqueSliceAnchorOutputValid() {
	if (!uniqueSliceAnchor.active) {
		return false;
	}
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		if (output == uniqueSliceAnchor.output) {
			return true;
		}
	}
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;
	uniqueSliceAnchor.output = nullptr;
	return false;
}

void ArrangerView::commitPendingUniqueAnchor() {
	if (!uniqueSliceAnchor.active) {
		return;
	}
	if (!uniqueSliceAnchorOutputValid()) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
		return;
	}
	Output* output = uniqueSliceAnchor.output;
	int32_t instancePos = uniqueSliceAnchor.instancePos;
	bool stillHeld = uniqueSliceAnchor.padHeld;
	int8_t heldX = uniqueSliceAnchor.heldX;
	int8_t heldY = uniqueSliceAnchor.heldY;
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;

	int32_t idx = -1;
	ClipInstance* clipInstance = findValidInstance(output, instancePos, &idx);
	if (clipInstance == nullptr || clipInstance->clip == nullptr || clipInstance->clip->isArrangementOnlyClip()
	    || clipInstance->clip->getCurrentlyRecordingLinearly()) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
		return;
	}

	deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::MakeUnique);
	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	if (!action) {
		actionLogger.resetHistory(UndoBarrier::LOW_MEMORY); // Can't record it, and earlier steps would no longer match
	}

	Error error = arrangement.doUniqueCloneOnClipInstance(clipInstance, clipInstance->length, true, action);
	if (error != Error::NONE) {
		display->displayError(error);
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
		return;
	}

	if (stillHeld && heldY >= 0 && heldY < kDisplayHeight && outputsOnScreen[heldY] == output) {
		pressedClipInstanceIndex = idx;
		pressedHead = (clipInstance->pos >= getPosFromSquare(heldX));
		actionOnDepress = false;
		recordEditPadPress(output, clipInstance, heldX, heldY, currentSong->xScroll[NAVIGATION_ARRANGEMENT]);
	}
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
	display->displayPopup(display->haveOLED() ? "Made unique (white clip)" : "UNIQ");
}

void ArrangerView::cancelPendingUniqueAnchor(bool showPopup) {
	if (!uniqueSliceAnchor.active) {
		return;
	}
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
	if (showPopup) {
		display->displayPopup(display->haveOLED() ? "Cancelled" : "CANC");
	}
}

// Shift + pad (or two pads), then CLIP: that stretch of the clip becomes a white clip of its own and opens at once, so
// what gets edited there plays just in that bar of the song, not wherever else the section clip is.
void ArrangerView::editPendingUniqueAnchor() {
	if (!uniqueSliceAnchor.active) {
		return;
	}
	if (!uniqueSliceAnchorOutputValid()) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
		return;
	}
	Output* output = uniqueSliceAnchor.output;
	int32_t instancePos = uniqueSliceAnchor.instancePos;
	int32_t sliceStart = uniqueSliceAnchor.anchorStart;
	int32_t sliceEnd = uniqueSliceAnchor.anchorEnd;
	int8_t yDisplay = uniqueSliceAnchor.yDisplay;
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;

	deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::EditPadAlone);
	if (!makeClipInstanceRangeUnique(output, instancePos, sliceStart, sliceEnd, yDisplay)) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
		return; // makeClipInstanceRangeUnique() says why, where there's something to say
	}

	ClipInstance* clipInstance = output->clipInstances.getElement(output->clipInstances.search(sliceStart + 1, LESS));
	if (clipInstance == nullptr || clipInstance->clip == nullptr
	    || clipInstance->pos + clipInstance->length <= sliceStart) {
		return;
	}
	yPressedEffective = yDisplay;
	transitionToClipView(clipInstance, sliceStart);
}

/// called from ArrangerView::editPadAction
/// tries to create a new clip instance when pressing an empty pad on the grid
void ArrangerView::createNewClipInstance(Output* output, int32_t x, int32_t y, int32_t squareStart, int32_t squareEnd,
                                         int32_t xScroll) {
	output->clipInstances.testSequentiality("E117");

	// Look for a clip instance to the left of, or including press position
	int32_t i = output->clipInstances.search(squareEnd, LESS);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);

	// If we did find a clip instance
	if (clipInstance) {
		Clip* clip = clipInstance->clip;

		if (clip) {
			// If it's being recorded to, some special instructions
			if (playbackHandler.isPlaying() && output->recordingInArrangement
			    && clip->getCurrentlyRecordingLinearly()) {
				// Can't press here to the left of the play/record cursor!
				if (squareStart < arrangement.getLivePos()) {
					return;
				}
				// To the right is allowed
				else {
					clipInstance = createClipInstance(output, y, squareStart);
					if (!clipInstance) {
						return; // Out of memory (createClipInstance() has shown the error)
					}
				}
			}
		}

		// Or, normal case where not recording to Clip. If it actually finishes to our left, we can still go
		// ahead and make a new Instance here
		int32_t instanceEnd = clipInstance->pos + clipInstance->length;
		if (instanceEnd <= squareStart) {
			clipInstance = createClipInstance(output, y, squareStart);
		}
		else {
			// If still here, the ClipInstance overlaps this square, so select it
			pressedClipInstanceIndex = i;

			pressedHead = (clipInstance->pos >= squareStart);

			actionOnDepress = true;
		}
	}

	// Or, if no ClipInstance anywhere to the left, make a new one
	else {
		clipInstance = createClipInstance(output, y, squareStart);
	}

	if (!clipInstance) {
		return; // createClipInstance() ran out of memory (and has shown the error)
	}

	recordEditPadPress(output, clipInstance, x, y, xScroll);
}

/// called from ArrangerView::createNewClipInstance
/// tries to create a new clip instance and assign a clip to that instance
ClipInstance* ArrangerView::createClipInstance(Output* output, int32_t y, int32_t squareStart) {
	ClipInstance* clipInstance = nullptr;
	// Decide what Clip / section to make this new ClipInstance
	Clip* newClip;

	Output* lastOutputInteractedWith = currentSong->getOutputFromIndex(lastInteractedOutputIndex);
	int32_t lastClipInstanceI = lastOutputInteractedWith->clipInstances.search(lastInteractedPos, GREATER_OR_EQUAL);
	ClipInstance* lastClipInstance = lastOutputInteractedWith->clipInstances.getElement(lastClipInstanceI);

	// Test thing
	{
		int32_t j = output->clipInstances.search(squareStart, GREATER_OR_EQUAL);
		ClipInstance* nextClipInstance = output->clipInstances.getElement(j);
		if (nextClipInstance && nextClipInstance->pos == squareStart) {
			FREEZE_WITH_ERROR("E233"); // Yes, this happened to someone. Including me!!
		}
	}

	newClip = getClipForNewClipInstance(output, squareStart, lastOutputInteractedWith, lastClipInstance);

	// Make the actual new ClipInstance. Do it now, after potentially looking at existing ones above, so
	// that we don't look at this new one above
	pressedClipInstanceIndex = output->clipInstances.insertAtKey(squareStart);

	// Test thing
	{
		ClipInstance* nextInstance = output->clipInstances.getElement(pressedClipInstanceIndex + 1);
		if (nextInstance) {
			if (nextInstance->pos == squareStart) {
				FREEZE_WITH_ERROR("E232");
			}
		}
	}

	clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);
	if (!clipInstance) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	clipInstance->clip = newClip;

	if (clipInstance->clip) {
		clipInstance->length = clipInstance->clip->loopLength;
	}
	else {
		clipInstance->length = kDefaultClipLength << currentSong->insideWorldTickMagnitude;
	}

	if (clipInstance->length < 1) {
		FREEZE_WITH_ERROR("E049");
	}

	ClipInstance* nextInstance = output->clipInstances.getElement(pressedClipInstanceIndex + 1);
	if (nextInstance) {

		if (nextInstance->pos == squareStart) {
			FREEZE_WITH_ERROR("E209");
		}

		int32_t maxLength = nextInstance->pos - squareStart;
		if (clipInstance->length > maxLength) {
			clipInstance->length = maxLength;
			if (clipInstance->length < 1) {
				FREEZE_WITH_ERROR("E048");
			}
		}
	}

	if (clipInstance->length > kMaxSequenceLength - clipInstance->pos) {
		clipInstance->length = kMaxSequenceLength - clipInstance->pos;
		if (clipInstance->length < 1) {
			FREEZE_WITH_ERROR("E045");
		}
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	if (action) {
		action.recordClipInstanceExistenceChange(output, clipInstance, ExistenceChangeType::CREATE);
	}

	arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, nullptr, clipInstance);

	uiNeedsRendering(this, 1 << y, 0);

	actionOnDepress = false;
	pressedHead = true;

	return clipInstance;
}

/// Finds the section clip of the nearest preceding ClipInstance on `output` before `pos`.
/// Skips empty and white (arrangement-only) instances. Returns nullptr if none precedes `pos`.
Clip* ArrangerView::getLastUsedSectionClipForOutput(Output* output, int32_t pos) {
	int32_t i = deluge::arranger::findPrecedingSectionClipInstance(
	    output->clipInstances.getNumElements(), pos,
	    [&](int32_t idx) { return output->clipInstances.getElement(idx)->pos; },
	    [&](int32_t idx) {
		    Clip* clip = output->clipInstances.getElement(idx)->clip;
		    return clip != nullptr && !clip->isArrangementOnlyClip();
	    });
	return (i >= 0) ? output->clipInstances.getElement(i)->clip : nullptr;
}

/// called from ArrangerView::createClipInstance
/// get clip to assign to new clip instance being created
/// will not create a new clip, only retrieves existing clips
Clip* ArrangerView::getClipForNewClipInstance(Output* output, int32_t pos, Output* lastOutputInteractedWith,
                                              ClipInstance* lastClipInstance) {
	// Prefer the nearest preceding section clip on this track before the insertion position
	if (Clip* precedingClip = getLastUsedSectionClipForOutput(output, pos)) {
		return precedingClip;
	}

	bool last_was_section_clip = lastClipInstance != nullptr && lastClipInstance->pos == lastInteractedPos
	                             && lastClipInstance->clip != nullptr
	                             && !lastClipInstance->clip->isArrangementOnlyClip();

	// Same track as the last section clip touched: repeat that clip
	if (last_was_section_clip && lastOutputInteractedWith == output) {
		return lastClipInstance->clip;
	}

	// Otherwise this track's clip in the last section touched, or its lowest-section clip. A white or empty last
	// instance doesn't count (rememberInteractionWithClipInstance() keeps the section from before it).
	if (last_was_section_clip) {
		lastInteractedSection = lastClipInstance->clip->section;
	}
	return getClipFromSection(output);
}

/// called from ArrangerView::getClipForNewClipInstance
/// tries to get a clip from the last section the user interacted with
Clip* ArrangerView::getClipFromSection(Output* output) {
	Clip* newClip = nullptr;
	if (lastInteractedSection != 255) {
		newClip = currentSong->getSessionClipWithOutput(output, lastInteractedSection);
	}
	// If that section had none, start from this track's lowest-section clip (still might return NULL - that's fine)
	if (!newClip) {
		newClip = currentSong->getNextSessionClipWithOutput(1, output, nullptr);
	}
	return newClip;
}

/// called from ArrangerView::editPadAction
/// adjust the length of an existing clip instance
void ArrangerView::adjustClipInstanceLength(Output* output, int32_t x, int32_t y, int32_t squareStart,
                                            int32_t squareEnd) {
	actionOnDepress = false;

	if (!pressedClipInstanceIsInValidPosition) {
		return;
	}

	int32_t oldSquareStart = getPosFromSquare(x);
	int32_t oldSquareEnd = getPosFromSquare(x + 1);

	// Search for previously pressed ClipInstance
	ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);

	int32_t lengthTilNewSquareStart = squareStart - clipInstance->pos;

	desiredLength = clipInstance->length; // I don't think this should still be here...

	bool showedNoSpace = false;
	bool changed = false;

	// Shorten
	if (clipInstance->length > lengthTilNewSquareStart) {
		ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::ALLOWED);
		ActionRef action = actionScope.ref();
		if (clipInstance->clip) {
			arrangement.rowEdited(output, clipInstance->pos + lengthTilNewSquareStart,
			                      clipInstance->pos + clipInstance->length, clipInstance->clip, nullptr);
		}
		clipInstance->change(action, output, clipInstance->pos, lengthTilNewSquareStart, clipInstance->clip);
		changed = true;
	}

	// Lengthen (pushing subsequent instances right on collision)
	else {
		if (clipInstance->clip != nullptr && clipInstance->clip->getCurrentlyRecordingLinearly()) {
			return;
		}

		int32_t oldPos = clipInstance->pos;
		int32_t oldLength = clipInstance->length;
		int32_t oldEnd = oldPos + oldLength;

		deluge::arranger::PushRightPlan plan = deluge::arranger::planPushRight(
		    pressedClipInstanceIndex, output->clipInstances.getNumElements(), squareEnd, kMaxSequenceLength,
		    [&](int32_t k) -> deluge::arranger::InstanceSpan {
			    ClipInstance* ci = output->clipInstances.getElement(k);
			    return {ci->pos, ci->length, ci->clip != nullptr && ci->clip->getCurrentlyRecordingLinearly()};
		    });

		if (plan.clamped) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGER_NO_SPACE));
			showedNoSpace = true;
		}

		// If we are in fact able to lengthen it...
		if (plan.newEnd > oldEnd) {
			ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::ALLOWED);
			ActionRef action = actionScope.ref();

			for (int32_t k = pressedClipInstanceIndex + 1; k <= plan.lastPushed; k++) {
				ClipInstance* ci = output->clipInstances.getElement(k);
				if (ci->clip) {
					arrangement.rowEdited(output, ci->pos, ci->pos + ci->length, ci->clip, nullptr);
				}
			}

			// Move pushed instances right-to-left so clipInstances stays sorted during forward, undo, and redo
			int32_t applyCursor = plan.endCursor;
			for (int32_t k = plan.lastPushed; k >= pressedClipInstanceIndex + 1; k--) {
				ClipInstance* ci = output->clipInstances.getElement(k);
				applyCursor -= ci->length;
				ci->change(action, output, applyCursor, ci->length, ci->clip);
			}

			int32_t newLength = plan.newEnd - oldPos;
			clipInstance->change(action, output, oldPos, newLength, clipInstance->clip);
			arrangement.rowEdited(output, oldPos + oldLength, oldPos + clipInstance->length, nullptr, clipInstance);

			for (int32_t k = pressedClipInstanceIndex + 1; k <= plan.lastPushed; k++) {
				ClipInstance* ci = output->clipInstances.getElement(k);
				if (ci->clip) {
					arrangement.rowEdited(output, ci->pos, ci->pos + ci->length, nullptr, ci);
				}
			}
			changed = true;
		}
	}

	desiredLength = clipInstance->length;

	uiNeedsRendering(this, 1 << y, 0);
	if (changed) {
		renderDisplay();
		if (!showedNoSpace) {
			popupInstanceLength(clipInstance);
		}
	}
}

/// called from ArrangerView::editPadAction
/// holding a pad of a clip instance and pressing a pad to its left: inside the instance that pad becomes its last
/// pad, before the instance it becomes its first pad (the end stays put)
void ArrangerView::moveClipInstanceEdgeToSquare(Output* output, int32_t y, int32_t squareStart, int32_t squareEnd) {
	actionOnDepress = false;

	if (!pressedClipInstanceIsInValidPosition) {
		return;
	}

	ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);
	if (clipInstance == nullptr) {
		return;
	}

	Clip* clip = clipInstance->clip;
	int32_t oldPos = clipInstance->pos;
	int32_t oldEnd = oldPos + clipInstance->length;
	bool showedNoSpace = false;

	// Pressed pad is inside the instance: shorten, ending on that pad
	if (squareEnd > oldPos) {
		int32_t newLength = squareEnd - oldPos;
		if (newLength >= clipInstance->length) {
			return;
		}

		ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::ALLOWED);
		ActionRef action = actionScope.ref();
		if (clip) {
			arrangement.rowEdited(output, oldPos + newLength, oldEnd, clip, nullptr);
		}
		clipInstance->change(action, output, oldPos, newLength, clip);
	}

	// Pressed pad is before the instance: start it there, pushing preceding instances left on collision
	else {
		if (clip != nullptr && clip->getCurrentlyRecordingLinearly()) {
			return;
		}

		deluge::arranger::PushLeftPlan plan = deluge::arranger::planPushLeft(
		    pressedClipInstanceIndex, squareStart, 0, [&](int32_t k) -> deluge::arranger::InstanceSpan {
			    ClipInstance* ci = output->clipInstances.getElement(k);
			    bool recording = ci->clip != nullptr && ci->clip->getCurrentlyRecordingLinearly();
			    int32_t len = ci->length;
			    if (recording && output->recordingInArrangement && arrangement.hasPlaybackActive()) {
				    len = std::max(len, arrangement.getLivePos() - ci->pos);
			    }
			    return {ci->pos, len, recording};
		    });

		if (plan.clamped) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGER_NO_SPACE));
			showedNoSpace = true;
		}
		if (plan.newPos >= oldPos) {
			return;
		}

		ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::ALLOWED);
		ActionRef action = actionScope.ref();

		for (int32_t k = plan.firstPushed; k <= pressedClipInstanceIndex - 1; k++) {
			ClipInstance* ci = output->clipInstances.getElement(k);
			if (ci->clip) {
				arrangement.rowEdited(output, ci->pos, ci->pos + ci->length, ci->clip, nullptr);
			}
		}
		arrangement.rowEdited(output, oldPos, oldEnd, clip, nullptr);

		// Move pushed instances left-to-right so clipInstances stays sorted during forward, undo, and redo
		int32_t applyCursor = plan.startCursor;
		for (int32_t k = plan.firstPushed; k <= pressedClipInstanceIndex - 1; k++) {
			ClipInstance* ci = output->clipInstances.getElement(k);
			ci->change(action, output, applyCursor, ci->length, ci->clip);
			applyCursor += ci->length;
		}

		clipInstance->change(action, output, plan.newPos, oldEnd - plan.newPos, clip);
		arrangement.rowEdited(output, plan.newPos, oldEnd, nullptr, clipInstance);

		for (int32_t k = plan.firstPushed; k <= pressedClipInstanceIndex - 1; k++) {
			ClipInstance* ci = output->clipInstances.getElement(k);
			if (ci->clip) {
				arrangement.rowEdited(output, ci->pos, ci->pos + ci->length, nullptr, ci);
			}
		}
		rememberInteractionWithClipInstance(y, clipInstance);
	}

	desiredLength = clipInstance->length;

	uiNeedsRendering(this, 1 << y, 0);
	renderDisplay();
	if (!showedNoSpace) {
		popupInstanceLength(clipInstance);
	}
}

/// called from ArrangerView::editPadAction
/// holding a clip instance with Shift and pressing an empty pad on its row puts a copy of it there. A section clip is
/// shared like any repeat; a white clip gets its own clone so the two can be edited apart.
void ArrangerView::copyClipInstanceToSquare(Output* output, int32_t y, int32_t squareStart) {
	actionOnDepress = false;

	if (!pressedClipInstanceIsInValidPosition) {
		return;
	}

	ClipInstance* source = output->clipInstances.getElement(pressedClipInstanceIndex);
	if (source == nullptr) {
		return;
	}
	// Read everything now: inserting the copy moves the array's elements
	Clip* sourceClip = source->clip;
	int32_t length = source->length;

	if (sourceClip != nullptr && sourceClip->getCurrentlyRecordingLinearly()) {
		return;
	}

	// Only onto an empty pad
	ClipInstance* prevInstance = output->clipInstances.getElement(output->clipInstances.search(squareStart + 1, LESS));
	if (prevInstance != nullptr && prevInstance->pos + prevInstance->length > squareStart) {
		return;
	}

	ClipInstance* nextInstance =
	    output->clipInstances.getElement(output->clipInstances.search(squareStart, GREATER_OR_EQUAL));
	if (nextInstance != nullptr && length > nextInstance->pos - squareStart) {
		length = nextInstance->pos - squareStart;
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGER_NO_SPACE));
	}
	if (length > kMaxSequenceLength - squareStart) {
		length = kMaxSequenceLength - squareStart;
	}
	if (length < 1) {
		return;
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();

	Clip* newClip = sourceClip;
	if (sourceClip != nullptr && sourceClip->isArrangementOnlyClip()) {
		if (!currentSong->arrangementOnlyClips.ensureEnoughSpaceAllocated(1)) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(sourceClip);
		Error error = sourceClip->clone(modelStack, true);
		if (error != Error::NONE) {
			display->displayError(error);
			return;
		}
		newClip = (Clip*)modelStack->getTimelineCounter();
		newClip->section = 255;
		newClip->activeIfNoSolo = false; // Always need to set arrangement-only Clips like this on create
		(void)currentSong->arrangementOnlyClips.insertClipAtIndex(newClip, 0); // Can't fail: space ensured above

		// Undo removes the instance first, then this clip
		if (action
		    && !action.recordClipExistenceChange(currentSong, &currentSong->arrangementOnlyClips, newClip,
		                                         ExistenceChangeType::CREATE)) {
			actionLogger.resetHistory(UndoBarrier::LOW_MEMORY);
			action = nullptr;
		}
	}

	int32_t newIndex = output->clipInstances.insertAtKey(squareStart);
	ClipInstance* copy = output->clipInstances.getElement(newIndex);
	if (copy == nullptr) {
		// A white clone stays in the song unused, like an unused session clip; it's saved and can be deleted
		display->displayError(Error::INSUFFICIENT_RAM);
		return;
	}
	if (newIndex <= pressedClipInstanceIndex) {
		pressedClipInstanceIndex++;
	}

	copy->clip = newClip;
	copy->length = length;

	if (action) {
		action.recordClipInstanceExistenceChange(output, copy, ExistenceChangeType::CREATE);
	}

	arrangement.rowEdited(output, copy->pos, copy->pos + copy->length, nullptr, copy);

	uiNeedsRendering(this, 1 << y, 0);
}

/// called from ArrangerView::editPadAction
/// deletes a clip instance when short pressing the head of a clip instance
void ArrangerView::deleteClipInstance(Output* output, ClipInstance* clipInstance) {
	// set lastInteractedClipInstance to null so you don't send midi follow feedback for a
	// deleted clip
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);

	arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, clipInstance->clip,
	                      nullptr);

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	deleteClipInstance(output, pressedClipInstanceIndex, clipInstance, action);

	deluge::hid::display::OLED::clearMainImage();
	return exitSubModeWithoutAction();
}

/// called from ArrangerView::editPadAction
/// creates a new clip when trying to enter a clip instance that does not have a clip assigned to it
void ArrangerView::createNewClipForClipInstance(Output* output, ClipInstance* clipInstance) {
	if (!currentSong->arrangementOnlyClips.ensureEnoughSpaceAllocated(1)) {
		return exitSubModeWithoutAction();
	}

	lifetime::Unattached<Clip> ownedClip;
	if (output->type == OutputType::AUDIO) {
		ownedClip = lifetime::makeUnattached<AudioClip>();
	}
	else {
		ownedClip = lifetime::makeUnattached<InstrumentClip>(currentSong);
	}
	if (!ownedClip) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return exitSubModeWithoutAction();
	}
	Clip* newClip = ownedClip.get();

	newClip->loopLength = clipInstance->length;
	newClip->section = 255;
	newClip->activeIfNoSolo = false; // Always need to set arrangement-only Clips like this on create

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, newClip);

	Error error;

	if (output->type == OutputType::AUDIO) {
		error = ((AudioClip*)newClip)->setOutput(modelStack, output);
	}
	else {
		error = ((InstrumentClip*)newClip)->setInstrument((Instrument*)output, currentSong, nullptr);
	}

	if (error != Error::NONE) {
		display->displayError(error);
		ownedClip = nullptr; // Deletes it
		return exitSubModeWithoutAction();
	}

	if (output->type != OutputType::AUDIO) {
		((Instrument*)output)->setupPatching(modelStack);
		((InstrumentClip*)newClip)->setupAsNewKitClipIfNecessary(modelStack);
	}

	// Possibly want to set this as the activeClip, if Instrument didn't have one yet.
	// Crucial that we do this not long after calling setInstrument, in case this is the
	// first Clip with the Instrument and we just grabbed the backedUpParamManager for it,
	// which it might go and look for again if the audio routine was called in the interim
	if (!output->getActiveClip()) {
		output->setActiveClip(modelStack);
	}

	// Can't fail: space ensured on entry
	(void)currentSong->arrangementOnlyClips.insertClipAtIndex(ownedClip.release(), 0);

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	if (action) {
		action.recordClipExistenceChange(currentSong, &currentSong->arrangementOnlyClips, newClip,
		                                 ExistenceChangeType::CREATE);
	}

	clipInstance->change(action, output, clipInstance->pos, clipInstance->length, newClip);

	arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, nullptr, clipInstance);
}

/// called from ArrangerView::editPadAction
/// records the action of selecting and holding a clip instance
void ArrangerView::recordEditPadPress(Output* output, ClipInstance* clipInstance, int32_t x, int32_t y,
                                      int32_t xScroll) {
	xPressed = x;
	yPressedEffective = y;
	yPressedActual = y;
	currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW;
	pressTime = AudioEngine::audioSampleTimer;
	desiredLength = clipInstance->length;
	pressedClipInstanceXScrollWhenLastInValidPosition = xScroll;
	pressedClipInstanceIsInValidPosition = true;
	pressedInstanceWasEmptyOnPress = (clipInstance->clip == nullptr);
	pressedClipInstanceOutput = output;

	interactWithClipInstance(output, y, clipInstance);
}

// Only call if this is the currentUI. May be called during audio / playback routine
// exception: this will be called when using the audition pad in arranger automation view
// in this exceptional case, the UI for automation view is passed so that the audition pad can be redrawn
void ArrangerView::exitSubModeWithoutAction(UI* ui) {
	if (ui == nullptr) {
		ui = this;
	}
	uniqueSliceAnchor.active = false;
	uniqueSliceAnchor.padHeld = false;

	// First, stop any stuttering. This may then put us back in one of the subModes dealt with below
	if (isUIModeActive(UI_MODE_STUTTERING)) {
		((ModControllableAudio*)view.activeModControllableModelStack.modControllable)
		    ->endStutter((ParamManagerForTimeline*)view.activeModControllableModelStack.paramManager);
	}

	// --------------

	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		Output* output = outputsOnScreen[yPressedEffective];
		if (output) {
			endAudition(output);
			auditionEnded();
			uiNeedsRendering(ui, 0, 1 << yPressedEffective);
		}
	}

	else if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
		// needs to be set before setActiveModControllableTimelineCounter so that midi follow mode can get
		// the right model stack with param (otherwise midi follow mode will think you're still in a clip)
		setNoSubMode();
		view.setActiveModControllableTimelineCounter(currentSong);
		uint32_t whichRowsNeedReRendering;
		if (outputsOnScreen[yPressedEffective] == pressedClipInstanceOutput) {
			whichRowsNeedReRendering = (1 << yPressedEffective);
		}
		else {
			whichRowsNeedReRendering = 0xFFFFFFFF;
		}
		renderDisplay();
		uiNeedsRendering(ui, whichRowsNeedReRendering, 0);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);
	}

	if (isUIModeActive(UI_MODE_MIDI_LEARN)) {
		view.endMIDILearn();
	}
}

/// redraw OLED and 7SEG displays
void ArrangerView::renderDisplay() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		sessionView.redrawNumericDisplay();
	}
}

/// enter clip view
void ArrangerView::transitionToClipView(ClipInstance* clipInstance, int32_t focusPos) {

	Clip* clip = clipInstance->clip;
	// it should already be this clip, but if it ever isn't it would be a disaster
	currentSong->setCurrentClip(clip);

	currentSong->lastClipInstanceEnteredStartPos = clipInstance->pos;

	uint32_t xZoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	while ((xZoom >> 1) * kDisplayWidth >= clip->loopLength) {
		xZoom >>= 1;
	}
	currentSong->xZoom[NAVIGATION_CLIP] = xZoom;

	// If can see whole Clip at zoom level, set scroll to 0
	if (xZoom * kDisplayWidth >= clip->loopLength) {
		currentSong->xScroll[NAVIGATION_CLIP] = 0;
	}

	// Otherwise...
	else {
		// Show the part of the clip under the pad that was tapped or held, else what the arranger is scrolled to
		int32_t newScroll =
		    ((focusPos >= 0) ? focusPos : currentSong->xScroll[NAVIGATION_ARRANGEMENT]) - clipInstance->pos;
		if (newScroll < 0) {
			newScroll = 0;
		}
		else {
			newScroll = (uint32_t)newScroll % (uint32_t)clip->loopLength;
			newScroll = (uint32_t)newScroll / (xZoom * kDisplayWidth) * (xZoom * kDisplayWidth);
		}

		currentSong->xScroll[NAVIGATION_CLIP] = newScroll;
	}

	currentUIMode = UI_MODE_EXPLODE_ANIMATION;

	bool onKeyboardScreen = ((clip->type == ClipType::INSTRUMENT) && ((InstrumentClip*)clip)->onKeyboardScreen);

	// when transitioning back to clip, if keyboard view is enabled, it takes precedent
	// over automation and instrument clip views.
	if (clip->onAutomationClipView && !onKeyboardScreen) {
		PadLEDs::explodeAnimationYOriginBig = yPressedEffective << 16;

		// Transition pre-render can happen before AutomationView::opened(). Force clip context so we don't
		// accidentally render stale arranger automation state into the animation store.
		automationView.onArrangerView = false;
		automationView.navSysId = automationView.getNavSysId();
		automationView.setAutomationParamType();

		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.recalculateColours();
			// Automation view reuses instrument clip offscreen rows during explode animations.
			instrumentClipView.fillOffScreenImageStores();
		}
		else {
			PadLEDs::clearTransitionStoreOffScreenRows();
		}

		automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
	}
	else if (clip->type == ClipType::AUDIO) {
		// If no sample, just skip directly there
		if (!((AudioClip*)clip)->sampleHolder.audioFile) {
			currentUIMode = UI_MODE_NONE;
			changeRootUI(&audioClipView);

			return;
		}
		else {
			waveformRenderer.collapseAnimationToWhichRow = yPressedEffective;

			int64_t xScrollSamples;
			int64_t xZoomSamples;

			((AudioClip*)clip)
			    ->getScrollAndZoomInSamples(currentSong->xScroll[NAVIGATION_CLIP], currentSong->xZoom[NAVIGATION_CLIP],
			                                &xScrollSamples, &xZoomSamples);

			waveformRenderer.findPeaksPerCol((Sample*)((AudioClip*)clip)->sampleHolder.audioFile, xScrollSamples,
			                                 xZoomSamples, &((AudioClip*)clip)->renderData);

			PadLEDs::setupAudioClipCollapseOrExplodeAnimation((AudioClip*)clip);
		}
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = yPressedEffective << 16;

		// If going to KeyboardView...
		if (onKeyboardScreen) {
			keyboardScreen.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
			memset(PadLEDs::occupancyMaskStore[0], 0, kDisplayWidth + kSideBarWidth);
			memset(PadLEDs::occupancyMaskStore[kDisplayHeight + 1], 0, kDisplayWidth + kSideBarWidth);
		}

		// Or if just regular old InstrumentClipView
		else {
			instrumentClipView.recalculateColours();
			instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
			                                  false);
			instrumentClipView.fillOffScreenImageStores();
		}
	}

	int32_t start = instrumentClipView.getPosFromSquare(0);
	int32_t end = instrumentClipView.getPosFromSquare(kDisplayWidth);

	int64_t xStartBig = getSquareFromPos(clipInstance->pos + start) << 16;

	int64_t clipLengthBig = ((uint64_t)clip->loopLength << 16) / currentSong->xZoom[NAVIGATION_ARRANGEMENT];

	if (clipLengthBig) {
		while (true) {
			int64_t nextPotentialStart = xStartBig + clipLengthBig;
			if ((nextPotentialStart >> 16) > xPressed) {
				break;
			}
			xStartBig = nextPotentialStart;
		}
	}

	PadLEDs::explodeAnimationXStartBig = xStartBig;
	PadLEDs::explodeAnimationXWidthBig = ((uint32_t)(end - start) / currentSong->xZoom[NAVIGATION_ARRANGEMENT]) << 16;

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;
	if ((clip->type == ClipType::AUDIO) && !clip->onAutomationClipView) {
		PadLEDs::renderAudioClipExplodeAnimation(0);
	}
	else {
		PadLEDs::renderExplodeAnimation(0);
	}
	PadLEDs::sendOutSidebarColours(); // They'll have been cleared by the first explode render

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
}

// Returns false if error
bool ArrangerView::transitionToArrangementEditor() {

	Sample* sample;

	if (currentAudioClip() && getCurrentUI() != &automationView) {

		// If no sample, just skip directly there
		if (!currentSong->requireAudioClip().sampleHolder.audioFile) {
			changeRootUI(&arrangerView);
			return true;
		}
	}

	Output* output = &currentSong->requireOutput();
	int32_t i = output->clipInstances.search(currentSong->lastClipInstanceEnteredStartPos, GREATER_OR_EQUAL);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (!clipInstance || clipInstance->clip != currentClip().orNull()) {
		return false;
	}

	int32_t start = instrumentClipView.getPosFromSquare(0);
	int32_t end = instrumentClipView.getPosFromSquare(kDisplayWidth);

	currentUIMode = UI_MODE_IMPLODE_ANIMATION;

	memcpy(PadLEDs::imageStore[1], PadLEDs::image, (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(RGB));
	memcpy(PadLEDs::occupancyMaskStore[1], PadLEDs::occupancyMask, (kDisplayWidth + kSideBarWidth) * kDisplayHeight);
	// Both instrument and automation views need the offscreen instrument rows for a complete collapse into Arranger.
	if (currentInstrumentClip() && (getCurrentUI() == &instrumentClipView || getCurrentUI() == &automationView)) {
		instrumentClipView.fillOffScreenImageStores();
	}

	int32_t outputIndex = currentSong->getOutputIndex(output);
	int32_t yDisplay = outputIndex - currentSong->arrangementYScroll;
	if (yDisplay < 0) {
		currentSong->arrangementYScroll += yDisplay;
		yDisplay = 0;
	}
	else if (yDisplay >= kDisplayHeight) {
		currentSong->arrangementYScroll += (yDisplay - kDisplayHeight + 1);
		yDisplay = kDisplayHeight - 1;
	}

	if (currentAudioClip() && getCurrentUI() != &automationView) {
		waveformRenderer.collapseAnimationToWhichRow = yDisplay;

		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(&currentSong->requireAudioClip());
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = yDisplay << 16;
	}

	int64_t clipLengthBig =
	    ((uint64_t)currentSong->requireClip().loopLength << 16) / currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	int64_t xStartBig = getSquareFromPos(clipInstance->pos + start) << 16;

	int64_t potentialMidClip = xStartBig + (clipLengthBig >> 1);

	int32_t numExtraRepeats = (uint32_t)(clipInstance->length - 1) / (uint32_t)currentSong->requireClip().loopLength;

	int64_t midClipDistanceFromMidDisplay;

	for (int32_t i = 0; i < numExtraRepeats; i++) {
		if (i == 0) {
			midClipDistanceFromMidDisplay = potentialMidClip - ((kDisplayWidth >> 1) << 16);
			if (midClipDistanceFromMidDisplay < 0) {
				midClipDistanceFromMidDisplay = -midClipDistanceFromMidDisplay;
			}
		}

		int64_t nextPotentialStart = xStartBig + clipLengthBig;
		potentialMidClip = nextPotentialStart + (clipLengthBig >> 1);

		int64_t newMidClipDistanceFromMidDisplay = potentialMidClip - ((kDisplayWidth >> 1) << 16);
		if (newMidClipDistanceFromMidDisplay < 0) {
			newMidClipDistanceFromMidDisplay = -newMidClipDistanceFromMidDisplay;
		}

		if (newMidClipDistanceFromMidDisplay >= midClipDistanceFromMidDisplay) {
			break;
		}
		xStartBig = nextPotentialStart;
		midClipDistanceFromMidDisplay = newMidClipDistanceFromMidDisplay;
	}

	PadLEDs::explodeAnimationXStartBig = xStartBig;
	PadLEDs::explodeAnimationXWidthBig = ((end - start) / currentSong->xZoom[NAVIGATION_ARRANGEMENT]) << 16;

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = -1;

	// clear sidebar for instrumentClipView, automationClipView, and keyboardScreen
	if (getCurrentUI() != &audioClipView) {
		PadLEDs::clearSideBar();
	}

	PadLEDs::explodeAnimationTargetUI = this;
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);

	doingAutoScrollNow = false; // May get changed back at new scroll pos soon

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW);

	return true;
}

// Wait.... kinda extreme that this seems to be able to happen during card routine even... is that dangerous?
// Seems to return whether it managed to put it in a new, valid position.
bool ArrangerView::putDraggedClipInstanceInNewPosition(Output* newOutputToDragInto) {

	uint32_t xScroll = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	int32_t xMovement = xScroll - pressedClipInstanceXScrollWhenLastInValidPosition;

	ClipInstance* clipInstance = pressedClipInstanceOutput->clipInstances.getElement(pressedClipInstanceIndex);
	Clip* clip = clipInstance->clip;

	// If Output still the same
	if (newOutputToDragInto == pressedClipInstanceOutput) {

		// If back to original (well, last valid) scroll pos too, nothing to do
		if (!xMovement) {
			pressedClipInstanceIsInValidPosition = true;
			return true;
		}
	}

	// Or if Output not the same
	else {
		if (clip) {
			if (newOutputToDragInto->type != OutputType::AUDIO
			    || pressedClipInstanceOutput->type != OutputType::AUDIO) {
itsInvalid:
				pressedClipInstanceIsInValidPosition = false;
				blinkOn = false;
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
				return false;
			}

			else if (currentSong->doesOutputHaveActiveClipInSession(newOutputToDragInto)) {
				goto itsInvalid;
			}
		}
	}

	int32_t newStartPos = clipInstance->pos + xMovement;

	// If moved left beyond 0
	if (newStartPos < 0) {
		goto itsInvalid;
	}

	// If moved right beyond numerical limit
	if (newStartPos > kMaxSequenceLength - clipInstance->length) {
		goto itsInvalid;
	}

	// See what's before
	int32_t iPrev = newOutputToDragInto->clipInstances.search(newStartPos, LESS);
	ClipInstance* prevClipInstance = newOutputToDragInto->clipInstances.getElement(iPrev);
	if (prevClipInstance != clipInstance) {
		if (prevClipInstance) {
			if (newOutputToDragInto->recordingInArrangement) {
				if (newStartPos <= arrangement.getLivePos()) {
					goto itsInvalid;
				}
			}
			else {
				if (prevClipInstance->pos + prevClipInstance->length > newStartPos) {
					goto itsInvalid;
				}
			}
		}
	}

	// See what's after
	int32_t iNext = iPrev + 1;
	ClipInstance* nextClipInstance = newOutputToDragInto->clipInstances.getElement(iNext);
	if (nextClipInstance != clipInstance) {
		if (nextClipInstance && nextClipInstance->pos < newStartPos + clipInstance->length) {
			goto itsInvalid;
		}
	}

	// Make room for the instance and the Clip's fallback params before changing anything: running out of RAM halfway
	// used to leave the instance or the Clip with the wrong Output (or index -1 into the instances)
	bool changingOutput = newOutputToDragInto != pressedClipInstanceOutput && clip;
	ParamManagerForTimeline spareParams;
	if (!newOutputToDragInto->clipInstances.ensureEnoughSpaceAllocated(1)
	    || (changingOutput && AudioClip::makeSpareParams(spareParams) != Error::NONE)) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}

	pressedClipInstanceIsInValidPosition = true;

	int32_t length = clipInstance->length;

	if (clip) {
		arrangement.rowEdited(pressedClipInstanceOutput, clipInstance->pos, clipInstance->pos + length, clip, nullptr);
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::ALLOWED);
	ActionRef action = actionScope.ref();

	// If order of elements hasn't changed and Output hasn't either...
	if (newOutputToDragInto == pressedClipInstanceOutput
	    && (prevClipInstance == clipInstance || nextClipInstance == clipInstance)) {
		clipInstance->change(action, newOutputToDragInto, newStartPos, clipInstance->length, clipInstance->clip);
	}

	// Or if it has...
	else {
		// The ClipInstance is taken out of its old place before it's inserted in the new one, so make sure that insert
		// can't fail first (and don't let the delete give memory back, in case it's the same array)
		if (!newOutputToDragInto->clipInstances.ensureEnoughSpaceAllocated(1)) {
			display->displayError(Error::INSUFFICIENT_RAM);
			goto itsInvalid;
		}

		if (action) {
			action.recordClipInstanceExistenceChange(pressedClipInstanceOutput, clipInstance,
			                                         ExistenceChangeType::DELETE);
		}
		// Keep the memory: the room made above must still be there if it's the same Output
		pressedClipInstanceOutput->clipInstances.deleteAtIndex(pressedClipInstanceIndex, 1, false);

		pressedClipInstanceIndex = newOutputToDragInto->clipInstances.insertAtKey(newStartPos); // Room made above
		clipInstance = newOutputToDragInto->clipInstances.getElement(pressedClipInstanceIndex);
		clipInstance->clip = clip;
		clipInstance->length = length;
		if (action) {
			action.recordClipInstanceExistenceChange(newOutputToDragInto, clipInstance, ExistenceChangeType::CREATE);
		}

		// And if changing output...
		if (newOutputToDragInto != pressedClipInstanceOutput && clip) {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

			// Can't fail: the fallback params were made above
			(void)((AudioClip*)clip)
			    ->changeOutput(modelStack->addTimelineCounter(clip), newOutputToDragInto, &spareParams);

			pressedClipInstanceOutput->pickAnActiveClipIfPossible(modelStack, true);

			view.setActiveModControllableTimelineCounter(clip);
		}

		pressedClipInstanceOutput = newOutputToDragInto;
	}

	if (clip) {
		arrangement.rowEdited(newOutputToDragInto, clipInstance->pos, clipInstance->pos + length, nullptr,
		                      clipInstance);
	}

	pressedClipInstanceXScrollWhenLastInValidPosition = xScroll;
	rememberInteractionWithClipInstance(yPressedEffective, clipInstance);

	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	return true;
}

// Returns which rows couldn't be rendered
// occupancyMask can be NULL
uint32_t ArrangerView::doActualRender(int32_t xScroll, uint32_t xZoom, uint32_t whichRows, RGB* image,
                                      uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t renderWidth,
                                      int32_t imageWidth) {
	uint32_t whichRowsCouldntBeRendered = 0;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (whichRows & (1 << yDisplay)) {
			uint8_t* occupancyMaskThisRow = nullptr;
			if (occupancyMask) {
				occupancyMaskThisRow = occupancyMask[yDisplay];
			}

			bool success = renderRow(modelStack, yDisplay, xScroll, xZoom, image, occupancyMaskThisRow, renderWidth);
			if (!success) {
				whichRowsCouldntBeRendered |= (1 << yDisplay);
			}
		}

		image += imageWidth;
	}

	return whichRowsCouldntBeRendered;
}

bool ArrangerView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	uint32_t whichRowsCouldntBeRendered;
	{
		PadLEDs::RenderingLock lock;

		whichRowsCouldntBeRendered =
		    doActualRender(currentSong->xScroll[NAVIGATION_ARRANGEMENT], currentSong->xZoom[NAVIGATION_ARRANGEMENT],
		                   whichRows, &image[0][0], occupancyMask, kDisplayWidth, kDisplayWidth + kSideBarWidth);

		renderParts(whichRows, image);
		renderTimeSelection(whichRows, image);

		// Add negative region indicator when dragging clip instances left to the start
		if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW) && currentSong->xScroll[NAVIGATION_ARRANGEMENT] < 0) {

			// Light up all columns that represent negative time positions with standard dim grey
			for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
				for (int32_t xDisplay = 0; xDisplay < getSquareFromPos(0); xDisplay++) {
					image[yDisplay][xDisplay] = colours::grey;
				}
			}
		}
	}

	if (whichRowsCouldntBeRendered && image == PadLEDs::image) {
		uiNeedsRendering(this, whichRowsCouldntBeRendered, 0);
	}

	return true;
}

// Returns false if can't because in card routine
// occupancyMask can be NULL
bool ArrangerView::renderRow(ModelStack* modelStack, int32_t yDisplay, int32_t xScroll, uint32_t xZoom,
                             RGB* imageThisRow, uint8_t thisOccupancyMask[], int32_t renderWidth) {

	Output* output = outputsOnScreen[yDisplay];

	if (!output) {

		const RGB* imageEnd = imageThisRow + renderWidth;

		for (; imageThisRow < imageEnd; imageThisRow++) {
			*(imageThisRow) = colours::black;
		}

		// Occupancy mask doesn't need to be cleared in this case
		return true;
	}

	int32_t ignoreI = -2;
	bool drawGhostClipInstanceHere = false;
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && !pressedClipInstanceIsInValidPosition) {
		if (yPressedEffective == yDisplay) {
			drawGhostClipInstanceHere = true;
		}
		if (output == pressedClipInstanceOutput) {
			ignoreI = pressedClipInstanceIndex;
		}
	}

	bool success =
	    renderRowForOutput(modelStack, output, xScroll, xZoom, imageThisRow, thisOccupancyMask, renderWidth, ignoreI);
	if (!success) {
		return false;
	}

	if (drawGhostClipInstanceHere) {

		int32_t xMovement =
		    currentSong->xScroll[NAVIGATION_ARRANGEMENT] - pressedClipInstanceXScrollWhenLastInValidPosition;
		ClipInstance* clipInstance = pressedClipInstanceOutput->clipInstances.getElement(pressedClipInstanceIndex);
		int32_t newStartPos = clipInstance->pos + xMovement;
		int32_t newEndPos = newStartPos + clipInstance->length;

		bool rightOnSquare;
		int32_t newStartSquare = getSquareFromPos(newStartPos, &rightOnSquare);
		int32_t newEndSquare = getSquareEndFromPos(newEndPos);

		newStartSquare = std::max(newStartSquare, 0_i32);
		newEndSquare = std::min(newEndSquare, renderWidth);

		// Wholly off screen: nothing to draw (and nothing must be written past the grid)
		if (newStartSquare >= newEndSquare) {
			return true;
		}

		if (blinkOn) {
			imageThisRow[newStartSquare] = clipInstance->getColour();
			int32_t lengthInSquares = newEndSquare - newStartSquare;
			if (lengthInSquares >= 2) {
				imageThisRow[newStartSquare + 1] = imageThisRow[newStartSquare].forTail();
			}
			for (int32_t x = newStartSquare + 2; x < newEndSquare; x++) {
				imageThisRow[x] = imageThisRow[newStartSquare + 1];
			}

			if (!rightOnSquare) {
				imageThisRow[newStartSquare] = imageThisRow[newStartSquare].forBlur();
			}
		}
		else {
			for (auto* it = &imageThisRow[newStartSquare];
			     it != &imageThisRow[newStartSquare] + (newEndSquare - newStartSquare); it++) {
				*it = colours::black;
			}
		}
	}

	return true;
}

// Lock rendering before calling this
// Returns false if can't because in card routine
// occupancyMask can be NULL
bool ArrangerView::renderRowForOutput(ModelStack* modelStack, Output* output, int32_t xScroll, uint32_t xZoom,
                                      RGB* image, uint8_t occupancyMask[], int32_t renderWidth, int32_t ignoreI) {

	RGB* imageNow = image;
	RGB* const imageEnd = image + renderWidth;

	// this is constant and zero - so does nothing?
	int32_t firstXDisplayNotLeftOf0 = 0;

	if (!output->clipInstances.getNumElements()) {
		while (imageNow < imageEnd) {
			*(imageNow++) = colours::black;
		}
		return true;
	}

	// the valies in searchTerms are always identical to the values in squareEndPos
	// how many of squareEndPos' values searchTerms holds is restricted by renderWidth
	int32_t squareEndPos[kMaxImageStoreWidth];
	int32_t searchTerms[kMaxImageStoreWidth];

	for (int32_t xDisplay = firstXDisplayNotLeftOf0; xDisplay < renderWidth; xDisplay++) {
		squareEndPos[xDisplay] = getPosFromSquare(xDisplay + 1, xScroll, xZoom);
	}

	memcpy(&searchTerms[firstXDisplayNotLeftOf0], &squareEndPos[firstXDisplayNotLeftOf0],
	       (renderWidth - firstXDisplayNotLeftOf0) * sizeof(int32_t));

	output->clipInstances.searchMultiple(&searchTerms[firstXDisplayNotLeftOf0], renderWidth - firstXDisplayNotLeftOf0);

	int32_t farLeftPos = getPosFromSquare(firstXDisplayNotLeftOf0, xScroll, xZoom);
	int32_t squareStartPos = farLeftPos;

	int32_t xDisplay = firstXDisplayNotLeftOf0;

	goto squareStartPosSet;

	do {
		squareStartPos = squareEndPos[xDisplay - 1];

squareStartPosSet:
		int32_t i = searchTerms[xDisplay] - 1; // Do "LESS"
		if (i == ignoreI) {
			i--;
		}
		ClipInstance* clipInstance = output->clipInstances.getElement(i);

		if (clipInstance) {
			RGB colour = clipInstance->getColour();

			// If Instance starts exactly on square or somewhere within square, draw "head".
			// We don't do the "blur" colour in arranger - it looks too white and would be confused with white/unique
			// instances

			// first square, draw head
			if (clipInstance->pos >= squareStartPos) {
				image[xDisplay] = colour;
			}
			// following squares
			else {
				// get the end of the clip instance
				int32_t instanceEnd = clipInstance->pos + clipInstance->length;
				// for currently recording clips, get the playhead
				if (output->recordingInArrangement && clipInstance->clip
				    && clipInstance->clip->getCurrentlyRecordingLinearly()) {
					instanceEnd = arrangement.getLivePos();
				}

				// if this clip goes beyond just the first square
				if (instanceEnd > squareStartPos) {

					// See how many squares long
					int32_t squareEnd = xDisplay;
					do {
						squareStartPos = squareEndPos[squareEnd];
						squareEnd++;
					} while (instanceEnd > squareStartPos && squareEnd < renderWidth
					         && searchTerms[squareEnd] - 1 == i);

					// Draw either the blank, non-existent Clip if this Instance doesn't have one...
					// Or the real Clip - for all squares in the Instance
					for (auto* it = &image[xDisplay]; it != &image[xDisplay] + (squareEnd - xDisplay); it++) {
						if (!clipInstance->clip) {
							// Arranger only clip instances created from a section clip (hold clip + turn Select) don't
							// have a clip until the pad is released. Their "clip preview" gets drawn here
							image[xDisplay] = colour.dim(4);
						}
						else {
							int32_t relativeSquarePos; // square's position relative to start of clip instance
							if (xDisplay == 0) {
								relativeSquarePos = (farLeftPos - clipInstance->pos);
							}
							else {
								relativeSquarePos = (squareEndPos[xDisplay - 1] - clipInstance->pos);
							}

							float multipleOfLoopLength = static_cast<float>(relativeSquarePos)
							                             / static_cast<float>(clipInstance->clip->loopLength);

							bool isLoopStart = std::floor(multipleOfLoopLength) == multipleOfLoopLength;

							if (isLoopStart) {
								if (clipInstance->clip->isArrangementOnlyClip()) {
									*it = (image[xDisplay] = colour.dim(2));
								}
								else {
									*it = (image[xDisplay] = colour.dim(3));
								}
							}
							else {
								if (clipInstance->clip->isArrangementOnlyClip()) {
									*it = (image[xDisplay] = colour.dim(4));
								}
								else {
									*it = (image[xDisplay] = deluge::gui::colours::arrangerClipBodyColour(colour));
								}
							}
						}
						xDisplay++;
					}

					xDisplay = squareEnd - 1;
				}
				// we haven't reached the next clipInstance yet
				else {
					image[xDisplay] = colours::black;
				}
			}
		}
		// no clipInstance
		else {
			image[xDisplay] = colours::black;
		}

		xDisplay++;
	} while (xDisplay < renderWidth);

	AudioEngine::logAction("Instrument::renderRow end");
	return true;
}

ActionResult ArrangerView::timerCallback() {
	switch (currentUIMode) {
	case UI_MODE_HOLDING_ARRANGEMENT_ROW:
		if (!pressedClipInstanceIsInValidPosition) {
			blinkOn = !blinkOn;

			uiNeedsRendering(this, 1 << yPressedEffective, 0);

			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
		}
		break;

	case UI_MODE_NONE:
		if (held(deluge::gui::combos::route::RecordArmingPending)) { // Record held: show arming (RecordArming)
			currentUIMode = UI_MODE_VIEWING_RECORD_ARMING;
			PadLEDs::reassessGreyout(false);
		case UI_MODE_VIEWING_RECORD_ARMING:
			// use root UI in case this is called from performance view
			requestRendering(getRootUI(), 0, 0xFFFFFFFF);
			blinkOn = !blinkOn;
			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
		}
		break;
	default:
		break;
	}

	return ActionResult::DEALT_WITH;
}

void ArrangerView::selectEncoderAction(int8_t offset) {
	if (uniqueSliceAnchor.active) {
		cancelPendingUniqueAnchor(false);
	}
	// Learn + Select steps through the parts
	if (partsSelectEncoder(offset)) {
		return;
	}

	Output* output = outputsOnScreen[yPressedEffective];

	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW
	    && deluge::gui::combos::kTurnSelect.is(deluge::gui::combos::gesture::arranger::InstanceClip)) {

		actionOnDepress = false;

		if (!pressedClipInstanceIsInValidPosition || offset == 0) {
			return;
		}

		ClipInstance* clipInstance = output->clipInstances.getElement(pressedClipInstanceIndex);

		// If an arrangement-only Clip, can't do anything - its content would be lost. Point at the way out.
		if (clipInstance->clip && clipInstance->clip->section == 255) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_WHITE_CLIP_SHIFT_TO_SECTION));
			return;
		}

		// Picks next clip in sorted section order, scroll direction is passed by "offset".
		// When starting from an initially-empty instance, start at the last used section clip on this track before
		// this position; otherwise wrap through NULL (white clip) at the ends of the sorted section list.
		Clip* newClip = nullptr;
		if (clipInstance->clip == nullptr && pressedInstanceWasEmptyOnPress) {
			pressedInstanceWasEmptyOnPress = false;
			if (Clip* refClip = getLastUsedSectionClipForOutput(output, clipInstance->pos)) {
				int32_t remaining = (offset > 0) ? (offset - 1) : (offset + 1);
				newClip =
				    (remaining != 0) ? currentSong->getNextSessionClipWithOutput(remaining, output, refClip) : refClip;
			}
			else {
				newClip = currentSong->getNextSessionClipWithOutput(offset, output, nullptr);
			}
		}
		else {
			pressedInstanceWasEmptyOnPress = false;
			newClip = currentSong->getNextSessionClipWithOutput(offset, output, clipInstance->clip);
		}

		// If no other Clips to switch to...
		if (newClip == clipInstance->clip) {
			return;
			// Looks like this never happens?
		}

		// Notify the arrangement that the existing clip will be removed
		if (clipInstance->clip) {
			arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length,
			                      clipInstance->clip, nullptr);
		}

		int32_t newLength;

		// No newClip means this will become a white clip
		if (!newClip) {
			// which will have the same length as the original clip instance
			newLength = desiredLength;
		}

		else {
			// choosing a section clip will reset the clip instance length to the length of that section clip
			newLength = newClip->loopLength;
		}

		// Make sure it's not too long
		ClipInstance* nextClipInstance = output->clipInstances.getElement(pressedClipInstanceIndex + 1);
		if (nextClipInstance) {
			int32_t maxLength = nextClipInstance->pos - clipInstance->pos;

			if (newLength > maxLength) {
				newLength = maxLength;
			}
		}
		if (newLength > kMaxSequenceLength - clipInstance->pos) {
			newLength = kMaxSequenceLength - clipInstance->pos;
		}
		// log action
		ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::ALLOWED);
		ActionRef action = actionScope.ref();
		clipInstance->change(action, output, clipInstance->pos, newLength, newClip);
		// notify the arrangement that this clip instance will be added
		arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, nullptr,
		                      clipInstance);

		interactWithClipInstance(output, yPressedEffective, clipInstance);

		uiNeedsRendering(this, 1 << yPressedEffective, 0);
	}

	else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION
	         && deluge::gui::combos::kTurnSelect.is(deluge::gui::combos::gesture::arranger::TrackPresetTurn)) {
		navigateThroughPresets(offset);
	}

	else if (currentUIMode == UI_MODE_NONE) {

		if (playbackHandler.isPlaying()) {
			if (currentPlaybackMode == &session) {
				if (session.launchEventAtSwungTickCount && session.switchToArrangementAtLaunchEvent) {
					sessionView.editNumRepeatsTilLaunch(offset);
				}
			}

			else { // Arrangement playback
				if (offset < 0 && playbackHandler.stopOutputRecordingAtLoopEnd) {
					playbackHandler.stopOutputRecordingAtLoopEnd = false;
					renderDisplay();
				}
			}
		}
	}
}

void ArrangerView::modEncoderAction(int32_t whichModEncoder, int32_t offset) {

	TimelineView::modEncoderAction(whichModEncoder, offset);
}

void ArrangerView::navigateThroughPresets(int32_t offset) {
	Output* output = outputsOnScreen[yPressedEffective];
	if (output->type == OutputType::AUDIO) {
		auto ao = (AudioOutput*)output;
		ao->scrollAudioOutputMode(offset);
		return;
	}

	endAudition(output);

	output = currentSong->navigateThroughPresetsForInstrument(output, offset);

	outputsOnScreen[yPressedEffective] = output;

	view.setActiveModControllableTimelineCounter(output->getActiveClip());

	AudioEngine::routineWithClusterLoading();

	beginAudition(output);
}

void ArrangerView::changeOutputType(OutputType newOutputType) {

	Output* output = outputsOnScreen[yPressedEffective];
	Instrument* oldInstrument = (Instrument*)output;
	OutputType oldOutputType = oldInstrument->type;

	if (oldOutputType == newOutputType) {
		return;
	}

	actionLogger.resetHistory(UndoBarrier::INSTRUMENT); // Can't undo past this!

	endAudition(oldInstrument);

	Instrument* newInstrument = currentSong->changeOutputType(oldInstrument, newOutputType);
	if (!newInstrument) {
		return;
	}

	outputsOnScreen[yPressedEffective] = newInstrument;

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
	view.displayOutputName(newInstrument);
	view.setActiveModControllableTimelineCounter(newInstrument->getActiveClip());

	beginAudition(newInstrument);
}

void ArrangerView::changeOutputToAudio() {

	Output* oldOutput = outputsOnScreen[yPressedEffective];
	if (oldOutput->type == OutputType::AUDIO) {
		return;
	}

	// The other arrangement version still has instances on this track; turning it into audio would drop them
	if (oldOutput->clipInstances.getNumElements() || currentSong->arrangementVersion.usesOutput(oldOutput)) {
cant:
		display->displayPopup(deluge::l10n::get(
		    deluge::l10n::String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS));
		return;
	}

	InstrumentClip* instrumentClip = (InstrumentClip*)currentSong->getClipWithOutput(oldOutput);
	int32_t clipIndex = -1;

	if (instrumentClip) {
		if (instrumentClip->containsAnyNotes()) {
			goto cant;
		}
		if (currentSong->getClipWithOutput(oldOutput, false, instrumentClip)) {
			goto cant; // Make sure not more than 1 Clip
		}

		// replaceInstrumentClipWithAudioClip() swaps it in place in sessionClips, so it has to be in there. An
		// arrangement-only Clip isn't, and would otherwise be written to index -1.
		clipIndex = currentSong->sessionClips.getIndexForClip(instrumentClip);
		if (clipIndex == -1) {
			if (ALPHA_OR_BETA_VERSION) {
				FREEZE_WITH_ERROR("E266");
			}
			goto cant;
		}

		// We'll do some other specific stuff below
	}

	actionLogger.resetHistory(UndoBarrier::INSTRUMENT); // Can't undo past this!

	endAudition(oldOutput);
	oldOutput->cutAllSound();

	AudioOutput* newOutput;
	Clip* newClip = nullptr;

	// If the old Output had a Clip that we're going to replace too...
	if (instrumentClip) {
		newClip = currentSong->replaceInstrumentClipWithAudioClip(instrumentClip, clipIndex);

		if (!newClip) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		newOutput = (AudioOutput*)newClip->output;
		currentSong->arrangementYScroll--;
	}

	// Or if no old Clip, we just simply make a new Output here and don't worry about Clips
	else {

		// Suss output
		newOutput = currentSong->createNewAudioOutput(oldOutput);
		if (!newOutput) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		newOutput->setupWithoutActiveClip(modelStack);
	}

	outputsOnScreen[yPressedEffective] = newOutput;

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
	view.displayOutputName(newOutput);
	view.setActiveModControllableTimelineCounter(newClip);
}

// Learn held: scrolling between the two pads of a time selection
static const uint32_t horizontalEncoderScrollUIModes[] = {UI_MODE_HOLDING_ARRANGEMENT_ROW, UI_MODE_MIDI_LEARN, 0};

ActionResult ArrangerView::horizontalEncoderAction(int32_t offset) {
	if (uniqueSliceAnchor.active) {
		cancelPendingUniqueAnchor(false);
	}

	// Encoder button pressed...
	if (isUIModeActiveExclusively(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {

		if (!held(deluge::gui::combos::route::Shift)
		    && deluge::gui::combos::kTurnX.is(deluge::gui::combos::gesture::timeline::Zoom)) {

			int32_t oldXZoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];

			int32_t zoomMagnitude = -offset;

			// Constrain to zoom limits
			if (zoomMagnitude < 0) {
				if (oldXZoom <= 3) {
					return ActionResult::DEALT_WITH;
				}
				currentSong->xZoom[NAVIGATION_ARRANGEMENT] >>= 1;
			}
			else {
				if (oldXZoom >= getMaxZoom()) {
					return ActionResult::DEALT_WITH;
				}
				currentSong->xZoom[NAVIGATION_ARRANGEMENT] <<= 1;
			}

			int32_t oldScroll = currentSong->xScroll[NAVIGATION_ARRANGEMENT];

			int32_t newScroll;
			uint32_t newZoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];

			if (arrangement.hasPlaybackActive() && doingAutoScrollNow) {
				int32_t actualCurrentPos = arrangement.getLivePos();
				int32_t howFarIn = actualCurrentPos - oldScroll;
				newScroll = actualCurrentPos - increaseMagnitude(howFarIn, zoomMagnitude);
				if (newScroll < 0) {
					newScroll = 0;
				}
			}
			else {
				newScroll = oldScroll;
			}

			int32_t screenWidth = newZoom * kDisplayWidth;
			if (newScroll > kMaxSequenceLength - screenWidth) {
				newScroll = kMaxSequenceLength - screenWidth;
			}

			newScroll = (uint32_t)(newScroll + (newZoom >> 1)) / newZoom * newZoom; // Rounding

			initiateXZoom(zoomMagnitude, newScroll, oldXZoom);
			if (display->haveOLED() && getCurrentUI() == this) {
				renderDisplay(); // Update visible range, minimap width, and off-screen selection arrow
			}
			displayZoomLevel();
		}
	}

	// Shift with a time selection: right inserts that much empty time there, left cuts it out
	else if (deluge::gui::combos::kTurnX.is(deluge::gui::combos::gesture::arranger::SelectionTime)
	         && timeSelectionActive) {
		if (isNoUIModeActive()) {
			nudgeTimeAtSelection(offset);
		}
	}

	// Or shift presssed - extend or delete time
	else if (deluge::gui::combos::kTurnX.is(deluge::gui::combos::gesture::arranger::InsertTime)) {

		// Disallow while arranger playback active - we'd be battling autoscroll and stuff
		if (isNoUIModeActive()) {

			if (arrangement.hasPlaybackActive()) {
				indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
			}
			else {

				int32_t scroll_amount = offset * currentSong->xZoom[NAVIGATION_ARRANGEMENT];

				// If expanding, make sure we don't exceed length limit
				if (offset >= 0 && static_cast<int32_t>(getMaxLength()) > kMaxSequenceLength - scroll_amount) {
					return ActionResult::DEALT_WITH;
				}

				ActionType actionType =
				    (offset >= 0) ? ActionType::ARRANGEMENT_TIME_EXPAND : ActionType::ARRANGEMENT_TIME_CONTRACT;

				ActionScope actionScope(actionType, ActionAddition::ALLOWED);
				ActionRef action = actionScope.ref();

				if (action.arrangerViewChangedSinceCreated()) {
					actionScope = ActionScope(actionType, ActionAddition::NOT_ALLOWED);
					action = actionScope.ref();
				}

				shiftAutomationHorizontally(offset, scroll_amount, action);

				shiftClipsHorizontally(offset, scroll_amount, action);

				// Say what happened where and flash the column: the marker shows the column while Shift is held
				{
					int32_t pos = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
					int32_t amount = (scroll_amount >= 0) ? scroll_amount : -scroll_amount;
					popupTimeEdit((scroll_amount >= 0) ? "Added empty" : "Removed", pos, pos + amount);
					flashTime(pos, pos + static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]),
					          (scroll_amount < 0) ? FlashKind::CUT : FlashKind::NORMAL);
				}

				// Parts follow the inserted or deleted time
				if (currentSong->arrangerParts.size() > 0) {
					recordArrangerPartsForUndo(action);
					int32_t pos = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
					if (scroll_amount >= 0) {
						currentSong->arrangerParts.insertTime(pos, scroll_amount);
					}
					else {
						currentSong->arrangerParts.cutTime(pos, -scroll_amount);
					}
				}

				lastInteractedPos += scroll_amount;

				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}
		}
	}

	// Encoder button not pressed - we'll just scroll (and possibly drag a ClipInstance horizontally)
	else if (isUIModeWithinRange(horizontalEncoderScrollUIModes)) {

		actionOnDepress = false;

		// When dragging a clip instance, allow temporary negative scroll to continue leftward movement
		// but stop it once the clip instance is at 0
		bool can_drag_clip_instance = false;

		if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)
		    && deluge::gui::combos::kTurnX.is(deluge::gui::combos::gesture::arranger::DragInstance)) {

			ClipInstance* pressed_instance =
			    (ClipInstance*)pressedClipInstanceOutput->clipInstances.getElement(pressedClipInstanceIndex);
			int32_t xMovement =
			    currentSong->xScroll[NAVIGATION_ARRANGEMENT] - pressedClipInstanceXScrollWhenLastInValidPosition;
			int32_t dragged_clip_position = pressed_instance->pos + xMovement;
			can_drag_clip_instance = (dragged_clip_position > 0);
		}

		if (can_drag_clip_instance || currentSong->xScroll[NAVIGATION_ARRANGEMENT] > 0 || offset > 0) {
			// Allow movement left if we are above zero when either dragging or scrolling.
			// This will always stop scrolling at zero, but dragging might let the clip instance go one
			// square below zero if it is for example at a half step offset. But it will blink and then snap back to
			// the last valid square (with the offset preserved), so that lets you know it's not exactly at zero.
			// Also allows movement right so we don't get stuck at zero. The right side limit is in the function.
			// Plain scrolling speeds up when the encoder is turned fast; dragging an instance stays one square a
			// detent.
			if (!isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
				offset = accelerateScroll(offset);
			}
			return horizontalScrollOneSquare(offset);
		}
		return ActionResult::DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

// This function will shift automation horizontally at a specific point in time by inserting / deleting time
void ArrangerView::shiftAutomationHorizontally(int32_t offset, int32_t scroll_amount, ActionRef action) {
	shiftAutomationHorizontally(currentSong->xScroll[NAVIGATION_ARRANGEMENT], offset, scroll_amount, action);
}

void ArrangerView::shiftAutomationHorizontally(int32_t pos, int32_t offset, int32_t scroll_amount, ActionRef action) {
	ParamCollectionSummary* unpatchedParamsSummary = currentSong->paramManager.getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = (UnpatchedParamSet*)unpatchedParamsSummary->paramCollection;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithParamCollection* modelStackWithUnpatchedParams =
	    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory)
	        ->addParamCollection(unpatchedParams, unpatchedParamsSummary);

	if (offset >= 0) {
		action.addNew<ConsequenceArrangerParamsTimeInserted>(pos, scroll_amount);
		unpatchedParams->insertTime(modelStackWithUnpatchedParams, pos, scroll_amount);
	}
	else {
		if (action) {
			unpatchedParams->backUpAllAutomatedParamsToAction(action, modelStackWithUnpatchedParams);
		}
		unpatchedParams->deleteTime(modelStackWithUnpatchedParams, pos, -scroll_amount);
	}
}

// This function will shift clips horizontally at a specific point in time by inserting / deleting time
void ArrangerView::shiftClipsHorizontally(int32_t offset, int32_t scroll_amount, ActionRef action) {
	for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {
		int32_t i = thisOutput->clipInstances.search(currentSong->xScroll[NAVIGATION_ARRANGEMENT], GREATER_OR_EQUAL);

		bool movedOneYet = false;

		// And move the successive ones.
		while (i < thisOutput->clipInstances.getNumElements()) {
			ClipInstance* instance = thisOutput->clipInstances.getElement(i);

			// If contracting time and this bit has to be deleted...
			if (offset < 0 && instance->pos + scroll_amount < currentSong->xScroll[NAVIGATION_ARRANGEMENT]) {
				deleteClipInstance(thisOutput, i, instance, action);
				// Don't increment i, because we deleted an element
			}

			// Otherwise, just move it
			else {

				int32_t new_pos = instance->pos + scroll_amount;

				// If contracting time, shorten the previous ClipInstance only if the ClipInstances we're
				// moving will eat into its tail. Otherwise, leave the tail there. Perhaps it'd make more
				// sense to cut the tail off regardless, but possibly just due to me not thinking about it,
				// this was not done in pre-V4 firmware, and actually having it this way probably helps
				// users.
				if (!movedOneYet && offset < 0 && i > 0) {
					movedOneYet = true;
					ClipInstance* prevInstance = (ClipInstance*)thisOutput->clipInstances.getElement(i - 1);
					int32_t maxLength = new_pos - prevInstance->pos;
					if (prevInstance->length > maxLength) {
						prevInstance->change(action, thisOutput, prevInstance->pos, maxLength, prevInstance->clip);
					}
				}

				instance->change(action, thisOutput, new_pos, instance->length, instance->clip);

				i++;
			}
		}
	}
}

ActionResult ArrangerView::horizontalScrollOneSquare(int32_t direction) {
	actionOnDepress = false;
	if (timeSelectionGrab.held) {
		timeSelectionGrab.used = true;
	}

	uint32_t xZoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	bool dragging_clip_instance = isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW);

	int32_t new_x_scroll = deluge::gui::arranger_viewport::computeManualScroll(
	    currentSong->xScroll[NAVIGATION_ARRANGEMENT], direction, static_cast<int32_t>(xZoom),
	    static_cast<int32_t>(getMaxLength()), dragging_clip_instance, kMaxSequenceLength, kDisplayWidth);

	if (new_x_scroll != currentSong->xScroll[NAVIGATION_ARRANGEMENT]) {

		if (dragging_clip_instance && sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		currentSong->xScroll[NAVIGATION_ARRANGEMENT] = new_x_scroll;

		if (dragging_clip_instance) {
			// might have to get shifted left or right to a valid position
			putDraggedClipInstanceInNewPosition(outputsOnScreen[yPressedEffective]);
		}

		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		if (timeSelectionActive && display->haveOLED() && getCurrentUI() == this) {
			renderDisplay(); // Keep off-screen selection direction indicator up to date
		}
		reassessWhetherDoingAutoScroll();
	}

	// Display scroll position, but handle potential negative scroll values during dragging
	if (dragging_clip_instance && currentSong->xScroll[NAVIGATION_ARRANGEMENT] < 0) {
		// It can't handle negative values, so just display the 0 position (1:1:1)
		displayNumberOfBarsAndBeats(0, kDisplayWidth, true, "");
	}
	else {
		displayArrangerScrollPos();
	}

	return ActionResult::DEALT_WITH;
}

// No need to check whether playback active before calling - we check for that here.
void ArrangerView::reassessWhetherDoingAutoScroll(int32_t pos) {

	doingAutoScrollNow = false;

	// A clip preview leaves the view where it is
	if (!currentSong->arrangerAutoScrollModeActive || !arrangement.hasPlaybackActive() || arrangement.isPreviewing()) {
		return;
	}

	if (pos == -1) {
		pos = arrangement.getLivePos();
	}
	doingAutoScrollNow = (pos >= getPosFromSquare(0) && pos < getPosFromSquare(kDisplayWidth));

	if (doingAutoScrollNow) {
		autoScrollNumSquaresBehind = getSquareFromPos(pos);
	}
}

ActionResult ArrangerView::verticalScrollOneSquare(int32_t direction) {
	if (direction >= 0) { // Up
		if (currentSong->arrangementYScroll >= currentSong->getNumOutputs() - 1) {
			return ActionResult::DEALT_WITH;
		}
	}
	else { // Down
		if (currentSong->arrangementYScroll <= 1 - kDisplayHeight) {
			return ActionResult::DEALT_WITH;
		}
	}

	Output* output;

	// prevent dragging clip instance vertically, since it won't work anyways
	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
		return ActionResult::DEALT_WITH;
	}

	// If an output is selected for dragging by holding the audition pad,
	// limit scrolling to within bounds of arrangement rows
	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		if (yPressedEffective != yPressedActual) {
			return ActionResult::DEALT_WITH;
		}

		output = outputsOnScreen[yPressedEffective];

		if (direction >= 0) { // Up
			if (output->next == nullptr) {
				return ActionResult::DEALT_WITH;
			}
		}
		else { // Down
			if (currentSong->firstOutput == output) {
				return ActionResult::DEALT_WITH;
			}
		}

		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		if (!deluge::gui::combos::kTurnY.is(deluge::gui::combos::gesture::arranger::MoveTrack)) {
			return ActionResult::DEALT_WITH;
		}
		actionLogger.resetHistory(UndoBarrier::REARRANGE);

		currentSong->arrangementYScroll += direction;

		// Drag selected output against the scroll
		// Shift Output up
		if (direction >= 0) {
			Output** prevPointer = &currentSong->firstOutput;
			while (*prevPointer != output) {
				prevPointer = &((*prevPointer)->next);
			}
			Output* higher = output->next;
			*prevPointer = higher;
			output->next = higher->next;
			higher->next = output;
		}

		// Shift Output down
		else {
			Output** prevPointer = &currentSong->firstOutput;
			while ((*prevPointer)->next != output) {
				prevPointer = &((*prevPointer)->next);
			}
			Output* lower = (*prevPointer);
			*prevPointer = output;
			lower->next = output->next;
			output->next = lower;
		}
	}
	else {
		currentSong->arrangementYScroll += direction;
	}

	repopulateOutputsOnScreen();

	if (isUIModeActive(UI_MODE_VIEWING_RECORD_ARMING)) {
		PadLEDs::reassessGreyout(true);
	}

	return ActionResult::DEALT_WITH;
}

static const uint32_t verticalEncoderUIModes[] = {UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
                                                  UI_MODE_HOLDING_ARRANGEMENT_ROW, UI_MODE_VIEWING_RECORD_ARMING, 0};

ActionResult ArrangerView::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	if (uniqueSliceAnchor.active) {
		cancelPendingUniqueAnchor(false);
	}

	if (deluge::gui::combos::kTurnY.is(deluge::gui::combos::gesture::arranger::TransposeSong)) {
		if (currentUIMode == UI_MODE_NONE) {
			currentSong->commandTranspose(offset);
		}
	}
	else if (isUIModeWithinRange(verticalEncoderUIModes)) {
		if (inCardRoutine && !allowSomeUserActionsEvenWhenInCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Allow sometimes.
		}

		return verticalScrollOneSquare(offset);
	}

	return ActionResult::DEALT_WITH;
}

void ArrangerView::setNoSubMode() {
	// If we were dragging a clip instance left and have a negative scroll position, snap back to 0
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && currentSong->xScroll[NAVIGATION_ARRANGEMENT] < 0) {
		currentSong->xScroll[NAVIGATION_ARRANGEMENT] = 0;
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}

	currentUIMode = UI_MODE_NONE;
	if (doingAutoScrollNow) {
		reassessWhetherDoingAutoScroll(); // Maybe stop auto-scrolling. But don't start.
	}
	setLedStates();
}

static const uint32_t autoScrollUIModes[] = {UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                             UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, UI_MODE_HORIZONTAL_ZOOM,
                                             UI_MODE_STEM_EXPORT, 0};

void ArrangerView::graphicsRoutine() {
	UI* ui = getCurrentUI();

	clipPreviewRoutine();
	timeSelectionGraphicsRoutine();

	sessionView.potentiallyUpdateCompressorLEDs();

	if (view.potentiallyRenderVUMeter(PadLEDs::image)) {
		PadLEDs::sendOutSidebarColours();
	}

	if (display->haveOLED()) {
		sessionView.displayPotentialTempoChange(this);
		if (ui == this) {
			updatePositionReadout(false);
		}
	}

	if (PadLEDs::flashCursor != FLASH_CURSOR_OFF) {

		int32_t newTickSquare;

		if (!arrangement.hasPlaybackActive() || currentUIMode == UI_MODE_EXPLODE_ANIMATION
		    || currentUIMode == UI_MODE_IMPLODE_ANIMATION || playbackHandler.ticksLeftInCountIn) {
			newTickSquare = 255;
		}
		else {
			int32_t actualCurrentPos = arrangement.getLivePos();

			// If doing auto scroll...
			if (doingAutoScrollNow && isUIModeWithinRange(autoScrollUIModes)) {

				int32_t newScrollPos =
				    (actualCurrentPos / currentSong->xZoom[NAVIGATION_ARRANGEMENT] - autoScrollNumSquaresBehind)
				    * currentSong->xZoom[NAVIGATION_ARRANGEMENT];

				// If now is the time to scroll to a different position (usually one square)...
				if (newScrollPos != currentSong->xScroll[NAVIGATION_ARRANGEMENT]) {
					bool wasLessThanZero = (newScrollPos < 0);
					if (wasLessThanZero) {
						newScrollPos = 0;
					}

					currentSong->xScroll[NAVIGATION_ARRANGEMENT] = newScrollPos;
					if (wasLessThanZero) {
						autoScrollNumSquaresBehind = getSquareFromPos(actualCurrentPos);
					}

					if (PadLEDs::flashCursor == FLASH_CURSOR_FAST) {
						PadLEDs::clearTickSquares();  // Make sure new fast flashes get sent out
						mustRedrawTickSquares = true; // Make sure this gets sent below here
					}
					if (currentUIMode != UI_MODE_HORIZONTAL_ZOOM) {
						uiNeedsRendering(ui, 0xFFFFFFFF, 0);
					}
				}
			}

			newTickSquare = getSquareFromPos(actualCurrentPos);

			if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
				newTickSquare = 255;
				doingAutoScrollNow = false;
			}
		}

		// If tick square changed (or we decided it has to be redrawn anyway)...
		if (newTickSquare != lastTickSquare || mustRedrawTickSquares) {

			uint8_t tickSquares[kDisplayHeight];
			uint8_t colours[kDisplayHeight];

			bool previewing = arrangement.isPreviewing();
			for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
				Output* output = outputsOnScreen[yDisplay];
				if (previewing) {
					tickSquares[yDisplay] = (output == arrangement.previewOutput) ? newTickSquare : 255;
					colours[yDisplay] = 0;
				}
				else {
					tickSquares[yDisplay] = (currentSong->getAnyOutputsSoloingInArrangement()
					                         && (!output || !output->soloingInArrangementMode))
					                            ? 255
					                            : newTickSquare;
					colours[yDisplay] = (output && output->recordingInArrangement)
					                        ? 2
					                        : (output && output->mutedInArrangementMode ? 1 : 0);
				}

				if (arrangement.hasPlaybackActive() && currentUIMode != UI_MODE_EXPLODE_ANIMATION
				    && currentUIMode != UI_MODE_IMPLODE_ANIMATION) {

					// If linear recording to this Output, re-render it (rows above or below the outputs have none)
					if (output && output->recordingInArrangement) {
						uiNeedsRendering(ui, (1 << yDisplay), 0);
					}
				}
			}

			PadLEDs::setTickSquares(tickSquares, colours);
			lastTickSquare = newTickSquare;
		}
	}

	mustRedrawTickSquares = false;
}

void ArrangerView::notifyActiveClipChangedOnOutput(Output* output) {
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && outputsOnScreen[yPressedEffective] == output) {
		view.setActiveModControllableTimelineCounter(output->getActiveClip());
	}
}

static const uint32_t autoScrollPlaybackEndUIModes[] = {UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
                                                        UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, 0};

void ArrangerView::autoScrollOnPlaybackEnd() {

	if (doingAutoScrollNow && isUIModeWithinRange(autoScrollPlaybackEndUIModes)
	    && !held(deluge::gui::combos::route::XPushed)) {
		// Don't do it if they're instantly restarting playback again

		uint32_t xZoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
		int32_t newScrollPos =
		    ((uint32_t)(arrangement.playbackStartedAtPos + (xZoom >> 1)) / xZoom - autoScrollNumSquaresBehind) * xZoom;

		if (newScrollPos < 0) {
			newScrollPos = 0;
		}

		// If that actually puts us back to near where we were scrolled to when playback began (which it usually will),
		// just go back there exactly. Added in response to Michael noting that if you do an UNDO and then also stop
		// playback while recording e.g. MIDI to arranger, it scrolls backwards twice (if you have "follow" on).
		// Actually it seems that in that situation, undoing (probably due to other mechanics that get enacted) won't
		// let it take you further than 1 screen back from the play-cursor
		// - which just means that this is "extra" effective I guess.
		if (std::abs(newScrollPos - xScrollWhenPlaybackStarted)
		    < static_cast<int32_t>(xZoom << kDisplayWidthMagnitude)) {
			newScrollPos = xScrollWhenPlaybackStarted;
		}

		int32_t scrollDifference = newScrollPos - currentSong->xScroll[NAVIGATION_ARRANGEMENT];

		if (scrollDifference) {

			// If allowed to do a nice scrolling animation...
			if (currentUIMode == UI_MODE_NONE && getCurrentUI() == this && !PadLEDs::RenderingLock::isLocked()) {
				bool worthDoingAnimation = initiateXScroll(newScrollPos);
				if (!worthDoingAnimation) {
					goto sharpJump;
				}
			}

			// Otherwise, just jump sharply
			else {
sharpJump:
				currentSong->xScroll[NAVIGATION_ARRANGEMENT] = newScrollPos;
				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}
		}
	}
}

// Returns false if too few squares to bother with animation
bool ArrangerView::initiateXScroll(int32_t newScrollPos) {
	int32_t distanceToScroll = newScrollPos - currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	if (distanceToScroll < 0) {
		distanceToScroll = -distanceToScroll;
	}
	int32_t squaresToScroll = distanceToScroll / currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	if (squaresToScroll <= 1) {
		return false;
	}
	if (squaresToScroll > kDisplayWidth) {
		squaresToScroll = kDisplayWidth;
	}
	TimelineView::initiateXScroll(newScrollPos, squaresToScroll);

	return true;
}

uint32_t ArrangerView::getMaxLength() {

	uint32_t maxEndPos = 0;
	for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {

		if (thisOutput->recordingInArrangement) {
			int32_t livePos = arrangement.getLivePos();
			if (livePos > 0) { // Only consider positive positions
				maxEndPos = std::max(maxEndPos, static_cast<uint32_t>(livePos));
			}
		}

		int32_t numElements = thisOutput->clipInstances.getNumElements();
		if (numElements) {
			ClipInstance* lastInstance = thisOutput->clipInstances.getElement(numElements - 1);
			uint32_t endPos = static_cast<uint32_t>(lastInstance->pos + lastInstance->length);
			maxEndPos = std::max(maxEndPos, endPos);
		}
	}

	return maxEndPos;
}

uint32_t ArrangerView::getMaxZoom() {
	uint32_t max_length = getMaxLength();

	if (max_length < (kDefaultArrangerZoom << currentSong->insideWorldTickMagnitude) * kDisplayWidth) {
		return (kDefaultArrangerZoom << currentSong->insideWorldTickMagnitude);
	}

	uint32_t this_length = kDisplayWidth * 3;
	while (this_length < max_length) {
		this_length <<= 1;
	}

	if (this_length < (kMaxSequenceLength >> 1)) {
		this_length <<= 1;
	}

	int32_t max_zoom = this_length >> kDisplayWidthMagnitude;

	return max_zoom;
}

void ArrangerView::tellMatrixDriverWhichRowsContainSomethingZoomable() {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		PadLEDs::transitionTakingPlaceOnRow[yDisplay] =
		    (outputsOnScreen[yDisplay] && outputsOnScreen[yDisplay]->clipInstances.getNumElements());
	}
}

void ArrangerView::scrollFinished() {
	TimelineView::scrollFinished();
	reassessWhetherDoingAutoScroll();
	if (getCurrentUI() == this) {
		renderDisplay();
	}
}

void ArrangerView::notifyPlaybackBegun() {
	mustRedrawTickSquares = true;
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && !arrangement.isPreviewing()) {
		endAudition(outputsOnScreen[yPressedEffective], true);
	}
}

bool ArrangerView::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
		*cols = 0xFFFFFFFD;
		*rows = 0;
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			if (outputsOnScreen[yDisplay] && !outputsOnScreen[yDisplay]->armedForRecording) {
				*rows |= (1 << yDisplay);
			}
		}
		return true;
	}
	else {
		return false;
	}
}

uint32_t ArrangerView::getGreyedOutRowsNotRepresentingOutput(Output* output) {
	uint32_t rows = 0xFFFFFFFF;
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (outputsOnScreen[yDisplay] == output) {
			rows &= ~(1 << yDisplay);
			break;
		}
	}
	return rows;
}

void ArrangerView::playbackEnded() {
	if (currentPlaybackMode == &arrangement) {
		autoScrollOnPlaybackEnd();
	}

	if (getCurrentUI() == &arrangerView) { // Why do we need to check this?
		renderDisplay();
	}
}

void ArrangerView::clipNeedsReRendering(Clip* clip) {

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		Output* output = outputsOnScreen[yDisplay];
		if (output == clip->output) {
			// In a perfect world we'd see if the Clip is actually horizontally scrolled on-screen
			uiNeedsRendering(this, (1 << yDisplay), 0);
			break;
		}
	}
}

Clip* ArrangerView::getClipForSelection() {
	Clip* clip = nullptr;
	// if you're in arranger view, check if you're pressing a clip or holding audition pad to control that clip
	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW) && lastInteractedClipInstance) {
		// Look the held instance up again rather than trust lastInteractedClipInstance: inserting into the Output's
		// instances (Shift + an empty pad copies the held one) moves them, and that pointer would then name a
		// neighbour or freed memory. pressedClipInstanceIndex is kept right through those inserts
		if (pressedClipInstanceOutput != nullptr && pressedClipInstanceIndex >= 0
		    && pressedClipInstanceIndex < pressedClipInstanceOutput->clipInstances.getNumElements()) {
			clip = pressedClipInstanceOutput->clipInstances.getElement(pressedClipInstanceIndex)->clip;
		}
	}
	else if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		Output* output = outputsOnScreen[yPressedEffective];
		clip = currentSong->getClipWithOutput(output);
	}
	return clip;
}

void ArrangerView::requestRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {
	if (ui == &performanceView) {
		// don't re-render main pads in performance view
		uiNeedsRendering(ui, 0, whichSideRows);
	}
	else if (ui == &arrangerView) {
		uiNeedsRendering(ui, whichMainRows, whichSideRows);
	}
}
