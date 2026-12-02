/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/action/action_logger.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_pattern_ui.h"
#include "gui/ui/rename/rename_arranger_part_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_clip_state.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/consequence/consequence_clip_begin_linear_record.h"
#include "model/consequence/consequence_note_array_change.h"
#include "model/consequence/consequence_param_change.h"
#include "model/consequence/consequence_performance_view_press.h"
#include "model/consequence/consequence_swing_change.h"
#include "model/consequence/consequence_tempo_change.h"
#include "model/instrument/kit.h"
#include "model/lifetime.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "util/d_stringbuf.h"
#include "util/functions.h"
#include <new>
#include <string.h>

namespace l10n = deluge::l10n;

ActionLogger actionLogger{};

// Arranger automation is automationView with onArrangerView set: an arranger-level view with no current Clip needed
static bool isInArrangerAutomation(UI* ui) {
	return ui == &automationView && automationView.onArrangerView;
}

static void changeRootUIToArrangerLevel(bool toArrangerAutomation) {
	if (toArrangerAutomation) {
		// Same setup as the arranger's Clip button
		automationView.onArrangerView = true;
		changeRootUI(&automationView);
	}
	else {
		changeRootUI(&arrangerView);
	}
}

ActionLogger::ActionLogger() {
	firstAction[BEFORE] = nullptr;
	firstAction[AFTER] = nullptr;
}

void ActionLogger::deleteLastActionIfEmpty() {
	if (firstAction[BEFORE]) {

		// There are probably more cases where we might want to do this, but I've only done it for recording so far
		// Paul: reinstating the original for now because it seems there are broken pointers in this list which lead to
		// crashes, we need to fix after release while (!firstAction[BEFORE]->firstConsequence) {
		if (firstAction[BEFORE]->type == ActionType::RECORD && !firstAction[BEFORE]->firstConsequence) {

			deleteLastAction();
		}
	}
}

void ActionLogger::deleteLastAction() {
	Action* toDelete = firstAction[BEFORE];

	firstAction[BEFORE] = firstAction[BEFORE]->nextAction;

	// If the deleted Action carried an undo barrier set by invalidateLogs(), it marked everything older as
	// invalid too. Hand it on so the barrier doesn't disappear with it
	if (toDelete->stale && firstAction[BEFORE]) {
		firstAction[BEFORE]->stale = true;
		firstAction[BEFORE]->openForAdditions = false;
	}

	toDelete->prepareForDestruction(BEFORE, currentSong);
	toDelete->~Action();
	delugeDealloc(toDelete);
}

ActionLogger::SoundEditorUndoScope::SoundEditorUndoScope(ActionLogger& logger) : logger_(logger) {
	logger_.allowSoundEditorUndoDepth++;
}

ActionLogger::SoundEditorUndoScope::~SoundEditorUndoScope() {
	logger_.allowSoundEditorUndoDepth--;
}

Action* ActionLogger::getNewAction(ActionType newActionType, ActionAddition addToExistingIfPossible) {

	if (!currentSong) {
		return nullptr;
	}
	deleteLog(AFTER);

	// If not on a View, not allowed!
	// Exception for sound editor note editor UI which can edit notes on the grid
	// Exception for sound editor note row editor UI which can edit note rows on the grid
	// Exception for explicitly undoable sound editor actions (SoundEditorUndoScope)
	// Exception for loadPatternUI which does edit note rows on the grid
	// Exception for renameArrangerPartUI, which names a part of the arrangement (an undo of an earlier edit to the
	// parts would otherwise bring back the old name)
	if ((getCurrentUI() != getRootUI())
	    && (!(getCurrentUI() == &soundEditor
	          && (soundEditor.inNoteEditor() || soundEditor.inNoteRowEditor() || allowSoundEditorUndoDepth > 0)))
	    && (getCurrentUI() != &loadPatternUI) && (getCurrentUI() != &renameArrangerPartUI)) {
		return nullptr;
	}

	Action* newAction;

	// If recording arrangement...
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return nullptr;

		// If there's no action for that, we're really screwed, we'd better get out
		if (!firstAction[BEFORE] || firstAction[BEFORE]->type != ActionType::ARRANGEMENT_RECORD) {
			return nullptr;
		}

		// Only a couple of kinds of new actions are allowed to add to that action
		if (newActionType == ActionType::SWING_CHANGE || newActionType == ActionType::TEMPO_CHANGE) {
			newAction = firstAction[BEFORE];
		}

		// Otherwise, not allowed
		else {
			return nullptr;
		}
	}

	// See if we can add to an existing action...
	else if (addToExistingIfPossible != ActionAddition::NOT_ALLOWED && firstAction[BEFORE]
	         && firstAction[BEFORE]->openForAdditions && firstAction[BEFORE]->type == newActionType
	         && firstAction[BEFORE]->view == getRootUI()
	         && firstAction[BEFORE]->onArrangerAutomation == isInArrangerAutomation(getRootUI())
	         && (addToExistingIfPossible == ActionAddition::ALLOWED
	             || firstAction[BEFORE]->creationTime == AudioEngine::audioSampleTimer)) {
		newAction = firstAction[BEFORE];
	}

	// If we can't do that...
	else {

		// An empty RECORD Action may be the one an enclosing scope is recording into (playback opens RECORD scopes
		// while UI code has one open), so only tidy it away when no scope can be holding it
		if (openScopes == 0) {
			deleteLastActionIfEmpty();
		}

		// Make sure we close off any existing action
		if (firstAction[BEFORE]) {
			firstAction[BEFORE]->openForAdditions = false;
		}

		// And make a new one
		void* actionMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Action));

		if (!actionMemory) {
			D_PRINTLN("no ram to create new Action");
			// The caller goes ahead with its edit unlogged, so older steps mustn't be undone onto it
			invalidateLogs(UndoBarrier::LOW_MEMORY);
			return nullptr;
		}

		// Store states of every Clip in existence
		int32_t numClips =
		    currentSong->sessionClips.getNumElements() + currentSong->arrangementOnlyClips.getNumElements();

		ActionClipState* clipStates =
		    (ActionClipState*)GeneralMemoryAllocator::get().allocLowSpeed(numClips * sizeof(ActionClipState));

		if (!clipStates) {
			delugeDealloc(actionMemory);
			invalidateLogs(UndoBarrier::LOW_MEMORY);
			return nullptr;
		}

		newAction = new (actionMemory) Action(newActionType);
		newAction->clipStates = clipStates;
		newAction->id = ++lastActionId;
		if (newAction->id == 0) {
			newAction->id = ++lastActionId;
		}

		int32_t i = 0;
		for (Clip* clip : AllClips::everywhere(currentSong)) {
			newAction->clipStates[i++].grabFromClip(clip);
		}

		newAction->numClipStates = numClips;

		// Only now put the new action into the list of undo actions - because in the above steps, we may have decided
		// to delete it and get out (if we ran out of RAM while creating the ActionClipStates)
		newAction->nextAction = firstAction[BEFORE];
		firstAction[BEFORE] = newAction;
		currentSong->markDirty();

		// And fill out all the snapshot stuff that the Action captures at a song-wide level
		newAction->yScrollSongView[BEFORE] = currentSong->getYScrollSongViewWithoutPendingOverdubs();
		newAction->xScrollClip[BEFORE] = currentSong->xScroll[NAVIGATION_CLIP];
		newAction->xZoomClip[BEFORE] = currentSong->xZoom[NAVIGATION_CLIP];

		newAction->yScrollArranger[BEFORE] = currentSong->arrangementYScroll;
		newAction->xScrollArranger[BEFORE] = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
		newAction->xZoomArranger[BEFORE] = currentSong->xZoom[NAVIGATION_ARRANGEMENT];

		newAction->modeNotes[BEFORE] = currentSong->key.modeNotes;

		newAction->tripletsOn = currentSong->tripletsOn;
		newAction->tripletsLevel = currentSong->tripletsLevel;
		// newAction->modKnobModeSongView = currentSong->modKnobMode;
		newAction->affectEntireSongView = currentSong->affectEntire;

		newAction->view = getRootUI();
		newAction->onArrangerAutomation = isInArrangerAutomation(newAction->view);
		newAction->currentClip = currentClip().orNull();
	}

	updateAction(newAction);

	return newAction;
}

void ActionLogger::updateAction(Action* newAction) {
	// Update ActionClipStates for each Clip
	if (newAction->numClipStates) {

		// If number of Clips has changed, discard
		if (newAction->numClipStates
		    != currentSong->sessionClips.getNumElements() + currentSong->arrangementOnlyClips.getNumElements()) {
			newAction->numClipStates = 0;
			delugeDealloc(newAction->clipStates);
			newAction->clipStates = nullptr;
			D_PRINTLN("discarded clip states");
		}

		else {
			// NOTE: i ranges over all clips, not just instrument clips
			int32_t i = 0;
			for (Clip* clip : AllClips::everywhere(currentSong)) {
				if (clip->type == ClipType::INSTRUMENT) {
					newAction->clipStates[i].yScrollSessionView[AFTER] = ((InstrumentClip*)clip)->yScroll;
				}
				i++;
			}
		}
	}

	newAction->yScrollSongView[AFTER] = currentSong->getYScrollSongViewWithoutPendingOverdubs();
	newAction->xScrollClip[AFTER] = currentSong->xScroll[NAVIGATION_CLIP];
	newAction->xZoomClip[AFTER] = currentSong->xZoom[NAVIGATION_CLIP];

	newAction->yScrollArranger[AFTER] = currentSong->arrangementYScroll;
	newAction->xScrollArranger[AFTER] = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	newAction->xZoomArranger[AFTER] = currentSong->xZoom[NAVIGATION_ARRANGEMENT];

	newAction->modeNotes[AFTER] = currentSong->key.modeNotes;
}

ActionType ActionLogger::getParameterChangeActionType() const {
	// Live parameter edits belong to the recording transaction, even when the
	// parameter itself has no automation. Otherwise these edits (e.g. MIDI
	// expression) split RECORD actions, repeatedly snapshotting the same note
	// and automation data until undo history consumes all available memory.
	if (playbackHandler.recording == RecordingMode::NORMAL && playbackHandler.isEitherClockActive()) {
		return ActionType::RECORD;
	}
	return ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE;
}

void ActionLogger::recordUnautomatedParamChange(ModelStackWithAutoParam const* modelStack, ActionType actionType) {

	// If this is a param where you should not record automated param changes (e.g. tempo) then exit
	if (!modelStack->paramCollection->shouldRecordUnautomatedParamChange(modelStack)) {
		return;
	}

	if (actionType == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE) {
		actionType = getParameterChangeActionType();
	}

	ActionScope scope(actionType, ActionAddition::ALLOWED);
	scope.ref().recordParamChange(modelStack, false);
}

void ActionLogger::recordSwingChange(int8_t swingBefore, int8_t swingAfter) {

	ActionScope scope(ActionType::SWING_CHANGE, ActionAddition::ALLOWED);
	ActionRef action = scope.ref();

	// See if there's a previous one we can update
	if (Consequence* previous = action.newestConsequence()) {
		static_cast<ConsequenceSwingChange*>(previous)->swing[AFTER] = swingAfter;
	}
	else {
		action.addNew<ConsequenceSwingChange>(swingBefore, swingAfter);
	}
}

void ActionLogger::recordTempoChange(uint64_t timePerBigBefore, uint64_t timePerBigAfter) {

	ActionScope scope(ActionType::TEMPO_CHANGE, ActionAddition::ALLOWED);
	ActionRef action = scope.ref();

	// See if there's a previous one we can update
	if (Consequence* previous = action.newestConsequence()) {
		static_cast<ConsequenceTempoChange*>(previous)->timePerBig[AFTER] = timePerBigAfter;
	}
	else {
		action.addNew<ConsequenceTempoChange>(timePerBigBefore, timePerBigAfter);
	}
}

/// Record Performance View Hold Press
ActionType ActionLogger::recordPerformanceViewPress(FXColumnPress fxPressBefore[kDisplayWidth],
                                                    FXColumnPress fxPressAfter[kDisplayWidth], int32_t xDisplay) {

	// The held-pad state must undo together with the parameter value changed by the pad.
	ActionType type = getParameterChangeActionType();
	ActionScope scope(type, ActionAddition::ALLOWED);

	if (!scope) {
		return ActionType::MISC;
	}

	scope.ref().addNew<ConsequencePerformanceViewPress>(fxPressBefore, fxPressAfter, xDisplay);
	return type;
}

// Returns whether anything was reverted.
// doNavigation and updateVisually are only false when doing one of those undo-Clip-resize things as part of another
// Clip resize. You must not call this during the card routine - though I've lost track of the exact reason why not - is
// it just because we could then be in the middle of executing whichever function accessed the card and we don't know if
// things will break?
bool ActionLogger::revert(TimeType time, bool updateVisually, bool doNavigation) {
	D_PRINTLN("ActionLogger::revert");

	deleteLastActionIfEmpty();

	if (deleteLogIfStale(time)) {
		return false;
	}

	if (firstAction[time]) {
		Action* toRevert = firstAction[time];

		// If we're in a UI mode, and reverting this Action would mean changing UI, we have to disallow that.
		if ((toRevert->view != getRootUI() || toRevert->onArrangerAutomation != isInArrangerAutomation(getRootUI()))
		    && !isNoUIModeActive()) {
			return false;
		}

		firstAction[time] = firstAction[time]->nextAction;

		Error error = revertAction(toRevert, updateVisually, doNavigation, time);

		toRevert->nextAction = firstAction[1 - time];
		firstAction[1 - time] = toRevert;

		// If there was an actual error in the reversion itself, the song no longer matches the history - including
		// the Action just reverted, which is why this is done only once it's back in a list
		if (error != Error::NONE) {
			display->displayError(error);
			resetHistory(UndoBarrier::NONE);
		}
		currentSong->checkInvariants(time == BEFORE ? "undo" : "redo");
		return true;
	}

	return false;
}

enum class Animation {
	NONE,
	SCROLL,
	ZOOM,
	CLIP_MINDER_TO_SESSION,
	SESSION_TO_CLIP_MINDER,
	ENTER_KEYBOARD_VIEW,
	EXIT_KEYBOARD_VIEW,
	CHANGE_CLIP,
	CLIP_MINDER_TO_ARRANGEMENT,
	ARRANGEMENT_TO_CLIP_MINDER,
	SESSION_TO_ARRANGEMENT,
	ARRANGEMENT_TO_SESSION,
	ENTER_AUTOMATION_VIEW,
	EXIT_AUTOMATION_VIEW,
};

// doNavigation and updateVisually are only false when doing one of those undo-Clip-resize things as part of another
// Clip resize
Error ActionLogger::revertAction(Action* action, bool updateVisually, bool doNavigation, TimeType time) {
	currentSong->deletePendingOverdubs();

	Animation whichAnimation = Animation::NONE;
	uint32_t songZoomBeforeTransition = currentSong->xZoom[NAVIGATION_CLIP];
	uint32_t arrangerZoomBeforeTransition = currentSong->xZoom[NAVIGATION_ARRANGEMENT];

	if (doNavigation) {

		// If it's an arrangement record action...
		if (action->type == ActionType::ARRANGEMENT_RECORD) {

			// If user is in song view or arranger view, just stay in that UI.
			if (getCurrentUI() == &arrangerView || getCurrentUI() == &sessionView) {
				action->view = getRootUI();
				action->onArrangerAutomation = false;

				// If in arranger view, don't go scrolling anywhere - that'd just visually confuse things
				if (getCurrentUI() == &arrangerView) {
					action->xScrollArranger[time] = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
				}
			}
		}

		// We only want to display one animation

		// A browser can undo its preview while still open. Restore the data underneath it without navigating
		// away or treating the overlay as a TimelineView for scroll/zoom animations.
		if (updateVisually && getCurrentUI() == getRootUI()) {
			// Arranger automation counts as arranger-level, not as a ClipMinder. automationView's own
			// toClipMinder() reflects its current mode, not the one the action was made in.
			bool currentIsArrangerAutomation = isInArrangerAutomation(getCurrentUI());
			bool currentIsArranger = getCurrentUI() == &arrangerView || currentIsArrangerAutomation;
			bool actionIsArranger = action->view == &arrangerView || action->onArrangerAutomation;
			bool actionIsClipMinder = (action->view == &automationView) ? !action->onArrangerAutomation
			                                                            : (action->view->toClipMinder() != nullptr);

			// Switching between session / arranger
			if (action->view == &sessionView && currentIsArranger) {
				whichAnimation = Animation::ARRANGEMENT_TO_SESSION;
			}
			else if (actionIsArranger && getCurrentUI() == &sessionView) {
				whichAnimation = Animation::SESSION_TO_ARRANGEMENT;
			}

			// Switching between session and clip view
			else if (action->view == &sessionView && getCurrentUI()->toClipMinder()) {
				whichAnimation = Animation::CLIP_MINDER_TO_SESSION;
			}
			else if (actionIsClipMinder && getCurrentUI() == &sessionView) {
				whichAnimation = Animation::SESSION_TO_CLIP_MINDER;
			}

			// Entering / exiting arranger
			else if (actionIsArranger && getCurrentUI()->toClipMinder()) {
				whichAnimation = Animation::CLIP_MINDER_TO_ARRANGEMENT;
			}
			else if (actionIsClipMinder && currentIsArranger) {
				whichAnimation = Animation::ARRANGEMENT_TO_CLIP_MINDER;
			}

			// Entering / exiting arranger automation from / to arranger
			else if (action->onArrangerAutomation && getCurrentUI() == &arrangerView) {
				whichAnimation = Animation::ENTER_AUTOMATION_VIEW;
			}
			else if (action->view == &arrangerView && currentIsArrangerAutomation) {
				whichAnimation = Animation::EXIT_AUTOMATION_VIEW;
			}

			// Then entering or exiting keyboard view
			else if (action->view == &keyboardScreen && getCurrentUI() != &keyboardScreen) {
				whichAnimation = Animation::ENTER_KEYBOARD_VIEW;
			}
			else if (action->view != &keyboardScreen && getCurrentUI() == &keyboardScreen) {
				whichAnimation = Animation::EXIT_KEYBOARD_VIEW;
			}

			// Then entering or exiting automation view
			else if (action->view == &automationView && getCurrentUI() != &automationView) {
				whichAnimation = Animation::ENTER_AUTOMATION_VIEW;
			}
			else if (action->view != &automationView && getCurrentUI() == &automationView) {
				whichAnimation = Animation::EXIT_AUTOMATION_VIEW;
			}

			// Or if we've changed Clip but ended up back in the same view...
			else if (getCurrentUI()->toClipMinder() && currentClip() != action->currentClip) {
				whichAnimation = Animation::CHANGE_CLIP;
			}

			// Or if none of those is happening, we might like to do a horizontal zoom or scroll - only if [vertical
			// scroll isn't changed], and we're not on keyboard view
			else {
				// Arranger automation has no scroll / zoom animation here; the values are just restored below
				if (getCurrentUI() != &keyboardScreen && !isInArrangerAutomation(getCurrentUI())) {

					if (getCurrentUI() == &arrangerView) {
						if (currentSong->xZoom[NAVIGATION_ARRANGEMENT] != action->xZoomArranger[time]) {
							whichAnimation = Animation::ZOOM;
						}

						else if (currentSong->xScroll[NAVIGATION_ARRANGEMENT] != action->xScrollArranger[time]) {
							whichAnimation = Animation::SCROLL;
						}
					}

					else {
						if (currentSong->xZoom[NAVIGATION_CLIP] != action->xZoomClip[time]) {
							whichAnimation = Animation::ZOOM;
						}

						else if (currentSong->xScroll[NAVIGATION_CLIP] != action->xScrollClip[time]) {
							whichAnimation = Animation::SCROLL;
						}
					}
				}
			}
		}

		// Change some stuff that'll need to get changed in any case
		currentSong->xZoom[NAVIGATION_CLIP] = action->xZoomClip[time];
		currentSong->xZoom[NAVIGATION_ARRANGEMENT] = action->xZoomArranger[time];

		// Restore states of each Clip
		if (action->numClipStates) {
			int32_t totalNumClips =
			    currentSong->sessionClips.getNumElements() + currentSong->arrangementOnlyClips.getNumElements();
			if (action->numClipStates == totalNumClips) {

				// NOTE: i ranges over all clips, not just instrument clips
				int32_t i = 0;

				for (Clip* clip : AllClips::everywhere(currentSong)) {
					// clip->modKnobMode = action->clipStates[i].modKnobMode;
					if (clip->type == ClipType::INSTRUMENT) {
						InstrumentClip* instrumentClip = (InstrumentClip*)clip;
						instrumentClip->yScroll = action->clipStates[i].yScrollSessionView[time];
						instrumentClip->affectEntire = action->clipStates[i].affectEntire;
						instrumentClip->wrapEditing = action->clipStates[i].wrapEditing;
						instrumentClip->wrapEditLevel = action->clipStates[i].wrapEditLevel;

						if (clip->output->type == OutputType::KIT) {
							Kit* kit = (Kit*)clip->output;
							Drum* currentSelectedDrum = kit->selectedDrum;
							if (action->clipStates[i].selectedDrumIndex == -1) {
								kit->selectedDrum = NULL;
							}
							else {
								kit->selectedDrum = kit->getDrumFromIndex(action->clipStates[i].selectedDrumIndex);
							}
							// if affect entire is disabled and we've updated drum selection
							// need to update the mod controllable context that the gold knobs are editing
							if (!instrumentClip->affectEntire && currentSelectedDrum != kit->selectedDrum) {
								view.setActiveModControllableTimelineCounter(instrumentClip);
							}
						}
					}

					i++;
				}
			}
			else {
				D_PRINTLN("clip states wrong number so not restoring");
			}
		}

		// Vertical scroll
		currentSong->songViewYScroll = action->yScrollSongView[time];
		currentSong->arrangementYScroll = action->yScrollArranger[time];

		// Musical Scale
		currentSong->key.modeNotes = action->modeNotes[time];

		// Other stuff
		// currentSong->modKnobMode = action->modKnobModeSongView;
		currentSong->affectEntire = action->affectEntireSongView;
		currentSong->tripletsOn = action->tripletsOn;
		currentSong->tripletsLevel = action->tripletsLevel;

		// Now do the animation we decided on - for animations which we prefer to set up before reverting the actual
		// action
		if (whichAnimation == Animation::SCROLL && getCurrentUI() == &arrangerView) {
			bool worthDoingAnimation = arrangerView.initiateXScroll(action->xScrollArranger[time]);
			if (!worthDoingAnimation) {
				whichAnimation = Animation::NONE;
				goto otherOption;
			}
		}
		else {
otherOption:
			if (getCurrentUI() != &arrangerView || whichAnimation != Animation::ZOOM) {
				currentSong->xScroll[NAVIGATION_ARRANGEMENT] =
				    action->xScrollArranger[time]; // Have to do this if we didn't do the actual scroll animation yet
				                                   // some scrolling happened
			}
		}

		if (whichAnimation == Animation::SCROLL && getCurrentUI() != &arrangerView) {
			((TimelineView*)getCurrentUI())->initiateXScroll(action->xScrollClip[time]);
		}
		else if (getCurrentUI() == &arrangerView || whichAnimation != Animation::ZOOM) {
			currentSong->xScroll[NAVIGATION_CLIP] =
			    action->xScrollClip[time]; // Have to do this if we didn't do the actual scroll animation yet some
			                               // scrolling happened
		}

		if (whichAnimation == Animation::ZOOM) {
			if (getCurrentUI() == &arrangerView) {
				arrangerView.initiateXZoom(
				    howMuchMoreMagnitude(action->xZoomArranger[time], arrangerZoomBeforeTransition),
				    action->xScrollArranger[time], arrangerZoomBeforeTransition);
			}
			else {
				((TimelineView*)getCurrentUI())
				    ->initiateXZoom(howMuchMoreMagnitude(action->xZoomClip[time], songZoomBeforeTransition),
				                    action->xScrollClip[time], songZoomBeforeTransition);
			}
		}

		else if (whichAnimation == Animation::CLIP_MINDER_TO_SESSION) {
			sessionView.transitionToSessionView();
		}

		else if (whichAnimation == Animation::SESSION_TO_CLIP_MINDER) {
			sessionView.transitionToViewForClip(action->currentClip);
			goto currentClipSwitchedOver; // Skip the below - our call to transitionToViewForClip will switch it over
			                              // for us
		}

		// Swap currentClip over. Can only do this after calling transitionToSessionView(). Previously, we did this much
		// earlier, causing a crash. Hopefully moving it later here is ok...
		if (action->currentClip) { // If song just loaded and we hadn't been into ClipMinder yet, this would be NULL,
			                       // and we don't want to set currentSong->currentClip back to this
			currentSong->setCurrentClip(action->currentClip);
		}
	}

currentClipSwitchedOver:

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	Error error = action->revert(time, modelStack);

	// Some "animations", we prefer to do after we've reverted the action
	if (whichAnimation == Animation::ENTER_KEYBOARD_VIEW) {
		changeRootUI(&keyboardScreen);
	}

	else if (whichAnimation == Animation::EXIT_KEYBOARD_VIEW) {

		if (currentSong->requireClip().onAutomationClipView) {
			changeRootUI(&automationView);
		}
		else {
			changeRootUI(&instrumentClipView);
		}
	}

	else if (whichAnimation == Animation::ENTER_AUTOMATION_VIEW) {
		automationView.onArrangerView = action->onArrangerAutomation;
		changeRootUI(&automationView);
	}

	else if (whichAnimation == Animation::EXIT_AUTOMATION_VIEW) {
		automationView.resetShortcutBlinking();
		if (automationView.onArrangerView || !currentClip()) {
			changeRootUI(&arrangerView);
		}
		else if (currentInstrumentClip()) {
			changeRootUI(&instrumentClipView);
		}
		else {
			changeRootUI(&audioClipView);
		}
	}

	else if (whichAnimation == Animation::CHANGE_CLIP) {
		if (action->view != getCurrentUI()) {
			changeRootUI(action->view);
		}
		else {
			getCurrentUI()->focusRegained();
			// if changing clips, the section / clip name may need to be refreshed on the display
			if (display->haveOLED()) {
				renderUIsForOled();
			}
			renderingNeededRegardlessOfUI(); // Didn't have this til March 2020, and stuff didn't update. Guess this is
			                                 // just needed? Can't remember specifics just now
		}
	}

	else if (whichAnimation == Animation::CLIP_MINDER_TO_ARRANGEMENT) {
		changeRootUIToArrangerLevel(action->onArrangerAutomation);
	}

	else if (whichAnimation == Animation::ARRANGEMENT_TO_CLIP_MINDER) {
		automationView.onArrangerView = false; // We may be leaving arranger automation
		if (currentAudioClip()) {
			changeRootUI(&audioClipView);
		}
		else if (currentSong->requireInstrumentClip().onKeyboardScreen) {
			changeRootUI(&keyboardScreen);
		}
		else if (currentSong->requireClip().onAutomationClipView) {
			changeRootUI(&automationView);
		}
		else {
			changeRootUI(&instrumentClipView);
		}
	}

	else if (whichAnimation == Animation::SESSION_TO_ARRANGEMENT) {
		changeRootUIToArrangerLevel(action->onArrangerAutomation);
	}

	else if (whichAnimation == Animation::ARRANGEMENT_TO_SESSION) {
		changeRootUI(&sessionView);
	}

	if (updateVisually) {
		UI* currentUI = getCurrentUI();

		if (currentUI == &instrumentClipView) {
			// If we're not animating away from this view (but something like scrolling sideways would be allowed)
			if (whichAnimation != Animation::CLIP_MINDER_TO_SESSION
			    && whichAnimation != Animation::CLIP_MINDER_TO_ARRANGEMENT) {
				instrumentClipView.recalculateColours();
				if (whichAnimation == Animation::NONE) {
					uiNeedsRendering(currentUI);
				}
			}
		}
		else if (currentUI == &automationView) {
			// If we're not animating away from this view (but something like scrolling sideways would be allowed)
			if (whichAnimation != Animation::CLIP_MINDER_TO_SESSION
			    && whichAnimation != Animation::CLIP_MINDER_TO_ARRANGEMENT) {
				if (!automationView.onArrangerView && currentInstrumentClip()) {
					instrumentClipView.recalculateColours();
				}
				if (whichAnimation == Animation::NONE) {
					uiNeedsRendering(currentUI);
				}
			}
		}
		else if (currentUI == &audioClipView) {
			if (whichAnimation == Animation::NONE) {
				uiNeedsRendering(currentUI);
			}
		}
		else if (currentUI == &keyboardScreen) {
			if (whichAnimation != Animation::ENTER_KEYBOARD_VIEW) {
				uiNeedsRendering(currentUI, 0xFFFFFFFF, 0);
			}
		}
		// Got to try this even if we're supposedly doing a horizontal scroll animation or something cos that may have
		// failed if the Clip wasn't long enough before we did the action->revert() ...
		else if (currentUI == &sessionView) {
			uiNeedsRendering(currentUI, 0xFFFFFFFF, 0xFFFFFFFF);
		}
		else if (currentUI == &arrangerView) {
			arrangerView.repopulateOutputsOnScreen(whichAnimation == Animation::NONE);
			arrangerView.renderDisplay();
		}

		// Usually need to re-display the mod LEDs etc, but not if either of these animations is happening, which means
		// that it'll happen anyway when the animation finishes - and also, if we just deleted the Clip which was the
		// activeModControllableClip, well that'll temporarily be pointing to invalid stuff. Check the actual UI mode
		// rather than the whichAnimation variable we've been using in this function, because under some circumstances
		// that'll bypass the actual animation / UI-mode. We would also put the "explode" animation for transitioning
		// *to* arranger here, but it just doesn't get used during reversion.
		if (!isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING) && !isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING)
		    && !isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
			view.setKnobIndicatorLevels();
			view.setModLedStates();
		}

		// So long as we're not gonna animate to different UI...
		switch (whichAnimation) {
		case Animation::CLIP_MINDER_TO_SESSION:
		case Animation::SESSION_TO_CLIP_MINDER:
		case Animation::CLIP_MINDER_TO_ARRANGEMENT:
		case Animation::ARRANGEMENT_TO_CLIP_MINDER:
			break;

		default:
			ClipMinder* clipMinder = getCurrentUI()->toClipMinder();
			if (clipMinder) {
				if (currentInstrumentClip()) {
					((InstrumentClipMinder*)clipMinder)->setLedStates();
				}
			}
			else if (getCurrentUI() == &sessionView) {
				sessionView.setLedStates();
			}
			if (auto* timelineView = getCurrentUI()->toTimelineView()) {
				timelineView->setTripletsLEDState();
			}
		}
	}

	if (playbackHandler.isEitherClockActive()) {
		currentPlaybackMode->reversionDone(); // Re-gets automation and stuff
	}

	return error;
}

void ActionLogger::closeAction(ActionType actionType) {
	if (firstAction[BEFORE] && firstAction[BEFORE]->type == actionType) {
		firstAction[BEFORE]->openForAdditions = false;
	}
}

void ActionLogger::closeActionUnlessCreatedJustNow(ActionType actionType) {
	if (firstAction[BEFORE] && firstAction[BEFORE]->type == actionType
	    && firstAction[BEFORE]->creationTime != AudioEngine::audioSampleTimer) {
		firstAction[BEFORE]->openForAdditions = false;
	}
}

void ActionLogger::deleteAllLogs(UndoBarrier reason) {
	deleteLog(BEFORE);
	deleteLog(AFTER);
	barrier = reason;
}

void ActionLogger::resetHistory(UndoBarrier why) {
	// A MENU barrier is committed by SoundEditor::notifyMenuEdit(), which marks the song dirty itself.
	if (currentSong != nullptr && why != UndoBarrier::NONE && why != UndoBarrier::LOW_MEMORY
	    && why != UndoBarrier::MENU) {
		currentSong->markDirty();
	}
	if (openScopes > 0) {
		// Someone may be recording into an Action: don't free it under them. Nothing can be reverted from now on,
		// and the scope that closes last deletes it all
		invalidateLogs(why);
		resetPending = true;
		pendingBarrier = why;
		return;
	}
	deleteAllLogs(why);
}

void ActionLogger::deleteStaleLogs() {
	for (int32_t time = BEFORE; time <= AFTER; time++) {
		// Actions made since the reset are newer than the one it marked: keep those, as an immediate reset would have
		Action** link = &firstAction[time];
		while (*link != nullptr && !(*link)->stale) {
			link = &(*link)->nextAction;
		}
		while (*link != nullptr) {
			Action* toDelete = *link;
			*link = toDelete->nextAction;
			toDelete->prepareForDestruction(time, currentSong);
			toDelete->~Action();
			delugeDealloc(toDelete);
		}
	}
}

void ActionLogger::scopeClosed() {
	openScopes--;
	if (openScopes == 0 && resetPending) {
		resetPending = false;
		deleteStaleLogs();
		barrier = pendingBarrier;
	}
}

ActionId ActionLogger::newestActionId() const {
	return (firstAction[BEFORE] != nullptr) ? firstAction[BEFORE]->id : 0;
}

void ActionLogger::checkNoScopesOpen(char const* where) const {
#if DELUGE_CHECK_INVARIANTS
	if (openScopes != 0) {
		D_PRINTLN("Undo invariant broken (after %s): %d ActionScopes still open", where, static_cast<int>(openScopes));
		FREEZE_WITH_ERROR("E490");
	}
#else
	(void)where;
#endif
}

void ActionLogger::invalidateLogs(UndoBarrier reason) {
	barrier = reason;
	for (Action* newest : firstAction) {
		if (newest != nullptr) {
			// Everything older is behind this one in the list, so marking the newest covers them all
			newest->stale = true;
			newest->openForAdditions = false;
		}
	}
}

/// If the next Action to revert in this direction was invalidated, deletes it and everything older. Returns whether
/// it did.
bool ActionLogger::deleteLogIfStale(TimeType time) {
	if (firstAction[time] == nullptr || !firstAction[time]->stale) {
		return false;
	}
	deleteLog(time);
	return true;
}

void ActionLogger::deleteLog(int32_t time) {
	while (firstAction[time]) {
		Action* toDelete = firstAction[time];

		firstAction[time] = firstAction[time]->nextAction;

		toDelete->prepareForDestruction(time, currentSong);
		toDelete->~Action();
		delugeDealloc(toDelete);
	}
}

// You must not call this during the card routine - though I've lost track of the exact reason why not - is it just
// because we could then be in the middle of executing whichever function accessed the card and we don't know if things
// will break?
void ActionLogger::undo() {

	// Before we go and revert the most recent Action, there are a few recording-related states we first want to have a
	// go at cancelling out of. These are treated as special cases here rather than being Consequences because they're
	// never redoable: their "undoing" is a special case of cancellation.

	// But, this is to be done very sparingly! I used to have more of these which did things like deleting Clips for
	// which linear recording was ongoing. But then what if other Consequences, e.g. param automation, had been recorded
	// for those? Reverting those would call functions on invalid pointers. So instead, do just use regular Actions and
	// Consequences for everything possible. And definitely don't delete any Clips here.

	bool stoppedRecording = false; // Then that's what undo did, even with nothing to revert

	// If currently recording an arrangement from session, we have to stop doing so first
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		stoppedRecording = true;
		playbackHandler.recording = RecordingMode::OFF;
		currentSong->resumeClipsClonedForArrangementRecording();

		view.setModLedStates(); // Set song LED back
		playbackHandler.setLedStates();
	}

	// Or if recording tempoless, gotta stop that
	else if (playbackHandler.isPlaying() && !playbackHandler.isEitherClockActive()) {
		playbackHandler.endPlayback();
#ifdef undoLedX
		indicator_leds::indicateAlertOnLed(undoLedX, undoLedY);
#else
		display->consoleText(l10n::get(l10n::String::STRING_FOR_UNDO));
#endif
		return;
	}

	// Or if recording linearly to arrangement, gotta exit that mode
	else if (playbackHandler.isPlaying() && playbackHandler.recording != RecordingMode::OFF
	         && currentPlaybackMode == &arrangement) {
		arrangement.endAnyLinearRecording();
		stoppedRecording = true;
	}

	// Ok, do the actual undo.
	if (revert(BEFORE)) {
#ifdef undoLedX
		indicator_leds::indicateAlertOnLed(undoLedX, undoLedY);
#else
		displayReverted(BEFORE);
#endif
	}
	else if (firstAction[BEFORE] == nullptr && !stoppedRecording) { // Or a held pad kept it from changing view
		displayNothingToRevert(BEFORE);
	}
}

// You must not call this during the card routine - though I've lost track of the exact reason why not - is it just
// because we could then be in the middle of executing whichever function accessed the card and we don't know if things
// will break?
void ActionLogger::redo() {
	if (revert(AFTER)) {
#ifdef redoLedX
		indicator_leds::indicateAlertOnLed(redoLedX, redoLedY);
#else
		displayReverted(AFTER);
#endif
	}
	else if (firstAction[AFTER] == nullptr) {
		displayNothingToRevert(AFTER);
	}
}

namespace {
/// What undo / redo calls an Action, or EMPTY_STRING for one with no name worth showing
l10n::String actionName(ActionType type) {
	using enum l10n::String;
	switch (type) {
	case ActionType::NOTE_EDIT:
	case ActionType::NOTE_TAIL_EXTEND:
		return STRING_FOR_UNDO_NOTE_EDIT;
	case ActionType::CLIP_LENGTH_INCREASE:
	case ActionType::CLIP_LENGTH_DECREASE:
		return STRING_FOR_UNDO_CLIP_LENGTH;
	case ActionType::RECORD:
	case ActionType::ARRANGEMENT_RECORD:
		return STRING_FOR_UNDO_RECORDING;
	case ActionType::AUTOMATION_DELETE:
		return STRING_FOR_UNDO_AUTOMATION_DELETE;
	case ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE:
		return STRING_FOR_UNDO_PARAM_CHANGE;
	case ActionType::SWING_CHANGE:
		return STRING_FOR_UNDO_SWING;
	case ActionType::TEMPO_CHANGE:
		return STRING_FOR_UNDO_TEMPO;
	case ActionType::CLIP_MULTIPLY:
		return STRING_FOR_UNDO_CLIP_DOUBLE;
	case ActionType::CLIP_CLEAR:
		return STRING_FOR_UNDO_CLIP_CLEAR;
	case ActionType::CLIP_DELETE:
		return STRING_FOR_UNDO_CLIP_DELETE;
	case ActionType::NOTES_PASTE:
	case ActionType::PATTERN_PASTE:
	case ActionType::AUTOMATION_PASTE:
		return STRING_FOR_UNDO_PASTE;
	case ActionType::CLIP_INSTANCE_EDIT:
	case ActionType::ARRANGEMENT_CLEAR:
		return STRING_FOR_UNDO_ARRANGER_EDIT;
	case ActionType::ARRANGEMENT_TIME_EXPAND:
		return STRING_FOR_UNDO_INSERT_TIME;
	case ActionType::ARRANGEMENT_TIME_CONTRACT:
		return STRING_FOR_UNDO_DELETE_TIME;
	case ActionType::CLIP_HORIZONTAL_SHIFT:
	case ActionType::NOTEROW_HORIZONTAL_SHIFT:
	case ActionType::NOTEROW_ROTATE:
		return STRING_FOR_UNDO_SHIFT;
	case ActionType::NOTE_NUDGE:
		return STRING_FOR_UNDO_NUDGE;
	case ActionType::NOTE_REPEAT_EDIT:
		return STRING_FOR_UNDO_NOTE_REPEATS;
	case ActionType::EUCLIDEAN_NUM_EVENTS_EDIT:
		return STRING_FOR_UNDO_EUCLIDEAN;
	case ActionType::NOTEROW_LENGTH_EDIT:
		return STRING_FOR_UNDO_ROW_LENGTH;
	case ActionType::SECTION_REORDER:
		return STRING_FOR_UNDO_SECTION_ORDER;
	case ActionType::SELECTION_EDIT:
		return STRING_FOR_UNDO_SELECTION_EDIT;
	default:
		return EMPTY_STRING;
	}
}

/// What undo says when it reaches the start of a history that `barrier` cleared
l10n::String barrierMessage(UndoBarrier barrier) {
	using enum l10n::String;
	switch (barrier) {
	case UndoBarrier::PRESET:
		return STRING_FOR_UNDO_CLEARED_BY_PRESET;
	case UndoBarrier::INSTRUMENT:
		return STRING_FOR_UNDO_CLEARED_BY_INSTRUMENT;
	case UndoBarrier::SCALE:
		return STRING_FOR_UNDO_CLEARED_BY_SCALE;
	case UndoBarrier::KIT_ROWS:
		return STRING_FOR_UNDO_CLEARED_BY_KIT_ROWS;
	case UndoBarrier::TRANSPOSE:
		return STRING_FOR_UNDO_CLEARED_BY_TRANSPOSE;
	case UndoBarrier::NEW_CLIP:
		return STRING_FOR_UNDO_CLEARED_BY_NEW_CLIP;
	case UndoBarrier::DELETE_CLIP:
		return STRING_FOR_UNDO_CLEARED_BY_DELETE_CLIP;
	case UndoBarrier::REARRANGE:
		return STRING_FOR_UNDO_CLEARED_BY_REARRANGE;
	case UndoBarrier::MENU:
		return STRING_FOR_UNDO_CLEARED_BY_MENU;
	case UndoBarrier::SAMPLE:
		return STRING_FOR_UNDO_CLEARED_BY_SAMPLE;
	case UndoBarrier::LOW_MEMORY:
		return STRING_FOR_UNDO_CLEARED_BY_LOW_MEMORY;
	default:
		return STRING_FOR_NOTHING_TO_UNDO;
	}
}
} // namespace

/// Says what was just undone (time BEFORE) or redone (AFTER), e.g. "Undo: note edit"
void ActionLogger::displayReverted(TimeType time) {
	l10n::String verb = (time == BEFORE) ? l10n::String::STRING_FOR_UNDO : l10n::String::STRING_FOR_REDO;
	Action* reverted = firstAction[1 - time]; // revert() just moved it to the front of the other list
	char const* whatText = nullptr;
	if (reverted != nullptr) {
		if (reverted->type == ActionType::AUTOMATION_EDIT) {
			whatText = "automation";
		}
		else if (l10n::String what = actionName(reverted->type); what != l10n::String::EMPTY_STRING) {
			whatText = l10n::get(what);
		}
	}

	if (whatText == nullptr || !display->haveOLED()) {
		display->consoleText(l10n::get(verb));
		return;
	}
	DEF_STACK_STRING_BUF(text, 48);
	text.append(l10n::get(verb));
	text.append(": ");
	text.append(whatText);
	display->consoleText(text.c_str());
}

/// Undo or redo found nothing to revert: say so, and for undo, what cleared the history if something did
void ActionLogger::displayNothingToRevert(TimeType time) {
	if (time == AFTER) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTHING_TO_REDO));
	}
	else if (display->haveOLED()) {
		display->displayPopup(l10n::get(barrierMessage(barrier)));
	}
	else {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTHING_TO_UNDO));
	}
}

const uint32_t reversionUIModes[] = {
    UI_MODE_AUDITIONING,
    UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
    UI_MODE_CLIP_PRESSED_IN_SONG_VIEW,
    UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
    0,
};

bool ActionLogger::allowedToDoReversion() {
	return (currentSong && getCurrentUI() == getRootUI() && isUIModeWithinRange(reversionUIModes));
}

void ActionLogger::notifyClipRecordingAborted(Clip* clip) {

	// If there's an Action which only recorded the beginning of this Clip recording, we don't want it anymore.
	if (firstAction[BEFORE] && firstAction[BEFORE]->type == ActionType::RECORD) {
		Consequence* firstConsequence = firstAction[BEFORE]->firstConsequence;
		// A RECORD Action can have no Consequences (e.g. one just made for an unfinished auto-overdub)
		if (firstConsequence && !firstConsequence->next
		    && firstConsequence->type == Consequence::CLIP_BEGIN_LINEAR_RECORD) {
			if (clip == ((ConsequenceClipBeginLinearRecord*)firstConsequence)->clip) {
				if (openScopes == 0) {
					deleteLastAction();
				}
				else {
					// An open scope may be recording into it: just empty it, and getNewAction() tidies it away later
					firstAction[BEFORE]->deleteAllConsequences(BEFORE, currentSong);
				}
			}
		}
	}
}

// This function relies on Consequences having been sequentially added for each subsequent "mini action", so looking at
// the noteRowId of the most recent one, we can then know that all further Consequences until we see the same noteRowId
// again are part of the same "mini action". This will get called in some cases (Action types) were only one NoteRow,
// not many, could have had the editing done to it: that's fine too, and barely any time is really wasted here. Returns
// whether whole Action was reverted, which is the only case where visual updating / rendering, and also the calling of
// expectEvent(), would have taken place
bool ActionLogger::undoJustOneConsequencePerNoteRow(ModelStack* modelStack) {

	bool revertedWholeAction = false;

	if (deleteLogIfStale(BEFORE)) {
		return false;
	}

	Consequence* firstConsequence = firstAction[BEFORE]->firstConsequence;
	if (firstConsequence) { // Should always be true

		// Work out if multiple Consequences per NoteRow (see big comment above). Only NoteArrayChanges carry a
		// noteRowId - if the most recent Consequence is something else, there's no "mini action" boundary to find.
		Consequence* nextForSameNoteRow = nullptr;
		if (firstConsequence->type == Consequence::NOTE_ARRAY_CHANGE) {
			int32_t firstNoteRowId = static_cast<ConsequenceNoteArrayChange*>(firstConsequence)->noteRowId;

			for (Consequence* thisConsequence = firstConsequence->next; thisConsequence;
			     thisConsequence = thisConsequence->next) {
				if (thisConsequence->type == Consequence::NOTE_ARRAY_CHANGE
				    && static_cast<ConsequenceNoteArrayChange*>(thisConsequence)->noteRowId == firstNoteRowId) {
					nextForSameNoteRow = thisConsequence;
					break;
				}
			}
		}

		// If multiple Consequences per NoteRow, just revert most recent one per NoteRow - everything before the next
		// Consequence for the same NoteRow
		if (nextForSameNoteRow) {
			Error revertError = Error::NONE;
			while (firstConsequence != nextForSameNoteRow) {
				Error error = firstConsequence->revert(
				    BEFORE, modelStack); // Unlike reverting a whole Action, this doesn't update anything
				                         // visually or call any expectEvent() functions
				if (error != Error::NONE && revertError == Error::NONE) {
					revertError = error;
				}
				firstAction[BEFORE]->firstConsequence = firstConsequence->next;

				firstConsequence->prepareForDestruction(BEFORE, modelStack->song);
				firstConsequence->~Consequence();
				delugeDealloc(firstConsequence);
				firstConsequence = firstAction[BEFORE]->firstConsequence;
			}

			// A change that didn't get reverted is gone from the log all the same, so the rest of it would no longer
			// match the song
			if (revertError != Error::NONE) {
				invalidateLogs((revertError == Error::INSUFFICIENT_RAM) ? UndoBarrier::LOW_MEMORY : UndoBarrier::NONE);
			}

			D_PRINTLN("did secret undo, just one Consequence");
		}

		// Or if only one Consequence (per NoteRow), revert whole Action
		else {
			revert(BEFORE, true, false);
			D_PRINTLN("did secret undo, whole Action");
			revertedWholeAction = true;
		}

		deleteLog(AFTER);
	}

	return revertedWholeAction;
}

// ---- ActionScope ----------------------------------------------------------------------------------------------------

ActionScope::ActionScope(Opened) : open_(true) {
	actionLogger.scopeOpened();
}

ActionScope::ActionScope(ActionType type, ActionAddition addition)
    // Got before this scope counts as open: only enclosing scopes stop getNewAction() tidying away an empty Action
    : action_(actionLogger.getNewAction(type, addition)), open_(true) {
	actionLogger.scopeOpened();
}

ActionScope ActionScope::continueNewest(ActionType type) {
	ActionScope scope(Opened{});
	Action* newest = actionLogger.firstAction[BEFORE];
	if (newest != nullptr && newest->type == type && newest->openForAdditions && !newest->stale) {
		scope.action_ = newest;
	}
	return scope;
}

ActionScope ActionScope::resume(ActionId id) {
	ActionScope scope(Opened{});
	Action* newest = actionLogger.firstAction[BEFORE];
	if (id != 0 && newest != nullptr && newest->id == id && newest->openForAdditions && !newest->stale) {
		scope.action_ = newest;
	}
	return scope;
}

ActionScope ActionScope::empty() {
	return ActionScope(Opened{});
}

ActionScope::ActionScope(ActionScope&& other) noexcept : action_(other.action_), open_(other.open_) {
	other.action_ = nullptr;
	other.open_ = false;
}

ActionScope& ActionScope::operator=(ActionScope&& other) noexcept {
	if (this != &other) {
		close();
		action_ = other.action_;
		open_ = other.open_;
		other.action_ = nullptr;
		other.open_ = false;
	}
	return *this;
}

ActionScope::~ActionScope() {
	close();
}

void ActionScope::close() {
	action_ = nullptr;
	if (open_) {
		open_ = false;
		actionLogger.scopeClosed();
	}
}

// ---- ActionRef ------------------------------------------------------------------------------------------------------

bool ActionRef::live() const {
	// A stale Action will only ever be deleted, never reverted: recording more into it would be wasted
	return action_ != nullptr && !action_->stale;
}

void ActionRef::lost() {
	actionLogger.invalidateLogs(UndoBarrier::LOW_MEMORY);
	if (action_ != nullptr) {
		action_->stale = true; // In case it isn't the newest (a nested scope's Action got in front)
		action_->openForAdditions = false;
	}
	action_ = nullptr;
}

void* ActionRef::allocateConsequence(size_t size) {
	if (!live()) {
		return nullptr;
	}
	void* memory = GeneralMemoryAllocator::get().allocLowSpeed(size);
	if (memory == nullptr) {
		lost();
	}
	return memory;
}

void ActionRef::adopt(Consequence* consequence) {
	action_->addConsequence(consequence);
}

bool ActionRef::add(Consequence* consequence) {
	if (!live()) {
		consequence->~Consequence();
		delugeDealloc(consequence);
		return false;
	}
	adopt(consequence);
	return true;
}

void ActionRef::recordParamChange(ModelStackWithAutoParam const* modelStack, bool stealData) {
	if (live()) {
		action_->recordParamChangeIfNotAlreadySnapshotted(modelStack, stealData);
	}
}

void ActionRef::recordParamChangeDefinitely(ModelStackWithAutoParam const* modelStack, bool stealData) {
	if (live()) {
		action_->recordParamChangeDefinitely(modelStack, stealData);
	}
}

void ActionRef::recordNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector, bool stealData,
                                      bool moveToFrontIfAlreadySnapshotted) {
	if (live()
	    && action_->recordNoteArrayChangeIfNotAlreadySnapshotted(clip, noteRowId, noteVector, stealData,
	                                                             moveToFrontIfAlreadySnapshotted)
	           != Error::NONE) {
		lost();
	}
}

void ActionRef::recordNoteArrayChangeDefinitely(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
                                                bool stealData) {
	if (live() && action_->recordNoteArrayChangeDefinitely(clip, noteRowId, noteVector, stealData) != Error::NONE) {
		lost();
	}
}

Error ActionRef::tryRecordNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
                                          bool stealData) {
	if (!live()) {
		return Error::NONE;
	}
	return action_->recordNoteArrayChangeIfNotAlreadySnapshotted(clip, noteRowId, noteVector, stealData);
}

Error ActionRef::tryRecordNoteArrayChangeDefinitely(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
                                                    bool stealData) {
	if (!live()) {
		return Error::NONE;
	}
	return action_->recordNoteArrayChangeDefinitely(clip, noteRowId, noteVector, stealData);
}

void ActionRef::recordNoteExistenceChange(InstrumentClip* clip, int32_t noteRowId, Note* note,
                                          ExistenceChangeType type) {
	if (live()) {
		action_->recordNoteExistenceChange(clip, noteRowId, note, type);
	}
}

void ActionRef::recordClipInstanceExistenceChange(Output* output, ClipInstance* clipInstance,
                                                  ExistenceChangeType type) {
	if (live()) {
		action_->recordClipInstanceExistenceChange(output, clipInstance, type);
	}
}

void ActionRef::recordClipLengthChange(Clip* clip, int32_t oldLength) {
	if (live()) {
		action_->recordClipLengthChange(clip, oldLength);
	}
}

bool ActionRef::recordClipExistenceChange(Song* song, ClipArray* clipArray, Clip* clip, ExistenceChangeType type) {
	return live() && action_->recordClipExistenceChange(song, clipArray, clip, type);
}

void ActionRef::recordAudioClipSampleChange(AudioClip* clip) {
	if (live()) {
		action_->recordAudioClipSampleChange(clip);
	}
}

bool ActionRef::containsParamChange(ParamCollection* paramCollection, int32_t paramId) const {
	return live() && action_->containsConsequenceParamChange(paramCollection, paramId);
}

bool ActionRef::containsNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, bool moveToFrontIfFound) const {
	return live() && action_->containsConsequenceNoteArrayChange(clip, noteRowId, moveToFrontIfFound);
}

Consequence* ActionRef::newestConsequence() const {
	return live() ? action_->firstConsequence : nullptr;
}

ActionId ActionRef::id() const {
	return live() ? action_->id : 0;
}

Clip* ActionRef::currentClip() const {
	return live() ? action_->currentClip : nullptr;
}

void ActionRef::setOffset(int8_t offset) {
	if (live()) {
		action_->offset = offset;
	}
}

void ActionRef::setPosToClearArrangementFrom(int32_t pos) {
	if (live()) {
		action_->posToClearArrangementFrom = pos;
	}
}

void ActionRef::setClipScrollAfterFromSong(bool zoomToo) {
	if (live()) {
		action_->xScrollClip[AFTER] = currentSong->xScroll[NAVIGATION_CLIP];
		if (zoomToo) {
			action_->xZoomClip[AFTER] = currentSong->xZoom[NAVIGATION_CLIP];
		}
	}
}

void ActionRef::updateYScrollClipViewAfter(InstrumentClip* clip) {
	if (live()) {
		action_->updateYScrollClipViewAfter(clip);
	}
}

void ActionRef::updateAfterState() {
	if (live()) {
		actionLogger.updateAction(action_);
	}
}

bool ActionRef::arrangerViewChangedSinceCreated() const {
	return live()
	       && (action_->xScrollArranger[BEFORE] != currentSong->xScroll[NAVIGATION_ARRANGEMENT]
	           || action_->xZoomArranger[BEFORE] != currentSong->xZoom[NAVIGATION_ARRANGEMENT]);
}

void ActionRef::dropClipStates() {
	if (live()) {
		if (action_->clipStates != nullptr) {
			delugeDealloc(action_->clipStates);
			action_->clipStates = nullptr;
		}
		action_->numClipStates = 0;
	}
}

Action* ActionRef::rawForConsequence(ConsequenceTag) const {
	return live() ? action_ : nullptr;
}
