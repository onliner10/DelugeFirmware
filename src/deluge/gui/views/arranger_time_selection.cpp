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

// Time selection in the arranger, like cutting and splicing tape. Holding Learn, a pad selects its column on every
// track and a second pad spans the range between them. The selection stays after Learn is released and scrolls with
// the song; Learn + a pad later moves the nearer edge to that pad (or extends to it), so ranges longer than the screen
// are selected by scrolling or zooming in between. A tap on Learn alone, or on any pad, ends it.
//
// With a selection:
//   Shift + Save          cuts the selected time out, and the rest of the song closes up behind it
//   Shift + <> right      inserts that much empty time where the selection is (one selection length per detent)
//   Shift + <> left       cuts, like Shift + Save
//   <> held + Back        clears what's in the selection and leaves the gap
//   hold a pad in it, then another pad      moves the selected time to that pad's left edge, before what is on that
//                                           pad now: the song closes up where it was and opens up where it goes
//   hold a pad in it, then Shift + a pad    copies it there, opening up the song for it (the pad just after the
//                                           selection repeats it)
//   hold a pad in it, then Play             loops it (again: stops looping). Playback started while it loops starts
//                                           in it. The loop lasts as long as the selection, which stays while a
//                                           clip is visited: while it loops, a tap on a clip in it opens the clip.
// A moved or copied selection stays selected where it went, so it can be moved on or copied again.
//
// Clip instances crossing an edge of the selection are cut exactly at that edge, so everything keeps sounding as it
// did. A clip plays its loop from where its instance starts, so a piece that now has to start in the middle of the
// clip's loop gets a white copy of the clip with its content turned round to start there (notes and automation wrap
// within the loop; an audio clip's sample window moves). The second piece of a split white clip gets a copy too,
// since a white clip belongs to one instance. An audio piece longer than what's left of its sample window can't be
// made that way: the edit is refused with a popup naming the track, before anything changes.

#include "definitions_cxx.hpp"
#include "gui/combos/gesture_list.h"
#include "gui/context_menu/arranger_time_menu.h"
#include "gui/ui/rename/rename_arranger_part_ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/arranger_viewport.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/arranger_clip_helpers.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_node_vector.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

namespace {

// Whether a clip instance's content, from delta ticks in, is what its clip plays from the start of its loop - so a
// piece of the instance can start there and sound the same
bool startsOnLoop(ClipInstance const* clipInstance, int32_t delta) {
	if (clipInstance->clip == nullptr || clipInstance->clip->loopLength <= 0) {
		return true;
	}
	return delta % clipInstance->clip->loopLength == 0;
}

// A refusal explains itself, so it stays up long enough to read
void showRefusal(char const* text) {
	display->displayPopup(text);
	if (display->haveOLED()) {
		uiTimerManager.setTimer(TimerName::DISPLAY, 2500);
	}
}

char const* outputName(Output* output) {
	return output->name.isEmpty() ? "a track" : output->name.get();
}

} // namespace

std::optional<ActionResult> ArrangerView::timeSelectionPadAction(int32_t x, int32_t y, int32_t velocity) {
	if (x >= kDisplayWidth || y < 0 || y >= kDisplayHeight) {
		return std::nullopt;
	}

	// The release of a press the selection took
	if (!velocity) {
		if (timeSelectionGrab.held && timeSelectionGrab.x == x && timeSelectionGrab.y == y) {
			timeSelectionGrab.held = false;
			timeSelectionPadsHeld[y] &= ~(1u << x);
			// A tap on a clip in the selection opens it, like anywhere in the arranger. The selection (and its
			// loop) stays for when you come back.
			if (!timeSelectionGrab.used && timeSelectionActive) {
				(void)openClipInLoop(x, y);
			}
			if (getCurrentUI() == this) {
				renderDisplay();
			}
			return ActionResult::DEALT_WITH;
		}
		if (timeSelectionPadsHeld[y] & (1u << x)) {
			timeSelectionPadsHeld[y] &= ~(1u << x);
			return ActionResult::DEALT_WITH;
		}
		return std::nullopt;
	}

	// A press the selection doesn't take must not have its release swallowed
	timeSelectionPadsHeld[y] &= ~(1u << x);

	if (getCurrentUI() != this) {
		return std::nullopt;
	}

	bool learnHeld = currentUIMode == UI_MODE_MIDI_LEARN
	                 && deluge::gui::combos::kPad.is(deluge::gui::combos::gesture::arranger::SelectTime);
	if (learnHeld) {
		timeSelectionPadPress(x);
	}
	// Holding a pad in the selection: this pad is where it goes
	else if (timeSelectionGrab.held && timeSelectionActive) {
		timeSelectionGrab.used = true;
		bool copy = deluge::gui::combos::kPad.is(deluge::gui::combos::gesture::arranger::CopyTime);
		deluge::gui::combos::used(copy ? deluge::gui::combos::gesture::arranger::CopyTime
		                               : deluge::gui::combos::gesture::arranger::MoveTime);
		moveSelectedTime(std::max(getPosFromSquare(x), 0_i32), copy);
	}
	else if (timeSelectionActive && currentUIMode == UI_MODE_NONE && !held(deluge::gui::combos::route::Shift)) {
		// A pad in the selection holds it, for moving, copying or looping it
		if (getPosFromSquare(x) < timeSelectionEnd && getPosFromSquare(x + 1) > timeSelectionStart) {
			timeSelectionGrab.held = true;
			timeSelectionGrab.used = false;
			timeSelectionGrab.x = x;
			timeSelectionGrab.y = y;
			renderDisplay(); // The selection screen shows what the held pad does
		}
		// Pads outside it work as usual, and the selection stays (Back, a tap on Learn or Deselect end it)
		else {
			return std::nullopt;
		}
	}
	else {
		return std::nullopt;
	}

	timeSelectionPadsHeld[y] |= (1u << x);
	return ActionResult::DEALT_WITH;
}

// Opens the clip on that pad, if there is one. The selection and its loop stay for when the arranger is back.
bool ArrangerView::openClipInLoop(int32_t x, int32_t y) {
	Output* output = outputsOnScreen[y];
	if (output == nullptr) {
		return false;
	}
	int32_t pos = getPosFromSquare(x);
	ClipInstance* clipInstance = output->clipInstances.getElement(output->clipInstances.search(pos + 1, LESS));
	if (clipInstance == nullptr || clipInstance->clip == nullptr || clipInstance->pos + clipInstance->length <= pos) {
		return false;
	}
	deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::OpenClipInLoop);
	yPressedEffective = y;
	transitionToClipView(clipInstance, pos);
	return true;
}

void ArrangerView::timeSelectionPadPress(int32_t x) {
	int32_t xScroll = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	int32_t squareStart = std::max(getPosFromSquare(x, xScroll), 0_i32);
	int32_t squareEnd = getPosFromSquare(x + 1, xScroll);
	if (squareEnd <= squareStart) {
		return;
	}
	deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::SelectTime);
	timeSelectionGesture.used = true;

	if (!timeSelectionGesture.hasAnchor) {
		timeSelectionGesture.hasAnchor = true;
		timeSelectionGesture.anchorStart = squareStart;
		timeSelectionGesture.anchorEnd = squareEnd;

		if (!timeSelectionActive) {
			timeSelectionStart = squareStart;
			timeSelectionEnd = squareEnd;
		}
		// With a selection already there, this pad becomes its new edge: outside it, the selection grows to it;
		// inside, the nearer edge moves to it
		else if (squareStart < timeSelectionStart) {
			timeSelectionStart = squareStart;
		}
		else if (squareEnd > timeSelectionEnd) {
			timeSelectionEnd = squareEnd;
		}
		else if (squareStart - timeSelectionStart <= timeSelectionEnd - squareEnd) {
			timeSelectionStart = squareStart;
		}
		else {
			timeSelectionEnd = squareEnd;
		}
	}

	// Another pad in the same hold of Learn: everything between the two
	else {
		timeSelectionStart = std::min(squareStart, timeSelectionGesture.anchorStart);
		timeSelectionEnd = std::max(squareEnd, timeSelectionGesture.anchorEnd);
	}

	timeSelectionActive = true;
	timeSelectionSong = currentSong;
	if (arrangement.hasLoop()) {
		arrangement.setLoop(timeSelectionStart, timeSelectionEnd); // The loop follows the selection
	}
	markSelectionNewest();
	popupTimeSelection();
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

void ArrangerView::timeSelectionLearnButton(bool on) {
	if (on) {
		timeSelectionGesture.used = false;
		timeSelectionGesture.hasAnchor = false;
	}
	// A tap on Learn alone ends the selection
	else if (!timeSelectionGesture.used && currentUIMode == UI_MODE_MIDI_LEARN && timeSelectionActive) {
		deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::EndTimeSelection);
		clearTimeSelection();
	}
}

void ArrangerView::clearTimeSelection() {
	bool wasActive = timeSelectionActive;
	timeSelectionActive = false;
	timeSelectionGesture.hasAnchor = false;
	timeSelectionGrab.used = true; // Its release mustn't do anything now
	if (arrangement.hasLoop()) {
		arrangement.clearLoop();
		display->displayPopup(display->haveOLED() ? "Loop off" : "LPOF");
	}
	if (!wasActive) {
		return;
	}
	if (currentUIMode != UI_MODE_MIDI_LEARN) {
		indicator_leds::setLedState(IndicatorLED::LEARN, false);
	}
	if (getCurrentUI() == this) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
	}
}

namespace {

// Undo record for the selection: undo brings back the selection the edit started from, redo the one it left
class ConsequenceTimeSelection final : public Consequence {
public:
	ConsequenceTimeSelection(ArrangerView::SelectionState before, ArrangerView::SelectionState after)
	    : before(before), after(after) {}
	Error revert(TimeType time, ModelStack* modelStack) override {
		arrangerView.applySelectionState((time == BEFORE) ? before : after);
		return Error::NONE;
	}

private:
	ArrangerView::SelectionState before;
	ArrangerView::SelectionState after;
};

void recordSelectionForUndo(ActionRef action, ArrangerView::SelectionState before, ArrangerView::SelectionState after) {
	action.addNew<ConsequenceTimeSelection>(before, after);
}

} // namespace

void ArrangerView::applySelectionState(SelectionState state) {
	timeSelectionActive = state.active && state.end > state.start;
	timeSelectionStart = state.start;
	timeSelectionEnd = state.end;
	timeSelectionGesture.hasAnchor = false;
	if (timeSelectionActive) {
		timeSelectionSong = currentSong;
		if (arrangement.hasLoop()) {
			arrangement.setLoop(timeSelectionStart, timeSelectionEnd);
		}
	}
	else {
		arrangement.clearLoop();
	}
	if (currentUIMode != UI_MODE_MIDI_LEARN) {
		indicator_leds::setLedState(IndicatorLED::LEARN, timeSelectionActive);
	}
	if (getCurrentUI() == this) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
	}
}

// Whether making or changing the selection is the newest thing done - so Back ends it rather than undoing
bool ArrangerView::selectionIsNewest() const {
	return timeSelectionActive && actionLogger.newestActionId() == timeSelectionMark;
}

void ArrangerView::markSelectionNewest() {
	timeSelectionMark = actionLogger.newestActionId();
}

// Cuts out, opens up (inserts) or clears start-end, and leaves the selection as after - all in one undo step, which
// also brings the selection back. Returns whether the edit was done.
bool ArrangerView::editTime(TimeEdit edit, int32_t start, int32_t end, SelectionState after, bool isNudge,
                            bool* outViewportChanged) {
	if (outViewportChanged != nullptr) {
		*outViewportChanged = false;
	}
	if (arrangement.hasPlaybackActive() || playbackHandler.recording != RecordingMode::OFF) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
		showRefusal(display->haveOLED() ? "Stop playback first" : "STOP");
		return false;
	}

	int32_t length = end - start;
	if (length <= 0) {
		return false;
	}

	if (edit == TimeEdit::INSERT && static_cast<int32_t>(getMaxLength()) > kMaxSequenceLength - length) {
		showRefusal(display->haveOLED() ? "Song would be too long" : "LONG");
		return false;
	}

	// The edit works on timeSelectionStart / End
	SelectionState before = selectionState();
	timeSelectionStart = start;
	timeSelectionEnd = end;

	// Check every track and make the copies needed before changing anything, so a refused edit leaves the song as it
	// was and no undo step
	if (!planTimeEdit(edit)) {
		timeSelectionStart = before.start;
		timeSelectionEnd = before.end;
		return false;
	}

	ActionType actionType = (edit == TimeEdit::CUT)      ? ActionType::ARRANGEMENT_TIME_CONTRACT
	                        : (edit == TimeEdit::INSERT) ? ActionType::ARRANGEMENT_TIME_EXPAND
	                                                     : ActionType::CLIP_INSTANCE_EDIT;
	ActionScope actionScope(actionType, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();

	// Nothing may keep pointing into the instance arrays we're about to change
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);

	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		applyTimeEdit(edit, output, action);
	}
	discardTimeEditCopies(); // Only ones the edit didn't use, which shouldn't happen

	// Parts follow the time
	if (edit != TimeEdit::CLEAR && currentSong->arrangerParts.size() > 0) {
		recordArrangerPartsForUndo(action);
		if (edit == TimeEdit::CUT) {
			currentSong->arrangerParts.cutTime(start, length);
		}
		else {
			currentSong->arrangerParts.insertTime(start, length);
		}
	}

	// Song-level automation
	switch (edit) {
	case TimeEdit::CUT:
		shiftAutomationHorizontally(start, -1, -length, action);
		break;
	case TimeEdit::INSERT:
		shiftAutomationHorizontally(start, 1, length, action);
		break;
	case TimeEdit::CLEAR:
		// Unless automation is only ever cleared in automation view: out, then back in as a flat stretch
		if (!FlashStorage::automationClear) {
			shiftAutomationHorizontally(start, -1, -length, action);
			shiftAutomationHorizontally(start, 1, length, action);
		}
		break;
	}

	recordSelectionForUndo(action, before, after);

	// Keep the last touched position on the same music
	if (lastInteractedPos >= start) {
		if (edit == TimeEdit::INSERT) {
			lastInteractedPos += length;
		}
		else if (edit == TimeEdit::CUT) {
			lastInteractedPos = std::max(lastInteractedPos - length, start);
		}
	}

	// Anchor viewport to the same music or smoothly reveal the splice / end of song
	auto editKind = (edit == TimeEdit::CUT)      ? deluge::gui::arranger_viewport::TimeEditKind::CUT
	                : (edit == TimeEdit::INSERT) ? deluge::gui::arranger_viewport::TimeEditKind::INSERT
	                                             : deluge::gui::arranger_viewport::TimeEditKind::CLEAR;
	int32_t oldScroll = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	int32_t xZoom = static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]);
	int32_t newSongEnd = static_cast<int32_t>(getMaxLength());
	auto nav = deluge::gui::arranger_viewport::computeScrollAfterTimeEdit(
	    editKind, start, end, oldScroll, xZoom, newSongEnd, kMaxSequenceLength, kDisplayWidth, isNudge);

	timeSelectionStart = before.start;
	timeSelectionEnd = before.end;
	applySelectionState(after);

	if (nav.changed) {
		scrollToPos(nav.scroll, nav.animate);
		action.updateAfterState();
	}
	if (outViewportChanged != nullptr) {
		*outViewportChanged = nav.changed;
	}

	// One edit, one undo step: nothing that follows (like Shift + <> without a selection) may add itself to it
	actionLogger.closeAction(actionType);
	if (getCurrentUI() == this) {
		renderDisplay();
	}
	return true;
}

// Cut out / insert a gap / clear: the selected time is gone (or emptied), so the selection ends. The popup says what
// happened where, and the stretch lights up for a moment.
bool ArrangerView::editSelectedTime(TimeEdit edit) {
	int32_t start = timeSelectionStart;
	int32_t end = timeSelectionEnd;
	bool viewportChanged = false;
	if (!editTime(edit, start, end, SelectionState{false, start, end}, false, &viewportChanged)) {
		return false;
	}
	char detail[40] = "";
	char const* detailPtr = nullptr;
	if (viewportChanged && display->haveOLED()) {
		char viewRange[24];
		formatVisibleRange(viewRange, sizeof(viewRange));
		if (viewRange[0] == 'B') {
			viewRange[0] = 'b';
		}
		snprintf(detail, sizeof(detail), "Now at %s", viewRange);
		detailPtr = detail;
	}
	int32_t column = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	switch (edit) {
	case TimeEdit::CUT:
		popupTimeEdit("Cut out", start, end, detailPtr);
		flashTime(start, start + column, FlashKind::CUT); // Where the song closed up
		break;
	case TimeEdit::INSERT:
		popupTimeEdit("Gap inserted:", start, end, detailPtr);
		flashTime(start, end);
		break;
	case TimeEdit::CLEAR:
		popupTimeEdit("Cleared", start, end);
		flashTime(start, end);
		break;
	}
	return true;
}

// Shift + <> with a selection: one column of time at the selection's start (where the marker shows while Shift is
// held). Right adds an empty column there, and the selection moves along with what's in it; left removes that column,
// the selection's first.
void ArrangerView::nudgeTimeAtSelection(int32_t direction) {
	int32_t column = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	int32_t start = timeSelectionStart;
	int32_t end = timeSelectionEnd;
	if (direction > 0) {
		if (editTime(TimeEdit::INSERT, start, start + column, SelectionState{true, start + column, end + column},
		             true)) {
			popupTimeEdit("Added empty", start, start + column);
			flashTime(start, start + column);
		}
	}
	else {
		int32_t removed = std::min(column, end - start);
		SelectionState after =
		    (end - start > removed) ? SelectionState{true, start, end - removed} : SelectionState{false, start, end};
		if (editTime(TimeEdit::CUT, start, start + removed, after, true)) {
			popupTimeEdit("Removed", start, start + removed);
			flashTime(start, start + column, FlashKind::CUT);
		}
	}
}

// "Cut out bars 3-4", "Removed 5.2"...
void ArrangerView::popupTimeEdit(char const* verb, int32_t start, int32_t end, char const* detail) {
	char range[32];
	formatTimeRange(start, end, range, sizeof(range));
	char buffer[96];
	if (display->haveOLED()) {
		if (range[0] == 'B') {
			range[0] = 'b'; // "bars 3-4"
		}
		if (detail != nullptr && detail[0] != '\0') {
			snprintf(buffer, sizeof(buffer), "%s %s\n%s", verb, range, detail);
		}
		else {
			snprintf(buffer, sizeof(buffer), "%s %s", verb, range);
		}
	}
	else {
		snprintf(buffer, sizeof(buffer), "%s", range);
	}
	display->displayPopup(buffer);
}

void ArrangerView::flashTime(int32_t start, int32_t end, FlashKind kind) {
	flashStart = start;
	flashEnd = end;
	flashKind = kind;
	flashUntil = AudioEngine::audioSampleTimer + kSampleRate; // About a second
	if (flashUntil == 0) {
		flashUntil = 1;
	}
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

namespace {

// The piece of an instance that an edit leaves starting somewhere else in its clip than where the instance started
struct MovedPiece {
	ClipInstance* clipInstance = nullptr;
	int32_t offset = 0; // How far into the instance the piece starts
	int32_t length = 0; // How long the piece is
	bool split = false; // It becomes a second instance, next to the instance's first part
};

// The instance on this track, if any, that an edit leaves a piece of starting elsewhere in it. There's at most one:
// the one spanning or straddling the edge where the song closes up or opens.
MovedPiece findMovedPiece(Output* output, bool insert, bool cut, int32_t start, int32_t end) {
	for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
		ClipInstance* clipInstance = output->clipInstances.getElement(i);
		int32_t pos = clipInstance->pos;
		int32_t instanceEnd = pos + clipInstance->length;
		if (insert) {
			// The one straddling the insertion point is split there
			if (pos < start && instanceEnd > start) {
				return {clipInstance, start - pos, instanceEnd - start, true};
			}
		}
		else if (instanceEnd <= start || pos >= end) {}
		else if (pos >= start && instanceEnd > end) {
			// Starts inside, ends after: what's left starts where the selection ends in it
			return {clipInstance, end - pos, instanceEnd - end, false};
		}
		else if (pos < start && instanceEnd > end) {
			// Spans the whole selection. Cutting a whole number of its loops out of it keeps one instance
			if (cut && startsOnLoop(clipInstance, end - start)) {
				return {};
			}
			return {clipInstance, end - pos, instanceEnd - end, true};
		}
	}
	return {};
}

} // namespace

// Makes the white copies the edit will need. Refuses the edit (with a popup) if one can't be made.
bool ArrangerView::planTimeEdit(TimeEdit edit) {
	int32_t start = timeSelectionStart;
	int32_t end = timeSelectionEnd;
	numTimeEditCopies = 0;

	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		MovedPiece piece = findMovedPiece(output, edit == TimeEdit::INSERT, edit == TimeEdit::CUT, start, end);
		ClipInstance* clipInstance = piece.clipInstance;
		if (clipInstance == nullptr) {
			continue;
		}
		if (piece.split && !output->clipInstances.ensureEnoughSpaceAllocated(1)) {
			discardTimeEditCopies();
			display->displayError(Error::INSUFFICIENT_RAM);
			return false;
		}

		Clip* clip = clipInstance->clip;
		if (clip == nullptr) {
			continue; // An empty instance has nothing to start anywhere
		}
		int32_t turn = (clip->loopLength > 0) ? piece.offset % clip->loopLength : 0;
		// A second instance of a white clip needs its own copy even when it starts on the loop
		if (turn == 0 && !(piece.split && clip->isArrangementOnlyClip())) {
			continue;
		}

		if (!makeTurnedCopy(output, clip, turn, piece.length, -1, -1)) {
			return false;
		}
	}
	return true;
}

// Makes a white copy of clip with its content turned by turn ticks, for a piece of an instance pieceLength long.
// When exactLength is true, an InstrumentClip's loop is also repeated or trimmed to pieceLength so editing the white
// slice shows just that bar/fill length. Refuses (discarding the copies made so far, with a popup) if it can't be made.
bool ArrangerView::makeTurnedCopy(Output* output, Clip* clip, int32_t turn, int32_t pieceLength, int32_t instanceIndex,
                                  int32_t pieceIndex, bool exactLength) {
	if (numTimeEditCopies >= kMaxTimeEditCopies) {
		discardTimeEditCopies();
		showRefusal(display->haveOLED() ? "Too many clips" : "MANY"); // Also reached by Make unique, not just cuts
		return false;
	}

	bool possible = true;

	// Audio: the copy's sample window starts that much later, so it has to stay inside the sample, and the piece
	// can't be longer than what's left of the loop (where the original wraps back to the window's start)
	if (clip->type == ClipType::AUDIO && turn != 0) {
		AudioClip* audioClip = static_cast<AudioClip*>(clip);
		Sample* sample = static_cast<Sample*>(audioClip->sampleHolder.audioFile);
		possible = audioClip->recorder == nullptr && sample != nullptr && pieceLength <= clip->loopLength - turn
		           && static_cast<int64_t>(audioClip->sampleHolder.startPos) + audioClip->getSamplesFromTicks(turn)
		                  <= static_cast<int64_t>(sample->lengthInSamples);
	}

	if (possible) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(clip);
		if (!currentSong->arrangementOnlyClips.ensureEnoughSpaceAllocated(numTimeEditCopies + 1)
		    || clip->clone(modelStack, true) != Error::NONE) {
			discardTimeEditCopies();
			display->displayError(Error::INSUFFICIENT_RAM);
			return false;
		}
		Clip* copy = static_cast<Clip*>(modelStack->getTimelineCounter());
		copy->section = 255;
		copy->activeIfNoSolo = false; // Always for arrangement-only clips on creation
		timeEditCopies[numTimeEditCopies++] = {output, copy, instanceIndex, pieceIndex};

		// Turn its content so the loop starts where the piece starts
		if (turn != 0) {
			possible = copy->shiftHorizontally(modelStack, -turn, true, true);
		}
		if (possible && exactLength && copy->type == ClipType::INSTRUMENT) {
			static_cast<InstrumentClip*>(copy)->repeatOrChopToExactLength(modelStack, pieceLength);
		}
	}

	if (!possible) {
		discardTimeEditCopies();
		char buffer[64];
		if (display->haveOLED()) {
			snprintf(buffer, sizeof(buffer), "Can't cut the audio clip on %s there", outputName(output));
		}
		else {
			snprintf(buffer, sizeof(buffer), "AUDIO");
		}
		showRefusal(buffer);
		return false;
	}
	return true;
}

// Copies that never went into the song
void ArrangerView::discardTimeEditCopies() {
	for (int32_t c = 0; c < numTimeEditCopies; c++) {
		if (timeEditCopies[c].clip != nullptr) {
			currentSong->retireClip(*timeEditCopies[c].clip, InstrumentRemoval::NONE);
			timeEditCopies[c].clip = nullptr;
		}
	}
	numTimeEditCopies = 0;
}

// Puts this track's copy in the song, as an undoable creation, and hands it over
Clip* ArrangerView::takeTimeEditCopy(Output* output, ActionRef action) {
	for (int32_t c = 0; c < numTimeEditCopies; c++) {
		Clip* copy = timeEditCopies[c].clip;
		if (timeEditCopies[c].output != output || copy == nullptr) {
			continue;
		}
		timeEditCopies[c].clip = nullptr;
		(void)currentSong->arrangementOnlyClips.insertClipAtIndex(copy, 0); // Can't fail: space was made beforehand
		if (!action
		    || !action.recordClipExistenceChange(currentSong, &currentSong->arrangementOnlyClips, copy,
		                                         ExistenceChangeType::CREATE)) {
			action.lost(); // No undo record for it: earlier steps would no longer match the song
		}
		return copy;
	}
	return nullptr;
}

// Every step leaves the instances sorted by position with no overlaps, so each undo record finds its instance by
// position, forwards and backwards: moves to the left go left to right, moves to the right go right to left.
void ArrangerView::applyTimeEdit(TimeEdit edit, Output* output, ActionRef action) {
	int32_t start = timeSelectionStart;
	int32_t end = timeSelectionEnd;
	int32_t length = end - start;
	ClipInstanceVector& instances = output->clipInstances;

	if (edit == TimeEdit::INSERT) {
		for (int32_t i = instances.getNumElements() - 1; i >= 0; i--) {
			ClipInstance* clipInstance = instances.getElement(i);
			int32_t pos = clipInstance->pos;
			int32_t instanceEnd = pos + clipInstance->length;
			Clip* clip = clipInstance->clip;

			if (pos >= start) {
				clipInstance->change(action, output, pos + length, clipInstance->length, clip);
			}
			else {
				if (instanceEnd > start) {
					clipInstance->change(action, output, pos, start - pos, clip);
					Clip* copy = takeTimeEditCopy(output, action);
					insertClipInstancePiece(output, start + length, instanceEnd - start, copy ? copy : clip, action);
				}
				break;
			}
		}
		return;
	}

	int32_t i = 0;
	while (i < instances.getNumElements()) {
		ClipInstance* clipInstance = instances.getElement(i);
		int32_t pos = clipInstance->pos;
		int32_t instanceLength = clipInstance->length;
		int32_t instanceEnd = pos + instanceLength;
		Clip* clip = clipInstance->clip;

		if (instanceEnd <= start) {
			i++;
		}
		else if (pos >= end) {
			if (edit == TimeEdit::CLEAR) {
				break;
			}
			clipInstance->change(action, output, pos - length, instanceLength, clip);
			i++;
		}
		else if (pos >= start && instanceEnd <= end) {
			deleteClipInstance(output, i, clipInstance, action); // Leaves i on the next one
		}
		else if (pos < start && instanceEnd <= end) {
			clipInstance->change(action, output, pos, start - pos, clip);
			i++;
		}
		else if (pos >= start) {
			// Starts inside, ends after: keeps the part after the selection, which closes up to its start (cut) or
			// stays where it is (clear). If that part starts mid-loop it plays a turned copy, and a white clip
			// replaced that way goes.
			int32_t newPos = (edit == TimeEdit::CUT) ? start : end;
			Clip* copy = takeTimeEditCopy(output, action);
			clipInstance->change(action, output, newPos, instanceEnd - end, copy ? copy : clip);
			if (copy != nullptr && clip != nullptr && clip->isArrangementOnlyClip()) {
				currentSong->deletingClipInstanceForClip(output, clip, action, true);
			}
			i++;
		}
		else {
			// Spans the whole selection
			if (edit == TimeEdit::CUT && startsOnLoop(clipInstance, length)) {
				clipInstance->change(action, output, pos, instanceLength - length, clip);
				i++;
			}
			else {
				clipInstance->change(action, output, pos, start - pos, clip);
				int32_t newPos = (edit == TimeEdit::CUT) ? start : end;
				Clip* copy = takeTimeEditCopy(output, action);
				insertClipInstancePiece(output, newPos, instanceEnd - end, copy ? copy : clip, action);
				i += 2;
			}
		}
	}
}

void ArrangerView::insertClipInstancePiece(Output* output, int32_t pos, int32_t length, Clip* clip, ActionRef action) {
	int32_t i = output->clipInstances.insertAtKey(pos);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (clipInstance == nullptr) {
		display->displayError(Error::INSUFFICIENT_RAM); // Space was made beforehand, so this shouldn't happen
		return;
	}
	clipInstance->length = length;
	clipInstance->clip = clip;
	if (action) {
		action.recordClipInstanceExistenceChange(output, clipInstance, ExistenceChangeType::CREATE);
	}
}

// ---- Moving and copying the selected time ----

namespace {

constexpr int32_t kToTheEnd = std::numeric_limits<int32_t>::max();

// The first instance on the track that ends after pos
int32_t firstInstanceEndingAfter(Output* output, int32_t pos) {
	int32_t i = output->clipInstances.search(pos, LESS);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (clipInstance != nullptr && clipInstance->pos + clipInstance->length > pos) {
		return i;
	}
	return i + 1;
}

// Whether a piece of an instance, offset ticks into it, needs a white copy of the clip rather than the clip itself:
// it starts mid-loop, or it's a further piece of a white clip, which can only have one instance
bool pieceNeedsCopy(Clip const* clip, int32_t offset, bool duplicate) {
	if (clip == nullptr) {
		return false;
	}
	if (clip->isArrangementOnlyClip()) {
		return duplicate || offset != 0;
	}
	return clip->loopLength > 0 && offset % clip->loopLength != 0;
}

// The first position whose content the edit reads or changes: instances ending after it get replaced by their pieces
int32_t firstTouchedPos(ArrangerView::TimePiece const* pieces, int32_t numPieces) {
	int32_t pos = pieces[0].srcEnd;
	for (int32_t k = 1; k < numPieces; k++) {
		pos = std::min(pos, pieces[k].srcStart);
	}
	return pos;
}

// Calls f(pieceIndex, destPos, length, offset) for each piece of the instance the edit leaves
template <typename F>
void forEachPiece(ClipInstance const* clipInstance, ArrangerView::TimePiece const* pieces, int32_t numPieces, F f) {
	int32_t pos = clipInstance->pos;
	int32_t end = pos + clipInstance->length;
	for (int32_t k = 0; k < numPieces; k++) {
		ArrangerView::TimePiece const& piece = pieces[k];
		int32_t from = std::max(pos, piece.srcStart);
		int32_t to = std::min(end, piece.srcEnd);
		if (from < to) {
			f(k, piece.destStart + (from - piece.srcStart), to - from, from - pos);
		}
	}
}

} // namespace

// The pieces of the song before a move or copy of the selection to dest (a position in the song before it, where the
// selection goes in), in the order they come in the song after it. The first one, from 0, is what stays put.
int32_t ArrangerView::makeTimePieces(bool copy, int32_t dest, TimePiece* pieces) {
	int32_t start = timeSelectionStart;
	int32_t end = timeSelectionEnd;
	int32_t length = end - start;
	if (copy) {
		pieces[0] = {0, dest, 0, false};
		pieces[1] = {start, end, dest, true};
		pieces[2] = {dest, kToTheEnd, dest + length, false};
		return 3;
	}
	if (dest < start) {
		pieces[0] = {0, dest, 0, false};
		pieces[1] = {start, end, dest, false};
		pieces[2] = {dest, start, dest + length, false};
		pieces[3] = {end, kToTheEnd, end, false};
	}
	else {
		pieces[0] = {0, start, 0, false};
		pieces[1] = {end, dest, start, false};
		pieces[2] = {start, end, dest - length, false};
		pieces[3] = {dest, kToTheEnd, dest, false};
	}
	return 4;
}

// Makes the copies the edit needs and the space it needs, before anything changes. Refuses (with a popup) if it can't.
bool ArrangerView::planBlockEdit(TimePiece const* pieces, int32_t numPieces, int32_t* maxPieces) {
	int32_t changedFrom = firstTouchedPos(pieces, numPieces);
	numTimeEditCopies = 0;
	*maxPieces = 0;

	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		int32_t first = firstInstanceEndingAfter(output, changedFrom);
		int32_t numInstances = output->clipInstances.getNumElements();
		int32_t numNew = 0;
		bool ok = true;
		for (int32_t i = first; i < numInstances && ok; i++) {
			ClipInstance* clipInstance = output->clipInstances.getElement(i);
			Clip* clip = clipInstance->clip;
			forEachPiece(clipInstance, pieces, numPieces, [&](int32_t k, int32_t, int32_t length, int32_t offset) {
				numNew++;
				if (ok && pieceNeedsCopy(clip, offset, pieces[k].duplicate)) {
					int32_t turn = (clip->loopLength > 0) ? offset % clip->loopLength : 0;
					ok = makeTurnedCopy(output, clip, turn, length, i, k);
				}
			});
		}
		if (!ok) {
			return false; // makeTurnedCopy() discarded the copies and said why
		}
		int32_t growth = numNew - (numInstances - first);
		if (growth > 0 && !output->clipInstances.ensureEnoughSpaceAllocated(growth)) {
			discardTimeEditCopies();
			display->displayError(Error::INSUFFICIENT_RAM);
			return false;
		}
		*maxPieces = std::max(*maxPieces, numNew);
	}
	return true;
}

// Puts the copy made for this piece of this instance in the song, as an undoable creation, and hands it over
Clip* ArrangerView::takeBlockCopy(Output* output, int32_t instanceIndex, int32_t pieceIndex, ActionRef action) {
	for (int32_t c = 0; c < numTimeEditCopies; c++) {
		TimeEditCopy& entry = timeEditCopies[c];
		if (entry.output != output || entry.instanceIndex != instanceIndex || entry.pieceIndex != pieceIndex
		    || entry.clip == nullptr) {
			continue;
		}
		Clip* copy = entry.clip;
		entry.clip = nullptr;
		(void)currentSong->arrangementOnlyClips.insertClipAtIndex(copy, 0); // Can't fail: space was made beforehand
		if (!action
		    || !action.recordClipExistenceChange(currentSong, &currentSong->arrangementOnlyClips, copy,
		                                         ExistenceChangeType::CREATE)) {
			action.lost();
		}
		return copy;
	}
	return nullptr;
}

// Replaces every instance the edit touches on this track with its pieces. The old ones go first (undo records keep
// them), then the pieces go in, so the instances never overlap and each undo record finds its instance by position.
// No clip is deleted: every white clip keeps its first piece.
void ArrangerView::applyBlockEdit(Output* output, TimePiece const* pieces, int32_t numPieces, InstancePiece* scratch,
                                  ActionRef action) {
	int32_t first = firstInstanceEndingAfter(output, firstTouchedPos(pieces, numPieces));
	int32_t numInstances = output->clipInstances.getNumElements();
	if (first >= numInstances) {
		return;
	}

	int32_t numNew = 0;
	for (int32_t i = first; i < numInstances; i++) {
		ClipInstance* clipInstance = output->clipInstances.getElement(i);
		Clip* clip = clipInstance->clip;
		forEachPiece(clipInstance, pieces, numPieces, [&](int32_t k, int32_t destPos, int32_t length, int32_t offset) {
			Clip* pieceClip = clip;
			if (pieceNeedsCopy(clip, offset, pieces[k].duplicate)) {
				Clip* copy = takeBlockCopy(output, i, k, action);
				pieceClip = (copy != nullptr) ? copy : clip;
			}
			scratch[numNew++] = {destPos, length, pieceClip};
		});
	}

	for (int32_t i = numInstances - 1; i >= first; i--) {
		if (action) {
			action.recordClipInstanceExistenceChange(output, output->clipInstances.getElement(i),
			                                         ExistenceChangeType::DELETE);
		}
	}
	output->clipInstances.deleteAtIndex(first, numInstances - first, false); // Keep the space for the pieces

	for (int32_t n = 0; n < numNew; n++) {
		insertClipInstancePiece(output, scratch[n].pos, scratch[n].length, scratch[n].clip, action);
	}
}

namespace {

// Writes (if out isn't null) and counts the nodes a song-level automated param has after the edit. Each moved piece
// starts with a node holding the value it had there, and a ramp running out of a piece ends just before the piece
// does, so every piece sounds as it did. A node at 0 pins what plays before the first node.
int32_t remapNodes(AutoParam* param, ModelStackWithAutoParam const* modelStack, ArrangerView::TimePiece const* pieces,
                   int32_t numPieces, ParamNode* out) {
	int32_t count = 0;
	auto emit = [&](int32_t pos, int32_t value, bool interpolated) {
		if (out != nullptr) {
			out[count].pos = pos;
			out[count].value = value;
			out[count].interpolated = interpolated;
		}
		count++;
	};
	ParamNodeVector* vector = param->nodes.get();
	int32_t numNodes = (vector != nullptr) ? vector->getNumElements() : 0;
	if (numNodes == 0) {
		return 0;
	}
	ParamNodeVector& nodes = *vector;

	if (pieces[0].srcEnd > 0 && nodes.getElement(0)->pos > 0) {
		emit(0, param->getValueAtPos(0, modelStack), false);
	}

	for (int32_t k = 0; k < numPieces; k++) {
		ArrangerView::TimePiece const& piece = pieces[k];
		if (piece.srcStart >= piece.srcEnd) {
			continue;
		}
		int32_t shift = piece.destStart - piece.srcStart;
		int32_t i = nodes.search(piece.srcStart, GREATER_OR_EQUAL);
		if (k > 0) {
			emit(piece.destStart, param->getValueAtPos(piece.srcStart, modelStack), false);
			if (i < numNodes && nodes.getElement(i)->pos == piece.srcStart) {
				i++;
			}
		}
		for (; i < numNodes; i++) {
			ParamNode* node = nodes.getElement(i);
			if (node->pos >= piece.srcEnd) {
				break;
			}
			emit(node->pos + shift, node->value, node->interpolated);
		}
		// A ramp into what follows this piece in the song before the edit ends where this piece ends
		if (piece.srcEnd != kToTheEnd && i < numNodes && nodes.getElement(i)->interpolated) {
			int32_t last = piece.srcEnd - 1;
			bool nodeThere = i > 0 && nodes.getElement(i - 1)->pos == last;
			if (last > piece.srcStart && !nodeThere) {
				emit(last + shift, param->getValueAtPos(last, modelStack), true);
			}
		}
	}
	return count;
}

} // namespace

// Moves song-level automation (tempo, song FX) along with the selection. Without apply, only checks there's memory
// for it (returning false if not) and reports the most nodes any param will have in *maxNodes.
bool ArrangerView::remapSongAutomation(TimePiece const* pieces, int32_t numPieces, ActionRef action, bool apply,
                                       ParamNode* scratch, int32_t* maxNodes) {
	ParamCollectionSummary* summary = currentSong->paramManager.getUnpatchedParamSetSummary();
	if (summary == nullptr || summary->paramCollection == nullptr) {
		return true;
	}
	UnpatchedParamSet* params = static_cast<UnpatchedParamSet*>(summary->paramCollection);
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithParamCollection* modelStackWithParams =
	    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory)->addParamCollection(params, summary);

	if (apply && action) {
		params->backUpAllAutomatedParamsToAction(action, modelStackWithParams);
	}

	for (int32_t p = 0; p < params->getNumParams(); p++) {
		AutoParam* param = &params->params[p];
		if (!param->isAutomated()) {
			continue;
		}
		ModelStackWithAutoParam* modelStack = modelStackWithParams->addAutoParam(p, param);
		int32_t numNodes = param->nodes.getNumElements();
		if (!apply) {
			int32_t numNew = remapNodes(param, modelStack, pieces, numPieces, nullptr);
			if (numNew > numNodes && !param->nodes.ensureEnoughSpaceAllocated(numNew - numNodes)) {
				return false;
			}
			*maxNodes = std::max(*maxNodes, numNew);
			continue;
		}
		int32_t numNew = remapNodes(param, modelStack, pieces, numPieces, scratch);
		if (numNew > numNodes) {
			if (param->nodes.insertAtIndex(numNodes, numNew - numNodes) != Error::NONE) {
				continue; // Space was made beforehand, so this shouldn't happen
			}
		}
		else if (numNew < numNodes) {
			param->nodes.deleteAtIndex(numNew, numNodes - numNew, false);
		}
		for (int32_t n = 0; n < numNew; n++) {
			if (ParamNode* node = param->nodes.getElement(n)) {
				*node = scratch[n];
			}
		}
	}
	return true;
}

// Moves (or copies) the selected time to padPos, before what is there now. Returns whether it was done.
bool ArrangerView::moveSelectedTime(int32_t padPos, bool copy) {
	if (arrangement.hasPlaybackActive() || playbackHandler.recording != RecordingMode::OFF) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
		showRefusal(display->haveOLED() ? "Stop playback first" : "STOP");
		return false;
	}

	int32_t start = timeSelectionStart;
	int32_t end = timeSelectionEnd;
	int32_t length = end - start;
	// The pad's left edge is where the selection goes in: before whatever is on that pad now. Moving it into itself
	// does nothing.
	int32_t dest = padPos;
	if (length <= 0 || (!copy && dest >= start && dest <= end)) {
		return false;
	}
	int32_t newStart = (copy || dest < start) ? dest : dest - length;

	int32_t songEnd = static_cast<int32_t>(getMaxLength());
	int64_t newEnd = std::max(songEnd, dest) + static_cast<int64_t>(copy ? length : 0);
	if (newEnd > kMaxSequenceLength) {
		showRefusal(display->haveOLED() ? "Song would be too long" : "LONG");
		return false;
	}

	TimePiece pieces[kMaxTimePieces];
	int32_t numPieces = makeTimePieces(copy, dest, pieces);

	// Everything that can fail happens before anything changes, so a refusal leaves the song and the undo history
	if (!remapParts(pieces, numPieces, false, nullptr)) {
		return false;
	}
	int32_t maxPieces = 0;
	if (!planBlockEdit(pieces, numPieces, &maxPieces)) {
		return false;
	}
	int32_t maxNodes = 0;
	void* instanceScratch = nullptr;
	void* nodeScratch = nullptr;
	bool ok = remapSongAutomation(pieces, numPieces, nullptr, false, nullptr, &maxNodes);
	if (ok && maxPieces > 0) {
		instanceScratch = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(InstancePiece) * maxPieces);
		ok = instanceScratch != nullptr;
	}
	if (ok && maxNodes > 0) {
		nodeScratch = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ParamNode) * maxNodes);
		ok = nodeScratch != nullptr;
	}
	if (!ok) {
		if (instanceScratch != nullptr) {
			delugeDealloc(instanceScratch);
		}
		discardTimeEditCopies();
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}

	ActionType actionType = ActionType::CLIP_INSTANCE_EDIT;
	ActionScope actionScope(actionType, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();

	// Nothing may keep pointing into the instance arrays we're about to change
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);

	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		applyBlockEdit(output, pieces, numPieces, static_cast<InstancePiece*>(instanceScratch), action);
	}
	discardTimeEditCopies(); // Only ones the edit didn't use, which shouldn't happen
	remapSongAutomation(pieces, numPieces, action, true, static_cast<ParamNode*>(nodeScratch), &maxNodes);
	remapParts(pieces, numPieces, true, action);

	if (instanceScratch != nullptr) {
		delugeDealloc(instanceScratch);
	}
	if (nodeScratch != nullptr) {
		delugeDealloc(nodeScratch);
	}

	// The selection goes with what was selected, and undo brings it back
	SelectionState after{true, newStart, newStart + length};
	recordSelectionForUndo(action, selectionState(), after);

	int32_t oldScroll = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	int32_t xZoom = static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]);
	auto nav = deluge::gui::arranger_viewport::computeScrollAfterBlockMove(
	    start, end, newStart, newStart + length, copy, oldScroll, xZoom, kMaxSequenceLength, kDisplayWidth);

	applySelectionState(after);
	flashTime(newStart, newStart + length);
	if (nav.changed) {
		scrollToPos(nav.scroll, nav.animate);
		action.updateAfterState();
	}
	actionLogger.closeAction(actionType);
	if (getCurrentUI() == this) {
		renderDisplay();
	}

	if (display->haveOLED()) {
		char srcRange[28];
		char dstRange[28];
		formatTimeRange(start, end, srcRange, sizeof(srcRange));
		formatTimeRange(newStart, newStart + length, dstRange, sizeof(dstRange));
		if (srcRange[0] == 'B') {
			srcRange[0] = 'b';
		}
		if (dstRange[0] == 'B') {
			dstRange[0] = 'b';
		}
		char buffer[80];
		snprintf(buffer, sizeof(buffer), "%s %s\nto %s", copy ? "Copied" : "Moved", srcRange, dstRange);
		display->displayPopup(buffer);
	}
	else {
		popupTimeEdit(copy ? "Copied to" : "Moved to", newStart, newStart + length);
	}
	return true;
}

// Play while holding a pad in the selection loops it (or stops looping it)
bool ArrangerView::timeSelectionPlayButton() {
	if (!timeSelectionActive || !timeSelectionGrab.held) {
		return false;
	}
	timeSelectionGrab.used = true;
	deluge::gui::combos::used(deluge::gui::combos::gesture::arranger::LoopTime);
	toggleSelectionLoop();
	return true;
}

void ArrangerView::toggleSelectionLoop() {
	if (arrangement.hasLoop()) {
		arrangement.clearLoop();
		display->displayPopup(display->haveOLED() ? "Loop off" : "LPOF");
		renderDisplay();
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		return;
	}
	if (playbackHandler.recording != RecordingMode::OFF || playbackHandler.isExternalClockActive()
	    || (playbackHandler.isPlaying() && currentPlaybackMode != &arrangement)) {
		showRefusal(display->haveOLED() ? "Can't loop now" : "CANT");
		return;
	}

	arrangement.setLoop(timeSelectionStart, timeSelectionEnd);
	if (!playbackHandler.isPlaying()) {
		playbackHandler.setupPlaybackUsingInternalClock(); // Starts in the loop
	}
	else {
		int32_t pos = arrangement.getLivePos();
		if (pos < timeSelectionStart || pos >= timeSelectionEnd) {
			playbackHandler.forceResetPlayPos(currentSong); // Restarts in the loop
		}
	}
	display->displayPopup(display->haveOLED() ? "Looping" : "LPON");
	renderDisplay();
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

// The selection (everything else dimmed), loop boundaries, off-screen direction beacon, a stretch just edited
// (lit up for a moment) and, while Shift is held, the column where Shift + <> adds or removes time
void ArrangerView::renderTimeSelection(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth]) {
	bool flashing = flashUntil != 0;
	bool hasUniqueAnchor = uniqueSliceAnchor.active;
	int32_t markerX = -1;
	if (shiftMarkerShown && !hasUniqueAnchor) {
		int32_t pos = shiftMarkerPos();
		for (int32_t x = 0; x < kDisplayWidth && markerX < 0; x++) {
			if (getPosFromSquare(x) <= pos && pos < getPosFromSquare(x + 1)) {
				markerX = x;
			}
		}
	}
	if (!timeSelectionActive && !flashing && markerX < 0 && !hasUniqueAnchor) {
		return;
	}

	bool looping = timeSelectionActive && arrangement.hasLoop();
	bool inTime[kDisplayWidth];
	bool isLoopEdge[kDisplayWidth];
	bool inFlash[kDisplayWidth];
	bool inUniqueAnchor[kDisplayWidth];
	bool anyInTime = false;
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		int32_t from = getPosFromSquare(x);
		int32_t to = getPosFromSquare(x + 1);
		inTime[x] = timeSelectionActive && from < timeSelectionEnd && to > timeSelectionStart;
		anyInTime = anyInTime || inTime[x];
		isLoopEdge[x] = looping && inTime[x]
		                && ((from <= timeSelectionStart && timeSelectionStart < to)
		                    || (from < timeSelectionEnd && timeSelectionEnd <= to));
		inFlash[x] = flashing && from < flashEnd && to > flashStart;
		inUniqueAnchor[x] = hasUniqueAnchor && from < uniqueSliceAnchor.anchorEnd && to > uniqueSliceAnchor.anchorStart;
	}

	// If the active selection is scrolled completely off screen, mark the edge towards it
	int32_t offScreenEdgeX = -1;
	if (timeSelectionActive && !anyInTime) {
		int32_t dir = selectionOffScreenDirection();
		if (dir < 0) {
			offScreenEdgeX = 0;
		}
		else if (dir > 0) {
			offScreenEdgeX = kDisplayWidth - 1;
		}
	}

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (!(whichRows & (1 << yDisplay))) {
			continue;
		}
		bool isAnchorRow = hasUniqueAnchor && outputsOnScreen[yDisplay] == uniqueSliceAnchor.output;
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			RGB& colour = image[yDisplay][x];
			bool empty = colour == deluge::gui::colours::black;
			if (isAnchorRow && inUniqueAnchor[x]) {
				colour = deluge::gui::colours::white;
			}
			else if (x == markerX) {
				colour = empty ? RGB::monochrome(160) : RGB::blend(colour, deluge::gui::colours::white, 32768);
			}
			else if (inFlash[x]) {
				if (flashKind == FlashKind::CUT) {
					colour = empty ? RGB{110, 45, 20} : RGB::blend(colour, RGB{255, 140, 80}, 28000);
				}
				else {
					colour = empty ? RGB::monochrome(90) : RGB::blend(colour, deluge::gui::colours::white, 24576);
				}
			}
			else if (inTime[x]) {
				if (looping) {
					if (empty) {
						colour = isLoopEdge[x] ? RGB{20, 64, 40} : RGB{10, 32, 22};
					}
					else if (isLoopEdge[x]) {
						colour = RGB::blend(colour, RGB{180, 255, 220}, 8192);
					}
				}
				else if (empty) {
					colour = RGB::monochrome(24); // So the empty part of the selection shows too
				}
			}
			else if (timeSelectionActive) {
				colour = colour.dim(2);
				if (x == offScreenEdgeX && (empty || yDisplay == 0 || yDisplay == kDisplayHeight - 1)) {
					RGB beacon = looping ? RGB{16, 52, 34} : RGB::monochrome(40);
					colour = empty ? beacon : RGB::blend(colour, beacon, 32768);
				}
			}
		}
	}
}

// "4 bars", "3 beats" or "96 ticks"
void ArrangerView::formatTimeLength(int32_t length, char* buffer, int32_t bufferSize) {
	int32_t barLength = currentSong->getBarLength();
	int32_t beatLength = barLength / 4;
	if (length % barLength == 0) {
		int32_t bars = length / barLength;
		snprintf(buffer, bufferSize, "%d bar%s", static_cast<int>(bars), bars == 1 ? "" : "s");
	}
	else if (beatLength > 0 && length % beatLength == 0) {
		int32_t beats = length / beatLength;
		snprintf(buffer, bufferSize, "%d beat%s", static_cast<int>(beats), beats == 1 ? "" : "s");
	}
	else {
		snprintf(buffer, bufferSize, "%d ticks", static_cast<int>(length));
	}
}

// "Bars 9-10" when the selection is whole bars, otherwise bar.beat or bar.beat.step, last unit included
void ArrangerView::formatTimeRange(int32_t start, int32_t end, char* buffer, int32_t bufferSize) {
	int32_t barLength = currentSong->getBarLength();
	int32_t beatLength = std::max(barLength / 4, 1_i32);
	int32_t stepLength = std::max(barLength / 16, 1_i32);

	if (start % barLength == 0 && end % barLength == 0) {
		int32_t first = start / barLength + 1;
		int32_t last = end / barLength;
		if (first == last) {
			snprintf(buffer, bufferSize, "Bar %d", static_cast<int>(first));
		}
		else {
			snprintf(buffer, bufferSize, "Bars %d-%d", static_cast<int>(first), static_cast<int>(last));
		}
		return;
	}

	bool beats = (start % beatLength == 0 && end % beatLength == 0);
	int32_t unit = beats ? beatLength : stepLength;
	int32_t lastStart = std::max(end - unit, start);
	auto at = [&](int32_t pos, char* out, int32_t outSize) {
		int32_t bar = pos / barLength + 1;
		int32_t beat = (pos % barLength) / beatLength + 1;
		if (beats) {
			snprintf(out, outSize, "%d.%d", static_cast<int>(bar), static_cast<int>(beat));
		}
		else {
			int32_t step = (pos % beatLength) / stepLength + 1;
			snprintf(out, outSize, "%d.%d.%d", static_cast<int>(bar), static_cast<int>(beat), static_cast<int>(step));
		}
	};
	char first[16];
	char last[16];
	at(start, first, sizeof(first));
	at(lastStart, last, sizeof(last));
	if (lastStart == start) {
		snprintf(buffer, bufferSize, "%s", first);
	}
	else {
		snprintf(buffer, bufferSize, "%s-%s", first, last);
	}
}

void ArrangerView::formatPosPoint(int32_t pos, char* buffer, int32_t bufferSize) {
	pos = std::max<int32_t>(pos, 0);
	int32_t barLength = std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
	int32_t beatLength = std::max<int32_t>(barLength / 4, 1);
	int32_t stepLength = std::max<int32_t>(barLength / 16, 1);
	int32_t bar = pos / barLength + 1;
	if (pos % barLength == 0) {
		snprintf(buffer, bufferSize, "bar %d", static_cast<int>(bar));
	}
	else if (pos % beatLength == 0) {
		int32_t beat = (pos % barLength) / beatLength + 1;
		snprintf(buffer, bufferSize, "%d.%d", static_cast<int>(bar), static_cast<int>(beat));
	}
	else {
		int32_t beat = (pos % barLength) / beatLength + 1;
		int32_t step = (pos % beatLength) / stepLength + 1;
		snprintf(buffer, bufferSize, "%d.%d.%d", static_cast<int>(bar), static_cast<int>(beat), static_cast<int>(step));
	}
}

void ArrangerView::formatVisibleRange(char* buffer, int32_t bufferSize) {
	int32_t start = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	int32_t end = start + static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]) * kDisplayWidth;
	formatTimeRange(start, end, buffer, bufferSize);
}

void ArrangerView::popupInstanceLength(ClipInstance const* clipInstance) {
	if (clipInstance == nullptr) {
		return;
	}
	char lenText[24];
	formatTimeLength(clipInstance->length, lenText, sizeof(lenText));
	if (display->haveOLED()) {
		char rangeText[24];
		formatTimeRange(clipInstance->pos, clipInstance->pos + clipInstance->length, rangeText, sizeof(rangeText));
		char buffer[56];
		snprintf(buffer, sizeof(buffer), "%s (%s)", lenText, rangeText);
		display->popupTextTemporary(buffer);
	}
	else {
		display->displayPopup(lenText);
	}
}

void ArrangerView::popupTimeSelection() {
	if (display->haveOLED()) {
		renderDisplay(); // The selection screen shows the range
		return;
	}
	char buffer[24];
	int32_t barLength = currentSong->getBarLength();
	if (timeSelectionStart % barLength == 0 && timeSelectionEnd % barLength == 0) {
		snprintf(buffer, sizeof(buffer), "%d-%d", static_cast<int>(timeSelectionStart / barLength + 1),
		         static_cast<int>(timeSelectionEnd / barLength));
	}
	else {
		formatTimeRange(timeSelectionStart, timeSelectionEnd, buffer, sizeof(buffer));
	}
	display->displayPopup(buffer);
}

int32_t ArrangerView::selectionOffScreenDirection() const {
	if (!timeSelectionActive) {
		return 0;
	}
	int32_t screenStart = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	int32_t screenEnd = screenStart + static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]) * kDisplayWidth;
	if (timeSelectionEnd <= screenStart) {
		return -1;
	}
	if (timeSelectionStart >= screenEnd) {
		return 1;
	}
	return 0;
}

bool ArrangerView::canMoveSelectionHere() const {
	if (!timeSelectionActive) {
		return false;
	}
	int32_t dest = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	return dest < timeSelectionStart || dest > timeSelectionEnd;
}

bool ArrangerView::canCopySelectionHere() const {
	if (!timeSelectionActive) {
		return false;
	}
	int32_t dest = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	return dest != timeSelectionStart;
}

bool ArrangerView::arrangementHasContent() const {
	if (currentSong->arrangerParts.size() > 0) {
		return true;
	}
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		if (output->clipInstances.getNumElements() > 0) {
			return true;
		}
	}
	return false;
}

void ArrangerView::renderLearnHintOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	deluge::hid::display::OLED::clearMainImage();

	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
	canvas.drawStringCentred("Arranger", yPos, kTextTitleSpacingX, kTextTitleSizeY);

	yPos += kTextTitleSizeY + 3;
	bool hasParts = currentSong->arrangerParts.size() > 0;
	bool hasVer = currentSong->arrangementVersion.exists();
	char const* lines[3] = {
	    "Pads: select time",
	    hasParts ? "Turn Sel: jump part" : "2 pads: select range",
	    hasVer ? "Song: switch A/B" : "Song: new version B",
	};
	for (char const* line : lines) {
		canvas.drawString(line, 0, yPos, kTextSpacingX, kTextSpacingY);
		yPos += kTextSpacingY;
	}

	deluge::hid::display::OLED::markChanged();
}

void ArrangerView::renderTimeSelectionOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	deluge::hid::display::OLED::clearMainImage();

	char range[48];
	if (char const* partName = selectedPartName()) {
		snprintf(range, sizeof(range), "%s", partName);
	}
	else {
		formatTimeRange(timeSelectionStart, timeSelectionEnd, range, sizeof(range));
	}
	if (arrangement.hasLoop()) {
		size_t used = strlen(range);
		snprintf(range + used, sizeof(range) - used, " loop");
	}
	int32_t offScreen = selectionOffScreenDirection();
	if (offScreen != 0) {
		size_t used = strlen(range);
		snprintf(range + used, sizeof(range) - used, offScreen < 0 ? " <-" : " ->");
	}
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
	if (canvas.getStringWidthInPixels(range, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(range, yPos, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawStringCentred(range, yPos + 1, kTextSpacingX, kTextSpacingY);
	}

	yPos += kTextTitleSizeY + 3;
	char hereLine[36] = "";
	if (offScreen != 0) {
		char viewRange[24];
		formatVisibleRange(viewRange, sizeof(viewRange));
		snprintf(hereLine, sizeof(hereLine), "Here: %s", viewRange);
	}
	char const* lines[4];
	if (currentUIMode == UI_MODE_MIDI_LEARN) {
		bool hasParts = currentSong->arrangerParts.size() > 0;
		bool hasVer = currentSong->arrangementVersion.exists();
		lines[0] = "Pads: adjust range";
		lines[1] = hasParts ? "Turn Sel: parts" : "Press Sel: name part";
		lines[2] = hasVer ? "Song: switch A/B" : "Song: new version B";
		lines[3] = nullptr;
	}
	else if (timeSelectionGrab.held) {
		lines[0] = "Pad: move it before";
		lines[1] = "Shift+pad: copy there";
		lines[2] = (offScreen != 0) ? hereLine : (arrangement.hasLoop() ? "Unloop: Play" : "Loop: Play");
		lines[3] = nullptr;
	}
	else if (offScreen != 0) {
		lines[0] = hereLine;
		lines[1] = "Select: move/jump";
		lines[2] = selectionIsNewest() ? "Back: deselect" : "Back: undo";
		lines[3] = nullptr;
	}
	else {
		// Three lines fit under the title: where the actions are, and the way out
		lines[0] = "Select: actions";
		lines[1] = "Hold pad: move/copy";
		lines[2] = selectionIsNewest() ? "Back: deselect" : "Back: undo";
		lines[3] = nullptr;
	}
	for (char const* line : lines) {
		if (line != nullptr) {
			canvas.drawString(line, 0, yPos, kTextSpacingX, kTextSpacingY);
			yPos += kTextSpacingY;
		}
	}

	deluge::hid::display::OLED::markChanged();
}

// ---- Making it clear what happens where ----

// Where Shift + <> adds or removes time: the selection's start, or without one the screen's left edge
int32_t ArrangerView::shiftMarkerPos() const {
	return timeSelectionActive ? timeSelectionStart : currentSong->xScroll[NAVIGATION_ARRANGEMENT];
}

// While Shift is held: where Shift + <> acts, and what it does
void ArrangerView::renderShiftMarkerOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	deluge::hid::display::OLED::clearMainImage();

	int32_t pos = shiftMarkerPos();
	int32_t screenStart = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
	int32_t screenEnd = screenStart + static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]) * kDisplayWidth;
	int32_t offScreen = (pos < screenStart) ? -1 : ((pos >= screenEnd) ? 1 : 0);

	char title[32];
	formatTimeRange(pos, pos + currentSong->xZoom[NAVIGATION_ARRANGEMENT], title, sizeof(title));
	char at[48];
	if (offScreen != 0) {
		snprintf(at, sizeof(at), "At %s (%s)", title, offScreen < 0 ? "<-" : "->");
	}
	else {
		snprintf(at, sizeof(at), "At %s", title);
	}
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
	if (canvas.getStringWidthInPixels(at, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(at, yPos, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawStringCentred(at, yPos + 1, kTextSpacingX, kTextSpacingY);
	}

	yPos += kTextTitleSizeY + 3;
	char const* line3 = "(the lit column)";
	if (offScreen != 0) {
		line3 = timeSelectionActive ? "Save: cut (off-scr)" : "(off-screen!)";
	}
	else if (timeSelectionActive) {
		line3 = "Save: cut selection";
	}
	char const* lines[3] = {"<> right: add column", "<> left: remove it", line3};
	for (char const* line : lines) {
		canvas.drawString(line, 0, yPos, kTextSpacingX, kTextSpacingY);
		yPos += kTextSpacingY;
	}
	deluge::hid::display::OLED::markChanged();
}

// While a Shift + pad unique-slice anchor is armed: show which pad is anchored and how to finish or cancel
void ArrangerView::renderUniqueSliceAnchorOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	deluge::hid::display::OLED::clearMainImage();

	char range[24];
	formatTimeRange(uniqueSliceAnchor.anchorStart, uniqueSliceAnchor.anchorEnd, range, sizeof(range));
	char title[48];
	if (uniqueSliceAnchor.output != nullptr && !uniqueSliceAnchor.output->name.isEmpty()) {
		snprintf(title, sizeof(title), "%s: %s", uniqueSliceAnchor.output->name.get(), range);
		if (canvas.getStringWidthInPixels(title, kTextTitleSizeY) > OLED_MAIN_WIDTH_PIXELS
		    && canvas.getStringWidthInPixels(title, kTextSpacingY) > OLED_MAIN_WIDTH_PIXELS) {
			snprintf(title, sizeof(title), "%s", range);
		}
	}
	else {
		snprintf(title, sizeof(title), "%s", range);
	}

	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
	if (canvas.getStringWidthInPixels(title, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(title, yPos, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawStringCentred(title, yPos + 1, kTextSpacingX, kTextSpacingY);
	}

	yPos += kTextTitleSizeY + 3;
	char const* lines[3] = {
	    "2nd/same pad: slice",
	    "Clip: edit pad alone",
	    "Shift up: whole clip",
	};
	for (char const* line : lines) {
		canvas.drawString(line, 0, yPos, kTextSpacingX, kTextSpacingY);
		yPos += kTextSpacingY;
	}
	deluge::hid::display::OLED::markChanged();
}

// From graphicsRoutine: shows and hides the Shift marker, and ends the flash of a stretch just edited
void ArrangerView::timeSelectionGraphicsRoutine() {
	if (uniqueSliceAnchor.active) {
		if (getCurrentUI() != this || currentUIMode != UI_MODE_NONE) {
			cancelPendingUniqueAnchor(false);
		}
		else if (!deluge::gui::combos::held(deluge::gui::combos::route::Shift)) {
			commitPendingUniqueAnchor();
		}
	}
	bool wantMarker = getCurrentUI() == this && currentUIMode == UI_MODE_NONE
	                  && deluge::gui::combos::held(deluge::gui::combos::route::ShiftMarker) && !timeSelectionGrab.held;
	if (wantMarker != shiftMarkerShown) {
		shiftMarkerShown = wantMarker;
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		renderDisplay();
	}
	if (flashUntil != 0 && static_cast<int32_t>(AudioEngine::audioSampleTimer - flashUntil) >= 0) {
		flashUntil = 0;
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
}

// Back with a selection just made ends it. Once something has been done since, Back undoes as always (and undo brings
// back the selection the edit started from). Returns whether it took the press.
bool ArrangerView::timeSelectionBackButton() {
	if (!selectionIsNewest() || currentUIMode != UI_MODE_NONE
	    || deluge::gui::combos::held(deluge::gui::combos::route::BackUndoesWithShift)
	    || deluge::gui::combos::held(deluge::gui::combos::route::BackUndoesWithX)) {
		return false;
	}
	clearTimeSelection();
	display->displayPopup(display->haveOLED() ? "Selection ended" : "DONE");
	return true;
}

// Select with a selection: the menu of what can be done with it (Song FX is there again once it's ended)
bool ArrangerView::timeSelectionSelectButton() {
	if (!timeSelectionActive || currentUIMode != UI_MODE_NONE || getCurrentUI() != this) {
		return false;
	}
	if (deluge::gui::context_menu::arrangerTimeMenu.setupAndCheckAvailability()) {
		display->setNextTransitionDirection(1);
		openUI(&deluge::gui::context_menu::arrangerTimeMenu);
	}
	return true;
}

bool ArrangerView::selectionIsLooping() const {
	return timeSelectionActive && arrangement.hasLoop();
}

// The selection's part name, or its bars
void ArrangerView::formatSelectionTitle(char* buffer, int32_t bufferSize) {
	if (char const* partName = selectedPartName()) {
		snprintf(buffer, bufferSize, "%s", partName);
	}
	else {
		formatTimeRange(timeSelectionStart, timeSelectionEnd, buffer, bufferSize);
	}
}

void ArrangerView::playFromSelection() {
	if (!timeSelectionActive) {
		return;
	}
	if (playbackHandler.recording != RecordingMode::OFF || playbackHandler.isExternalClockActive()) {
		showRefusal(display->haveOLED() ? "Can't play from here" : "CANT");
		return;
	}
	if (playbackHandler.isPlaying()) {
		playbackHandler.endPlayback();
	}
	playbackHandler.setupPlaybackUsingInternalClock();
}

void ArrangerView::jumpToTimeSelection() {
	if (!timeSelectionActive) {
		return;
	}
	scrollToPos(timeSelectionStart, true);
	renderDisplay();
}

void ArrangerView::jumpToArrangementStart() {
	if (currentSong->xScroll[NAVIGATION_ARRANGEMENT] == 0) {
		return;
	}
	scrollToPos(0, true);
	renderDisplay();
}

void ArrangerView::selectCurrentScreen() {
	int32_t start = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	int32_t end = start + static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]) * kDisplayWidth;
	if (end <= start) {
		return;
	}
	timeSelectionStart = start;
	timeSelectionEnd = end;
	timeSelectionActive = true;
	timeSelectionSong = currentSong;
	timeSelectionGesture.hasAnchor = false;
	if (arrangement.hasLoop()) {
		arrangement.setLoop(timeSelectionStart, timeSelectionEnd);
	}
	indicator_leds::setLedState(IndicatorLED::LEARN, true);
	markSelectionNewest();
	popupTimeSelection();
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

// An action picked from the Select menu (which has closed by now)
void ArrangerView::doSelectionAction(SelectionAction selectionAction) {
	switch (selectionAction) {
	case SelectionAction::SELECT_SCREEN:
		selectCurrentScreen();
		break;
	case SelectionAction::PLAY_FROM_HERE:
		playFromSelection();
		break;
	case SelectionAction::CUT:
		if (timeSelectionActive) {
			editSelectedTime(TimeEdit::CUT);
		}
		break;
	case SelectionAction::CLEAR:
		if (timeSelectionActive) {
			editSelectedTime(TimeEdit::CLEAR);
		}
		break;
	case SelectionAction::INSERT_GAP:
		if (timeSelectionActive) {
			editSelectedTime(TimeEdit::INSERT);
		}
		break;
	case SelectionAction::DUPLICATE:
		if (timeSelectionActive) {
			moveSelectedTime(timeSelectionEnd, true);
		}
		break;
	case SelectionAction::MAKE_UNIQUE:
		if (timeSelectionActive) {
			makeSelectionUnique();
		}
		break;
	case SelectionAction::LOOP:
		if (timeSelectionActive) {
			toggleSelectionLoop();
		}
		break;
	case SelectionAction::MOVE_HERE:
		if (timeSelectionActive && canMoveSelectionHere()) {
			moveSelectedTime(std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0), false);
		}
		break;
	case SelectionAction::COPY_HERE:
		if (timeSelectionActive && canCopySelectionHere()) {
			moveSelectedTime(std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0), true);
		}
		break;
	case SelectionAction::JUMP_TO_SELECTION:
		jumpToTimeSelection();
		break;
	case SelectionAction::NAME_PART:
		if (timeSelectionActive) {
			renameArrangerPartUI.start = timeSelectionStart;
			renameArrangerPartUI.end = timeSelectionEnd;
			openUI(&renameArrangerPartUI);
		}
		break;
	case SelectionAction::PARTS_LIST:
		if (deluge::gui::context_menu::arrangerPartsMenu.setupAndCheckAvailability()) {
			openUI(&deluge::gui::context_menu::arrangerPartsMenu);
		}
		break;
	case SelectionAction::JUMP_TO_START:
		jumpToArrangementStart();
		break;
	case SelectionAction::SWITCH_VERSION:
		switchVersion();
		break;
	case SelectionAction::DELETE_VERSION:
		deleteOtherVersion();
		break;
	case SelectionAction::CLEAR_ARRANGEMENT:
		requestClearArrangement();
		break;
	case SelectionAction::DESELECT:
		clearTimeSelection();
		display->displayPopup(display->haveOLED() ? "Selection ended" : "DONE");
		break;
	}
}

// Splits a single clip instance on one track at splitPos, creating a turned white copy for the second half when the
// split lands mid-loop or on an arrangement-only (white) clip so playback sounds identical.
bool ArrangerView::splitClipInstanceAt(Output* output, int32_t instancePos, int32_t splitPos) {
	if (arrangement.hasPlaybackActive() || playbackHandler.recording != RecordingMode::OFF) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
		showRefusal(display->haveOLED() ? "Stop playback first" : "STOP");
		return false;
	}
	if (output == nullptr) {
		return false;
	}
	int32_t i = output->clipInstances.search(instancePos, GREATER_OR_EQUAL);
	ClipInstance* clipInstance = output->clipInstances.getElement(i);
	if (clipInstance == nullptr || clipInstance->pos != instancePos) {
		return false;
	}
	int32_t instanceEnd = instancePos + clipInstance->length;
	if (splitPos <= instancePos || splitPos >= instanceEnd) {
		showRefusal(display->haveOLED() ? "Zoom in to split" : "ZOOM");
		return false;
	}
	Clip* clip = clipInstance->clip;
	if (clip != nullptr && clip->getCurrentlyRecordingLinearly()) {
		showRefusal(display->haveOLED() ? "Stop recording first" : "REC");
		return false;
	}
	if (!output->clipInstances.ensureEnoughSpaceAllocated(1)) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}

	int32_t firstLength = splitPos - instancePos;
	int32_t secondLength = instanceEnd - splitPos;
	numTimeEditCopies = 0;
	if (clip != nullptr) {
		int32_t turn = (clip->loopLength > 0) ? (firstLength % clip->loopLength) : 0;
		if (turn != 0 || clip->isArrangementOnlyClip()) {
			if (!makeTurnedCopy(output, clip, turn, secondLength, -1, -1)) {
				return false;
			}
		}
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);

	clipInstance->change(action, output, instancePos, firstLength, clip);
	Clip* secondClip = takeTimeEditCopy(output, action);
	insertClipInstancePiece(output, splitPos, secondLength, (secondClip != nullptr) ? secondClip : clip, action);
	discardTimeEditCopies();
	actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);

	display->displayPopup(display->haveOLED() ? "Clip split" : "SPLT");
	flashTime(splitPos, splitPos + static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]));
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	return true;
}

// Plans the white clone(s) needed to turn [rangeStart, rangeEnd) of output->clipInstances[instanceIndex] into an
// exact-length unique white clip, leaving any prefix and (when aligned to loopLength) suffix as the original section
// clip. Must be called before mutating clipInstances; discards copies and shows a refusal popup on failure.
bool ArrangerView::planInstanceSliceUnique(Output* output, int32_t instanceIndex, int32_t rangeStart, int32_t rangeEnd,
                                           int32_t* outExtraInstances) {
	*outExtraInstances = 0;
	ClipInstance* clipInstance = output->clipInstances.getElement(instanceIndex);
	if (clipInstance == nullptr || clipInstance->clip == nullptr) {
		return true;
	}
	Clip* clip = clipInstance->clip;
	deluge::arranger::UniqueSlicePlan plan = deluge::arranger::planUniqueSlice(
	    clipInstance->pos, clipInstance->length, clip->loopLength, clip->isArrangementOnlyClip(), rangeStart, rangeEnd);
	if (!plan.valid) {
		return true;
	}
	if (clip->getCurrentlyRecordingLinearly()) {
		discardTimeEditCopies();
		showRefusal(display->haveOLED() ? "Stop recording first" : "REC");
		return false;
	}

	if (!makeTurnedCopy(output, clip, plan.sliceTurn, plan.sliceLength, instanceIndex, 1, true)) {
		return false;
	}

	if (plan.suffixNeedsCopy) {
		if (!makeTurnedCopy(output, clip, plan.suffixTurn, plan.suffixLength, instanceIndex, 2, false)) {
			return false;
		}
	}
	*outExtraInstances = plan.extraInstances;
	return true;
}

// Applies a planned unique slice on output->clipInstances[instanceIndex]. Clip creations are recorded before instance
// mutations, and the existing instance is shrunk before new pieces are inserted, so forward, undo and redo never
// overlap or reference a deleted clip.
void ArrangerView::applyInstanceSliceUnique(Output* output, int32_t instanceIndex, int32_t rangeStart, int32_t rangeEnd,
                                            ActionRef action) {
	ClipInstance* clipInstance = output->clipInstances.getElement(instanceIndex);
	if (clipInstance == nullptr || clipInstance->clip == nullptr) {
		return;
	}
	int32_t pos = clipInstance->pos;
	int32_t end = pos + clipInstance->length;
	Clip* oldClip = clipInstance->clip;
	deluge::arranger::UniqueSlicePlan plan = deluge::arranger::planUniqueSlice(
	    pos, clipInstance->length, oldClip->loopLength, oldClip->isArrangementOnlyClip(), rangeStart, rangeEnd);
	if (!plan.valid) {
		return;
	}

	arrangement.rowEdited(output, pos, end, oldClip, nullptr);

	Clip* sliceClip = takeBlockCopy(output, instanceIndex, 1, action);
	if (sliceClip == nullptr) {
		return;
	}
	Clip* suffixClip = plan.hasSuffix ? takeBlockCopy(output, instanceIndex, 2, action) : nullptr;
	if (plan.hasSuffix && suffixClip == nullptr) {
		suffixClip = oldClip;
	}

	if (plan.hasPrefix) {
		clipInstance->change(action, output, pos, plan.prefixLength, oldClip);
		insertClipInstancePiece(output, plan.sliceStart, plan.sliceLength, sliceClip, action);
		if (plan.hasSuffix) {
			insertClipInstancePiece(output, plan.suffixPos, plan.suffixLength, suffixClip, action);
		}
	}
	else {
		clipInstance->change(action, output, pos, plan.sliceLength, sliceClip);
		if (plan.hasSuffix) {
			insertClipInstancePiece(output, plan.suffixPos, plan.suffixLength, suffixClip, action);
		}
	}

	if (arrangement.hasPlaybackActive()) {
		int32_t livePos = arrangement.getLivePos();
		if (livePos >= pos && livePos < end) {
			int32_t activeIdx = output->clipInstances.search(livePos + 1, LESS);
			ClipInstance* activeCi = output->clipInstances.getElement(activeIdx);
			if (activeCi != nullptr && activeCi->pos <= livePos && activeCi->pos + activeCi->length > livePos) {
				arrangement.rowEdited(output, activeCi->pos, activeCi->pos + activeCi->length, nullptr, activeCi);
			}
		}
	}
}

bool ArrangerView::makeClipInstanceRangeUnique(Output* output, int32_t instancePos, int32_t rangeStart,
                                               int32_t rangeEnd, int8_t yDisplay) {
	if (output == nullptr || currentSong == nullptr) {
		return false;
	}
	bool outputExists = false;
	for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
		if (o == output) {
			outputExists = true;
			break;
		}
	}
	if (!outputExists) {
		return false;
	}

	int32_t idx = output->clipInstances.search(instancePos, GREATER_OR_EQUAL);
	ClipInstance* clipInstance = output->clipInstances.getElement(idx);
	if (clipInstance == nullptr || clipInstance->pos != instancePos || clipInstance->clip == nullptr
	    || clipInstance->clip->isArrangementOnlyClip()) {
		return false;
	}

	int32_t pos = clipInstance->pos;
	int32_t end = pos + clipInstance->length;
	int32_t sliceStart = std::max(pos, rangeStart);
	int32_t sliceEnd = std::min(end, rangeEnd);
	if (sliceStart >= sliceEnd) {
		return false;
	}

	numTimeEditCopies = 0;
	int32_t extraInstances = 0;
	if (!planInstanceSliceUnique(output, idx, sliceStart, sliceEnd, &extraInstances)) {
		return false;
	}
	if (extraInstances > 0 && !output->clipInstances.ensureEnoughSpaceAllocated(extraInstances)) {
		discardTimeEditCopies();
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}

	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	if (!action) {
		actionLogger.resetHistory(UndoBarrier::LOW_MEMORY);
	}
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);

	applyInstanceSliceUnique(output, idx, sliceStart, sliceEnd, action);
	discardTimeEditCopies();
	actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);

	bool wholeClip = (sliceStart == pos && sliceEnd == end);
	if (display->haveOLED()) {
		if (wholeClip) {
			display->displayPopup("Made unique (white clip)");
		}
		else {
			char lenText[20];
			formatTimeLength(sliceEnd - sliceStart, lenText, sizeof(lenText));
			char buffer[48];
			snprintf(buffer, sizeof(buffer), "Made unique (%s)", lenText);
			display->displayPopup(buffer);
		}
	}
	else {
		display->displayPopup("UNIQ");
	}
	flashTime(sliceStart, sliceEnd);
	if (yDisplay >= 0 && yDisplay < kDisplayHeight) {
		uiNeedsRendering(this, 1u << yDisplay, 0);
	}
	else {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
	renderDisplay();
	return true;
}

bool ArrangerView::canMakeSelectionUnique() const {
	if (!timeSelectionActive || currentSong == nullptr) {
		return false;
	}
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		int32_t first = firstInstanceEndingAfter(output, timeSelectionStart);
		int32_t count = output->clipInstances.getNumElements();
		for (int32_t i = first; i < count; i++) {
			ClipInstance* ci = output->clipInstances.getElement(i);
			if (ci->pos >= timeSelectionEnd) {
				break;
			}
			if (ci->clip != nullptr && !ci->clip->isArrangementOnlyClip()
			    && !ci->clip->getCurrentlyRecordingLinearly()) {
				return true;
			}
		}
	}
	return false;
}

bool ArrangerView::makeSelectionUnique() {
	if (!timeSelectionActive || currentSong == nullptr) {
		return false;
	}

	numTimeEditCopies = 0;
	int32_t totalClips = 0;
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		int32_t first = firstInstanceEndingAfter(output, timeSelectionStart);
		int32_t count = output->clipInstances.getNumElements();
		int32_t trackExtra = 0;
		for (int32_t i = first; i < count; i++) {
			ClipInstance* ci = output->clipInstances.getElement(i);
			if (ci->pos >= timeSelectionEnd) {
				break;
			}
			if (ci->clip == nullptr || ci->clip->isArrangementOnlyClip()) {
				continue;
			}
			int32_t extra = 0;
			if (!planInstanceSliceUnique(output, i, timeSelectionStart, timeSelectionEnd, &extra)) {
				return false;
			}
			trackExtra += extra;
			totalClips++;
		}
		if (trackExtra > 0 && !output->clipInstances.ensureEnoughSpaceAllocated(trackExtra)) {
			discardTimeEditCopies();
			display->displayError(Error::INSUFFICIENT_RAM);
			return false;
		}
	}

	if (totalClips == 0) {
		showRefusal(display->haveOLED() ? "No section clips here" : "NONE");
		return false;
	}

	SelectionState before = selectionState();
	ActionScope actionScope(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	if (!action) {
		actionLogger.resetHistory(UndoBarrier::LOW_MEMORY);
	}
	lastInteractedClipInstance = nullptr;
	view.setActiveModControllableTimelineCounter(currentSong);

	// Walk backwards on each track so inserting pieces after index i never shifts earlier indices we still need
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		int32_t first = firstInstanceEndingAfter(output, timeSelectionStart);
		int32_t count = output->clipInstances.getNumElements();
		int32_t last = first;
		while (last < count && output->clipInstances.getElement(last)->pos < timeSelectionEnd) {
			last++;
		}
		for (int32_t i = last - 1; i >= first; i--) {
			ClipInstance* ci = output->clipInstances.getElement(i);
			if (ci->clip == nullptr || ci->clip->isArrangementOnlyClip()) {
				continue;
			}
			applyInstanceSliceUnique(output, i, timeSelectionStart, timeSelectionEnd, action);
		}
	}

	recordSelectionForUndo(action, before, before);
	discardTimeEditCopies();
	actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);

	if (display->haveOLED()) {
		char buffer[48];
		snprintf(buffer, sizeof(buffer), "Made unique (%d clip%s)", static_cast<int>(totalClips),
		         totalClips == 1 ? "" : "s");
		display->displayPopup(buffer);
	}
	else {
		display->displayPopup("UNIQ");
	}
	flashTime(timeSelectionStart, timeSelectionEnd);
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	renderDisplay();
	return true;
}
