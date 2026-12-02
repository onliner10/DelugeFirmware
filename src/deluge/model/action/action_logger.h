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

#pragma once

#include "definitions_cxx.hpp"
#include "gui/views/performance_view.h"
#include "model/action/action.h"
#include "model/action/action_ref.h"
#include <cstdint>

class ParamCollection;
class Sound;
class ModelStack;

class ActionLogger {
public:
	ActionLogger();

	void recordUnautomatedParamChange(ModelStackWithAutoParam const* modelStack,
	                                  ActionType actionType = ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	void recordSwingChange(int8_t swingBefore, int8_t swingAfter);
	void recordTempoChange(uint64_t timePerBigBefore, uint64_t timePerBigAfter);
	/// Returns the type of the Action it recorded into, or MISC if none
	ActionType recordPerformanceViewPress(FXColumnPress fxPressBefore[kDisplayWidth],
	                                      FXColumnPress fxPressAfter[kDisplayWidth], int32_t xDisplay);
	void closeAction(ActionType actionType);
	void closeActionUnlessCreatedJustNow(ActionType actionType);
	/// Nothing done so far can be undone or redone any more: the user did something that can't be. `why` is what undo
	/// shows when it reaches the start of the history. Deletes the history, or if an ActionScope is open (someone may
	/// still be recording into an Action), invalidates it now and deletes it when the outermost scope closes.
	void resetHistory(UndoBarrier why);
	/// Makes sure nothing logged so far can be undone or redone any more, without freeing anything now: the Actions
	/// are only marked, and deleted when an undo or redo reaches them. Unlike resetHistory(), this never deletes even
	/// once the scopes close, so it is what playback (e.g. a sequenced transpose) uses.
	void invalidateLogs(UndoBarrier reason = UndoBarrier::NONE);
	bool revert(TimeType time, bool updateVisually = true, bool doNavigation = true);
	void undo();
	void redo();
	bool undoJustOneConsequencePerNoteRow(ModelStack* modelStack);
	bool allowedToDoReversion();
	void notifyClipRecordingAborted(Clip* clip);

	/// The newest Action that undo (BEFORE) or redo (AFTER) would revert, to look at: record into one through an
	/// ActionScope. nullptr if none. Don't keep it: use its id.
	[[nodiscard]] Action const* newestAction(TimeType time = BEFORE) const { return firstAction[time]; }
	/// The id of the newest Action that undo would revert, or 0
	[[nodiscard]] ActionId newestActionId() const;
	/// How many ActionScopes are open now
	[[nodiscard]] int32_t openScopeCount() const { return openScopes; }
	/// In debug and emulator builds, freezes with E490 if an ActionScope is still open where none should be (between
	/// UI events)
	void checkNoScopesOpen(char const* where) const;

	/// RAII guard permitting an explicitly undoable SoundEditor operation (such as deleting a patch cable)
	/// to record an Action into the root view's undo stack without enabling Undo for non-undoable menu edits.
	class SoundEditorUndoScope {
	public:
		explicit SoundEditorUndoScope(ActionLogger& logger);
		~SoundEditorUndoScope();
		SoundEditorUndoScope(SoundEditorUndoScope const&) = delete;
		SoundEditorUndoScope& operator=(SoundEditorUndoScope const&) = delete;

	private:
		ActionLogger& logger_;
	};

private:
	// Only ActionScope gets Actions, and only resetHistory() deletes the history: nothing outside can hold an Action*
	// that these free or move
	friend class ActionScope;
	friend class ActionRef;

	// warning - super not thread safe
	Action* getNewAction(ActionType newActionType,
	                     ActionAddition addToExistingIfPossible = ActionAddition::NOT_ALLOWED);
	/// `reason` is what undo shows when it reaches the start of the history
	void deleteAllLogs(UndoBarrier reason = UndoBarrier::NONE);
	void updateAction(Action* newAction);

	/// Deletes every Action that invalidateLogs() marked, and everything older, in both lists
	void deleteStaleLogs();
	void deleteLog(int32_t time);
	void scopeOpened() { openScopes++; }
	void scopeClosed();

	ActionType getParameterChangeActionType() const;
	Error revertAction(Action* action, bool updateVisually, bool doNavigation, TimeType time);
	void deleteLastActionIfEmpty();
	void deleteLastAction();
	bool deleteLogIfStale(TimeType time);
	void displayReverted(TimeType time);
	void displayNothingToRevert(TimeType time);

	Action* firstAction[2];
	UndoBarrier barrier = UndoBarrier::NONE;
	ActionId lastActionId = 0;
	int32_t openScopes = 0;
	int32_t allowSoundEditorUndoDepth = 0;
	/// resetHistory() was called while a scope was open: delete the stale history when the last one closes
	bool resetPending = false;
	UndoBarrier pendingBarrier = UndoBarrier::NONE;
};

extern ActionLogger actionLogger;
