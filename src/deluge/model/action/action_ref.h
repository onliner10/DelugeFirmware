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

// The undo API that code outside the ActionLogger uses: an ActionScope for each edit that records undo steps, and
// ActionRef to pass the Action it holds down to whatever records into it. Nothing outside the logger holds an Action*:
//
//   ActionScope scope(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
//   noteRow->clearArea(..., scope.ref(), ...);
//
// - While any ActionScope is open, ActionLogger::resetHistory() only invalidates the history, and deletes it when the
//   outermost scope closes, so no Action is ever freed under code that is recording into it.
// - Out of RAM to record something is handled in one place, ActionRef::lost(): the history is invalidated (the edit
//   goes ahead unrecorded, so nothing older can be undone onto it any more) and the ref stops recording.

#pragma once

#include "definitions_cxx.hpp"
#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

class Action;
class ActionLogger;
class ActionScope;
class AudioClip;
class Clip;
class ClipArray;
class ClipInstance;
class Consequence;
class InstrumentClip;
class ModelStackWithAutoParam;
class Note;
class NoteVector;
class Output;
class ParamCollection;
class Song;
enum class ActionType;

enum class ActionAddition {
	NOT_ALLOWED,
	ALLOWED,
	ALLOWED_ONLY_IF_NO_TIME_PASSED,
};

/// What wiped the undo history last, so that undo can say why it can't go back any further
enum class UndoBarrier : uint8_t {
	NONE,
	PRESET,
	INSTRUMENT,
	SCALE,
	KIT_ROWS,
	TRANSPOSE,
	NEW_CLIP,
	DELETE_CLIP,
	REARRANGE,
	MENU,
	SAMPLE,
	LOW_MEMORY,
};

/// Names one Action for as long as the program runs (never reused, unlike its address). 0 is no Action.
using ActionId = uint32_t;

/// Passkey for ActionRef::rawForConsequence(): grep for it to find every place that holds a raw Action*
struct ConsequenceTag {
	explicit ConsequenceTag() = default;
};

/// Where to record an edit's undo steps: an Action held by an open ActionScope, or none (the edit isn't recorded,
/// e.g. while recording the arrangement or when reverting). Doesn't own the Action, and is only good while the scope
/// it came from is open: pass it down, never keep it.
///
/// Every record*() does nothing without an Action. Out of RAM to record a change, it calls lost() - so a caller never
/// has to handle that itself, except with the try*() versions, which are for an edit that hasn't changed anything yet
/// and will abort.
class ActionRef {
public:
	ActionRef() = default;
	ActionRef(std::nullptr_t) {} // NOLINT(google-explicit-constructor): lets "no Action" be written nullptr
	static ActionRef none() { return {}; }

	/// Whether there's an Action to record into (and it's still worth recording into)
	explicit operator bool() const { return live(); }

	// --- Recording. All do nothing without an Action ---

	void recordParamChange(ModelStackWithAutoParam const* modelStack, bool stealData = false);
	void recordParamChangeDefinitely(ModelStackWithAutoParam const* modelStack, bool stealData);
	/// The edit goes ahead whether or not this could be recorded
	void recordNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector, bool stealData,
	                           bool moveToFrontIfAlreadySnapshotted = false);
	void recordNoteArrayChangeDefinitely(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
	                                     bool stealData);
	/// For an edit that hasn't changed anything yet: on an error, nothing was recorded and the caller must not make
	/// the change (so the history stays valid). NONE without an Action.
	[[nodiscard]] Error tryRecordNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
	                                             bool stealData);
	[[nodiscard]] Error tryRecordNoteArrayChangeDefinitely(InstrumentClip* clip, int32_t noteRowId,
	                                                       NoteVector* noteVector, bool stealData);
	void recordNoteExistenceChange(InstrumentClip* clip, int32_t noteRowId, Note* note, ExistenceChangeType type);
	void recordClipInstanceExistenceChange(Output* output, ClipInstance* clipInstance, ExistenceChangeType type);
	void recordClipLengthChange(Clip* clip, int32_t oldLength);
	/// Returns whether it was recorded. For DELETE, recording it is what takes the Clip out of the song
	bool recordClipExistenceChange(Song* song, ClipArray* clipArray, Clip* clip, ExistenceChangeType type);
	void recordAudioClipSampleChange(AudioClip* clip);

	/// Makes a Consequence of type C and adds it. Returns it, or nullptr without an Action or out of RAM (lost())
	template <class C, class... Args>
	C* addNew(Args&&... args) {
		void* memory = allocateConsequence(sizeof(C));
		if (memory == nullptr) {
			return nullptr;
		}
		C* consequence = new (memory) C(std::forward<Args>(args)...);
		adopt(consequence);
		return consequence;
	}

	/// Adds a Consequence made beforehand (in memory from allocLowSpeed()), for an edit that only goes ahead if it can
	/// be recorded. Takes it over: without an Action, it is deleted and this returns false
	bool add(Consequence* consequence);

	// --- Reading and small updates of the Action itself ---

	[[nodiscard]] bool containsParamChange(ParamCollection* paramCollection, int32_t paramId) const;
	[[nodiscard]] bool containsNoteArrayChange(InstrumentClip* clip, int32_t noteRowId,
	                                           bool moveToFrontIfFound = false) const;
	/// The newest Consequence, for an edit that extends the one it made last time; nullptr without an Action
	[[nodiscard]] Consequence* newestConsequence() const;
	[[nodiscard]] ActionId id() const;
	[[nodiscard]] Clip* currentClip() const;
	void setOffset(int8_t offset);
	void setPosToClearArrangementFrom(int32_t pos);
	/// The Action's "after" clip-view scroll (and zoom) become what the song has now
	void setClipScrollAfterFromSong(bool zoomToo = false);
	void updateYScrollClipViewAfter(InstrumentClip* clip = nullptr);
	/// The Action's "after" navigation state becomes the song's current one
	void updateAfterState();
	/// The arranger scroll and zoom from when the Action was made
	[[nodiscard]] bool arrangerViewChangedSinceCreated() const;
	/// Stops undo putting back each clip's view state (for an edit that changes the number of clips)
	void dropClipStates();

	/// The one out-of-RAM policy, for an edit that goes ahead without its undo record: nothing older can be undone onto
	/// it any more, so the history is invalidated (not freed: scopes may hold Actions), and this ref stops recording.
	/// The record*() calls do this themselves; call it when the edit ran out of RAM before it got that far.
	void lost();

	/// Escape hatch: the raw Action, for the few places that build their own Consequences on it. Each use is counted
	/// by scripts/check_undo_api.py. nullptr without an Action
	[[nodiscard]] Action* rawForConsequence(ConsequenceTag) const;

private:
	friend class ActionScope;
	friend class ActionLogger;
	friend class Action;
	explicit ActionRef(Action* action) : action_(action) {}

	[[nodiscard]] bool live() const;
	void* allocateConsequence(size_t size);
	void adopt(Consequence* consequence);

	Action* action_ = nullptr;
};

/// Holds the Action an edit records its undo steps into, for as long as the edit runs. While any scope is open,
/// resetting the undo history is deferred until the outermost one closes.
class [[nodiscard]] ActionScope {
public:
	/// Gets an Action to record into: the newest one if `addition` allows and it fits, or a new one. Holds none if
	/// undo can't record now (not on a root view, recording the arrangement, out of RAM)
	explicit ActionScope(ActionType type, ActionAddition addition = ActionAddition::NOT_ALLOWED);
	/// Holds the newest Action, without making a new one, if it is of `type` and still open for additions. Unlike the
	/// constructor this doesn't clear the redo history or update the Action's "after" state
	static ActionScope continueNewest(ActionType type);
	/// Holds the newest Action if it is the one `id` names and still open for additions
	static ActionScope resume(ActionId id);
	/// A scope holding no Action
	static ActionScope empty();

	ActionScope(ActionScope&& other) noexcept;
	ActionScope& operator=(ActionScope&& other) noexcept;
	ActionScope(ActionScope const&) = delete;
	ActionScope& operator=(ActionScope const&) = delete;
	~ActionScope();

	[[nodiscard]] ActionRef ref() const { return ActionRef(action_); }
	explicit operator bool() const { return static_cast<bool>(ref()); }
	/// Ends the scope now, rather than at the end of the block
	void close();

private:
	struct Opened {};
	explicit ActionScope(Opened);

	Action* action_ = nullptr;
	bool open_ = false;
};
