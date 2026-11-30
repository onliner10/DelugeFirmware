/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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
#include "gui/colour/rgb.h"
#include "gui/menu_item/reverb/model.h"
#include "io/midi/learned_midi.h"
#include "model/action/action_ref.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/global_effectable/global_effectable_for_song.h"
#include "model/instrument/instrument.h"
#include "model/note/note_locks.h"
#include "model/output.h"
#include "model/scale/musical_key.h"
#include "model/scale/note_set.h"
#include "model/scale/preset_scales.h"
#include "model/scale/scale_change.h"
#include "model/scale/scale_mapper.h"
#include "model/song/arrangement_version.h"
#include "model/song/arranger_parts.h"
#include "model/song/section_id.h"
#include "model/sync.h"
#include "model/timeline_counter.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "storage/flash_storage.h"
#include "util/container/array/ordered_resizeable_array_with_multi_word_key.h"
#include "util/d_string.h"
#include "util/maybe.h"

class MidiCommand;
class Clip;
class AudioClip;
class Instrument;
class InstrumentClip;
class Synth;
class ParamManagerForTimeline;
class Instrument;
class ParamManagerForTimeline;
class Drum;
class SoundInstrument;
class SoundDrum;
class Action;
class ArrangementRow;
class BackedUpParamManager;
class ArpeggiatorSettings;
class Kit;
class MIDIInstrument;
class NoteRow;
class Output;
class AudioOutput;
class ModelStack;
class ModelStackWithTimelineCounter;

namespace deluge::accidentals {
enum class AccidentalHandling;
}
class SoundInstrument;
class MIDIInstrument;
class NonAudioInstrument;
class CVInstrument;
class MelodicInstrument;

// Downcasts Maybe::as<U>() may do (song.cpp)
template <>
struct util::KindOf<InstrumentClip, Clip> {
	static bool is(Clip const& clip);
};
template <>
struct util::KindOf<AudioClip, Clip> {
	static bool is(Clip const& clip);
};
template <>
struct util::KindOf<Kit, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<Instrument, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<MelodicInstrument, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<SoundInstrument, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<MIDIInstrument, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<NonAudioInstrument, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<CVInstrument, Output> {
	static bool is(Output const& output);
};
template <>
struct util::KindOf<AudioOutput, Output> {
	static bool is(Output const& output);
};

/// The current song's current clip and what it plays through, each of which may not be there: in arranger or song
/// view with no clip open, after the clip is deleted, or when the clip is the other type. Test before use; see
/// util::Maybe. Where a clip must exist (a clip view's own code), use the view's clip() or Song::requireX() instead.
/// scripts/check_current_clip_access.py keeps the old raw-pointer getCurrentX() out of the directories already moved
/// onto these. Do not call in static/global constructors, song won't exist yet.
Maybe<Clip> currentClip();
Maybe<InstrumentClip> currentInstrumentClip();
Maybe<AudioClip> currentAudioClip();
Maybe<Output> currentOutput();
Maybe<Kit> currentKit();
Maybe<Instrument> currentInstrument();
/// The current clip's output type, OutputType::NONE if there's no current clip
OutputType currentOutputType();

// Old raw-pointer forms: null when there's nothing, and nothing makes the caller check. Not allowed in migrated code
Clip* getCurrentClip();
InstrumentClip* getCurrentInstrumentClip();
AudioClip* getCurrentAudioClip();
Output* getCurrentOutput();
Kit* getCurrentKit();
Instrument* getCurrentInstrument();

class Section {
public:
	LearnedMIDI launchMIDICommand;
	int16_t num_repetitions = 0;
	// Index into defaultClipSectionColours, so the colour can travel with the section when it's moved
	uint8_t colour_index = 0;

	// Resolve this section's colour independently of its current position in the song.
	[[nodiscard]] RGB getColour() const;
};

struct BackedUpParamManager {
	ModControllableAudio* modControllable;
	Clip* clip;
	ParamManager paramManager;
};

#define MAX_NOTES_CHORD_MEM 10

enum SessionMacroKind : int8_t {
	NO_MACRO = 0,
	CLIP_LAUNCH,
	OUTPUT_CYCLE,
	SECTION,
	NUM_KINDS,
};

/// What Song::retireOutput() does with an output
enum class OutputFate : uint8_t {
	/// Deleted
	DELETE,
	/// Hibernated if the user edited it (an instrument other than CV), so its settings come back if it's chosen again;
	/// otherwise deleted
	DELETE_OR_HIBERNATE,
	/// As DELETE_OR_HIBERNATE, but only if no clip in the song has it (it may be the active clip's output, about to
	/// change); otherwise it stays
	DELETE_OR_HIBERNATE_IF_NO_CLIPS,
};

/// How Song::replaceOutput() replaces an output
enum class OutputReplacement : uint8_t {
	/// The new instrument takes over the old one's clips (and their instances), keeping their rows (preset change)
	MOVE_CLIPS,
	/// As MOVE_CLIPS, but kit rows which only have a MIDI input aren't kept
	MOVE_CLIPS_DROPPING_MIDI_ONLY_ROWS,
	/// Only its place in the list of outputs and its arrangement instances move; it has no clips
	MOVE_INSTANCES_ONLY,
};

struct SessionMacro {
	SessionMacroKind kind{NO_MACRO};
	Clip* clip{nullptr};
	Output* output{nullptr};
	uint8_t section{0};
};

class Song final : public TimelineCounter {
public:
	Song();
	~Song() override;

	/// Parameter-lock sets for every Note in this Song's clips (Note::lockSet indexes into this). See note_locks.h.
	deluge::note_locks::Pool noteLocks;

	bool mayDoubleTempo();
	bool ensureAtLeastOneSessionClip();
	void transposeAllScaleModeClips(int32_t interval);
	void transposeAllScaleModeClips(int32_t offset, bool chromatic);
	bool anyScaleModeClips();
	/// Flattens or sharpens one degree of the scale in all scale mode clips. Accidentals keep their pitch.
	void changeMusicalMode(uint8_t yVisualWithinOctave, int8_t change);
	/// Rotates the scale's intervals by a number of scale steps (see the definition). pendingTranspose is a uniform
	/// shift in semitones which the caller is still to apply to every row and to the key's root afterwards (in-key
	/// transposition moves the root to the new mode's), so that accidentals are marked for the key as it will be then.
	void rotateMusicalMode(int8_t change, int32_t pendingTranspose = 0);
	/// Changes the musical mode of all scale mode clips. pendingTranspose is as for rotateMusicalMode(). If this
	/// moves notes between NoteRows or merges rows, the undo history is invalidated.
	void replaceMusicalMode(const ScaleChange& changes, bool affectMIDITranspose,
	                        deluge::accidentals::AccidentalHandling accidentalHandling, int32_t pendingTranspose = 0);
	int32_t getYVisualFromYNote(int32_t yNote, bool inKeyMode);
	int32_t getYVisualFromYNote(int32_t yNote, bool inKeyMode, const MusicalKey& key);
	int32_t incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, bool inKey) const;
	static int32_t incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, const MusicalKey& key);
	static int32_t incrementYNoteNoKey(int32_t yNote, int32_t increment, bool inOctave, const MusicalKey& key);
	int32_t getYNoteFromYVisual(int32_t yVisual, bool inKeyMode);
	int32_t getYNoteFromYVisual(int32_t yVisual, bool inKeyMode, const MusicalKey& key);
	bool mayMoveModeNote(int16_t yVisualWithinOctave, int8_t newOffset);
	ParamManagerForTimeline* findParamManagerForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip = nullptr);
	void setupPatchingForAllParamManagersForDrum(SoundDrum* drum);
	void setupPatchingForAllParamManagersForInstrument(SoundInstrument* sound);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForInstrument(MIDICable& cable,
	                                                                                      SoundInstrument* instrument);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForDrum(MIDICable& cable, SoundDrum* drum,
	                                                                                Kit* kit);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForEverything(MIDICable& cable);
	void getCurrentRootNoteAndScaleName(StringBuf& buffer);
	void displayCurrentRootNoteAndScaleName();

	// Scale-related methods

	/// Changes to next applicable scale.
	Scale cycleThroughScales();
	/// Returns current scale
	Scale getCurrentScale();
	/// Changes to requested scale, will return the scale if successfull, or NO_SCALE if change
	/// could not be completed.
	Scale setScale(Scale newScale);
	/// Changes scale to the requested notes. Returns true if successful. If the notes are not a preset
	/// scale, defines the scale as the new user scale.
	bool setScaleNotes(NoteSet newScale);
	/// Learns a user scale from notes in scale mode clips.
	void learnScaleFromCurrentNotes();
	/// Returns true if the song has a user scale.
	bool hasUserScale();
	/// Sets root note of key. If the previous scale no longer fits, changes to a new implied scale, which
	/// can result in a new user scale being set. Accidentals don't count for that: see anchorsInScaleModeClips().
	void setRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor = nullptr);
	/// Sets root note of key for a clip which is being put into scale mode. The clip takes on the key: its notes
	/// outside it become accidentals, and the scale is kept whenever the notes counted fit it (even a user scale), so
	/// that entering scale mode doesn't change the scale. The clip's scroll is left to the caller.
	void setRootNoteForClipEnteringScaleMode(int32_t newRootNote, InstrumentClip* clip);
	/// Returns a NoteSet with every pitch in use in scale mode clips, accidentals included, as intervals above the
	/// root.
	NoteSet notesInScaleModeClips();
	/// Returns a NoteSet with the in-key notes in use in scale mode clips, as intervals above the root: each note
	/// counts as its lineage anchor under lineageKey (see model/scale/accidentals.h), so an accidental counts as the
	/// in-key note it hangs off and not as itself. clipToSkip, if given, isn't counted at all.
	NoteSet anchorsInScaleModeClips(const MusicalKey& lineageKey, InstrumentClip* clipToSkip = nullptr);

	void setTempoFromNumSamples(double newTempoSamples, bool shouldLogAction);
	void setupDefault();
	void setBPM(float tempoBPM, bool shouldLogAction);
	void setTempoFromParams(int32_t magnitude, int8_t whichValue, bool shouldLogAction);
	void deleteSoundsWhichWontSound();
	void writeTemplateSong(const char* templateSong);

	// Lifetime of the song's Clips and Outputs (see model/lifetime.h). These are the only ways one leaves the song
	// for good, and each tells everything that keeps a raw pointer to it.

	/// Deletes clip, which the caller has already taken out of sessionClips or arrangementOnlyClips (and whose
	/// instances it removed). outputIfUnused: what happens to its output if no other clip of the song has it then.
	void retireClip(Clip& clip, InstrumentRemoval outputIfUnused);
	/// Deletes or hibernates output, which is in the song's list of outputs, or (fate DELETE or DELETE_OR_HIBERNATE)
	/// in no list at all (made or loaded, but never added). Free its voices first.
	void retireOutput(Output& output, OutputFate fate);
	/// newOutput, in no list, takes oldOutput's place in the song; oldOutput is then deleted or hibernated
	/// (OutputFate::DELETE_OR_HIBERNATE). Free oldOutput's voices first.
	void replaceOutput(Output& oldOutput, Output& newOutput, OutputReplacement how = OutputReplacement::MOVE_CLIPS);
	/// replaceOutput() with an output that's never been in the song
	void replaceOutput(Output& oldOutput, lifetime::Unattached<Output> newOutput,
	                   OutputReplacement how = OutputReplacement::MOVE_CLIPS) {
		replaceOutput(oldOutput, *newOutput.release(), how);
	}

	/// Passkey for the undo history's existence consequences, which take clips and outputs out of the song (and put
	/// them back) without deleting them
	class UndoAccess {
		UndoAccess() = default;
		friend class ConsequenceClipExistence;
		friend class ConsequenceOutputExistence;
		friend class ConsequenceClipMoveToSession;
	};
	/// Before the undo history takes clip out of the song (it stays allocated)
	void clipLeaving(Clip& clip, UndoAccess /*key*/) { clipLeaving(clip); }
	/// Before the undo history takes output out of the list of outputs (it stays allocated)
	void outputLeaving(Output& output, UndoAccess /*key*/) { outputLeaving(output); }
	int32_t removeOutputFromMainList(Output* output, UndoAccess /*key*/) { return removeOutputFromMainList(output); }
	void removeSessionClipLowLevel(Clip* clip, int32_t clipIndex, UndoAccess /*key*/) {
		removeSessionClipLowLevel(clip, clipIndex);
	}
	/// Deletes a clip only the undo history had (it left the song through clipLeaving() above)
	void deleteClipKeptByUndo(Clip* clip, UndoAccess /*key*/) {
		deleteBackedUpParamManagersForClip(clip);
		lifetime::destroy(clip, lifetime::LifetimeKey{});
	}

	int32_t getMaxMIDIChannelSuffix(int32_t channel);
	void addOutput(Output* output, bool atStart = true);
	/// Adds an output that's never been in the song, which the song owns from then on
	Output* addOutput(lifetime::Unattached<Output> output, bool atStart = true) {
		Output* added = output.release();
		addOutput(added, atStart);
		return added;
	}
	void markAllInstrumentsAsEdited();
	Instrument* getInstrumentFromPresetSlot(OutputType outputType, int32_t presetNumber, int32_t presetSubSlotNumber,
	                                        char const* name, char const* dirPath, bool searchHibernatingToo = true,
	                                        bool searchNonHibernating = true);
	AudioOutput* getAudioOutputFromName(std::string_view name);
	void setupPatchingForAllParamManagers();
	void stopAllMIDIAndGateNotesPlaying();
	void stopAllAuditioning();
	Instrument* getNonAudioInstrumentToSwitchTo(OutputType newOutputType, Availability availabilityRequirement,
	                                            int16_t newSlot, int8_t newSubSlot, bool* instrumentWasAlreadyInSong);
	void changeSwingInterval(int32_t newValue);
	int32_t convertSyncLevelFromFileValueToInternalValue(int32_t fileValue);
	int32_t convertSyncLevelFromInternalValueToFileValue(int32_t internalValue);
	String getSongFullPath();
	Error setSongFullPath(const char* fullPath);
	int32_t getInputTickMagnitude() const { return insideWorldTickMagnitude + insideWorldTickMagnitudeOffsetFromBPM; }

	GlobalEffectableForSong globalEffectable;

	ClipArray sessionClips;
	ClipArray arrangementOnlyClips;
	ArrangerParts arrangerParts;           // Named stretches of the arrangement
	ArrangementVersion arrangementVersion; // The other of arrangements A and B, if there are two

	Output* firstOutput;
	Instrument*
	    firstHibernatingInstrument; // All Instruments have inValidState set to false when they're added to this list

	OrderedResizeableArrayWithMultiWordKey backedUpParamManagers;

	uint32_t xZoom[2];  // Set default zoom at max zoom-out;
	int32_t xScroll[2]; // Leave this as signed
	int32_t xScrollForReturnToSongView;
	int32_t xZoomForReturnToSongView;
	bool tripletsOn;
	uint32_t tripletsLevel; // The number of ticks in one of the three triplets

	uint64_t timePerTimerTickBig;
	int32_t divideByTimePerTimerTick;

	// How many orders of magnitude faster internal ticks are going than input ticks. Used in combination with
	// inputTickScale, which is usually 1, but is different if there's an inputTickScaleClip. So, e.g. if
	// insideWorldTickMagnitude is 1, this means the inside world is spinning twice as fast as the external world, so
	// MIDI sync coming in representing an 8th-note would be interpreted internally as a quarter-note (because two
	// internal 8th-notes would have happened, twice as fast, making a quarter-note)
	int32_t insideWorldTickMagnitude;

	// Sometimes, we'll do weird stuff to insideWorldTickMagnitude for sync-scaling, which would make BPM values look
	// weird. So, we keep insideWorldTickMagnitudeOffsetFromBPM
	int32_t insideWorldTickMagnitudeOffsetFromBPM;

	int8_t swingAmount;
	uint8_t swingInterval;

	util::IndexedArray<Section, SectionId> sections;

	MusicalKey key;
	std::bitset<NUM_PRESET_SCALES> disabledPresetScales;

	String name;

	bool affectEntire;

	SessionLayoutType sessionLayout = FlashStorage::defaultSessionLayout;
	int32_t songGridScrollX = 0;
	int32_t songGridScrollY = 0;
	int32_t songViewYScroll;
	int32_t arrangementYScroll;

	uint8_t sectionToReturnToAfterSongEnd;

	bool wasLastInArrangementEditor;
	int32_t lastClipInstanceEnteredStartPos; // -1 means we are not "inside" an arrangement. While we're in the
	                                         // ArrangementEditor, it's 0

	bool arrangerAutoScrollModeActive;

	MIDIInstrument* hibernatingMIDIInstrument;

	bool outputClipInstanceListIsCurrentlyInvalid; // Set to true during scenarios like replaceInstrument(), to warn
	                                               // other functions not to look at Output::clipInstances

	bool paramsInAutomationMode;

	bool inClipMinderViewOnLoad; // Temp variable only valid while loading Song
	/// Whether this Song's sample zones may be left unloaded until needed (see
	/// SoundInstrument::loadAudioFilesLazily()). Not for files from before V2.1, whose zone markers in milliseconds can
	/// only be converted while loading the Song.
	bool samplesMayLoadLazily = false;
	bool songFolderChecked = false; ///< Whether loadAllSamples() has checked for the Song's own sample folder yet

	int32_t unautomatedParamValues[deluge::modulation::params::kMaxNumUnpatchedParams];

	String dirPath;

	util::IndexedArray<SessionMacro, SessionMacroId> sessionMacros{};
	/// Song-level default overlay guide (Follow Track or Pin Clip); melodic tracks inherit it unless overridden or off.
	deluge::overlay::OverlayTarget overlayGuide{};

#if DELUGE_CHECK_INVARIANTS
	/// Checks that the song's raw pointers to Clips and Outputs (and the UI's, for the current song) all point at
	/// things in it, freezing with an error if not. Debug and emulator builds only: call where the song should be whole
	/// again (not from the audio routine), with where for the log
	void checkInvariants(char const* where);
#else
	void checkInvariants(char const* /*where*/) {}
#endif

	bool getAnyClipsSoloing() const;
	Clip* getCurrentClip();
	/// This song's current clip, if it has one
	Maybe<Clip> currentClip() { return Maybe<Clip>(currentClip_); }
	void setCurrentClip(Clip* clip) { currentClip_ = clip; }

	// The current clip (and what it plays through) where it must be there, e.g. in a clip view's own code: freezes
	// with an error if it isn't, or is the wrong type. Elsewhere use the nullable ::currentClip() and friends
	Clip& requireClip();
	InstrumentClip& requireInstrumentClip();
	AudioClip& requireAudioClip();
	Output& requireOutput();
	Kit& requireKit();
	Instrument& requireInstrument();
	uint32_t getInputTickScale();
	Clip* getSyncScalingClip();
	void setInputTickScaleClip(Clip* clip);
	inline bool isFillModeActive() { return fillModeActive; }
	void changeFillMode(bool on);
	void loadNextSong();
	void setClipLength(Clip* clip, uint32_t newLength, ActionRef action, bool mayReSyncClip = true);
	void doubleClipLength(InstrumentClip* clip, ActionRef action = nullptr);
	Clip* getClipWithOutput(Output* output, bool mustBeActive = false, Clip* excludeClip = nullptr);
	Error readFromFile(Deserializer& reader);
	void writeToFile();
	void loadAllSamples(bool mayActuallyReadFiles = true);
	void renderAudio(std::span<StereoSample> outputBuffer, int32_t* reverbBuffer, int32_t sideChainHitPending);
	Clip* syncScalingClip;
	void setTimePerTimerTick(uint64_t newTimeBig, bool shouldLogAction = false);
	bool hasAnySwing();
	void resyncLFOs(bool reset_state = false);
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Sound* sound);
	bool areAllClipsInSectionPlaying(int32_t section);
	void turnSoloingIntoJustPlaying(bool getRidOfArmingToo = true);
	void reassessWhetherAnyClipsSoloing();
	float getTimePerTimerTickFloat();
	uint32_t getTimePerTimerTickRounded();
	int32_t getNumOutputs();
	Clip* getNextSessionClipWithOutput(int32_t offset, Output* output, Clip* prevClip);
	bool anyClipsSoloing;

	ParamManager* getBackedUpParamManagerForExactClip(ModControllableAudio* modControllable, Clip* clip,
	                                                  ParamManager* stealInto = nullptr);
	ParamManager* getBackedUpParamManagerPreferablyWithClip(ModControllableAudio* modControllable, Clip* clip,
	                                                        ParamManager* stealInto = nullptr);
	void backUpParamManager(ModControllableAudio* modControllable, Clip* clip, ParamManagerForTimeline* paramManager,
	                        bool shouldStealExpressionParamsToo = false);
	void removeInstrumentFromHibernationList(Instrument* instrument);
	bool doesOutputHaveActiveClipInSession(Output* output);
	bool doesNonAudioSlotHaveActiveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot = -1);
	bool doesNonAudioSlotHaveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot);
	bool doesOutputHaveAnyClips(Output* output);
	void deleteBackedUpParamManagersForClip(Clip* clip);
	void deleteBackedUpParamManagersForModControllable(ModControllableAudio* modControllable);
	void deleteHibernatingInstrumentWithSlot(OutputType outputType, char const* name);
	void deleteHibernatingInstrumentsWithoutParams();
	void loadCrucialSamplesOnly();
	Clip* getSessionClipWithOutput(Output* output, int32_t requireSection = -1, Clip* excludeClip = nullptr,
	                               int32_t* clipIndex = nullptr, bool excludePendingOverdubs = false);
	void restoreClipStatesBeforeArrangementPlay();
	int32_t getLowestSectionWithNoSessionClipForOutput(Output* output);
	void assertActiveness(ModelStackWithTimelineCounter* modelStack, int32_t endInstanceAtTime = -1);
	[[nodiscard]] bool isClipActive(Clip const* clip) const;
	void sendAllMIDIPGMs();
	void sortOutWhichClipsAreActiveWithoutSendingPGMs(ModelStack* modelStack, int32_t playbackWillStartInArrangerAtPos);
	void deactivateAnyArrangementOnlyClips();
	Clip* getLongestClip(bool includePlayDisabled, bool includeArrangementOnly);
	void clearPlayWindows(); // Ends every Clip's loop view, putting them back in sync with the song
	Clip* getLongestActiveClipWithMultipleOrFactorLength(int32_t targetLength, bool revertToAnyActiveClipIfNone = true,
	                                                     Clip* excludeClip = nullptr);
	int32_t getOutputIndex(Output* output);
	void setHibernatingMIDIInstrument(MIDIInstrument* newInstrument);
	void deleteHibernatingMIDIInstrument();
	MIDIInstrument* grabHibernatingMIDIInstrument(int32_t newSlot, int32_t newSubSlot);
	NoteRow* findNoteRowForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip = nullptr);

	bool anyOutputsSoloingInArrangement;
	bool getAnyOutputsSoloingInArrangement();
	void reassessWhetherAnyOutputsSoloingInArrangement();
	bool isOutputActiveInArrangement(Output* output);
	Output* getOutputFromIndex(int32_t index);
	void ensureAllInstrumentsHaveAClipOrBackedUpParamManager(char const* errorMessageNormal,
	                                                         char const* errorMessageHibernating);
	Error placeFirstInstancesOfActiveClips(int32_t pos);
	void endInstancesOfActiveClips(int32_t pos, bool detachClipsToo = false);
	void clearArrangementBeyondPos(int32_t pos, ActionRef action);
	void deletingClipInstanceForClip(Output* output, Clip* clip, ActionRef action, bool shouldPickNewActiveClip);
	bool arrangementHasAnyClipInstances();
	void resumeClipsClonedForArrangementRecording();
	void setParamsInAutomationMode(bool newState);
	bool shouldOldOutputBeReplaced(Clip* clip, Availability* availabilityRequirement = nullptr);
	Output* navigateThroughPresetsForInstrument(Output* output, int32_t offset, Clip* displayClip = nullptr);
	void instrumentSwapped(Instrument* newInstrument);
	Instrument* changeOutputType(Instrument* oldInstrument, OutputType newOutputType);
	AudioOutput* getFirstAudioOutput();
	AudioOutput* createNewAudioOutput(Output* replaceOutput = nullptr);
	/// buffer must have at least 5 characters on 7seg, or 30 for OLED
	void getNoteLengthName(StringBuf& buffer, uint32_t noteLength, char const* notesString = "-notes",
	                       bool clarifyPerColumn = false) const;
	void removeSessionClip(Clip* clip, int32_t clipIndex, bool forceClipsAboveToMoveVertically = false);
	bool deletePendingOverdubs(Output* onlyWithOutput = nullptr, int32_t* originalClipIndex = nullptr,
	                           bool createConsequencesForOtherLinearlyRecordingClips = false);
	Clip* getPendingOverdubWithOutput(Output* output);
	Clip* getClipWithOutputAboutToBeginLinearRecording(Output* output);
	Clip* createPendingNextOverdubBelowClip(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature);
	bool hasAnyPendingNextOverdubs();
	Output* getNextAudioOutput(int32_t offset, Output* oldOutput, Availability availabilityRequirement);
	void clearRecordingFromReferencesTo(Output* output);
	void retargetRecordingFromReferences(Output* oldOutput, Output* newOutput);
	void cullAudioClipVoice();
	int32_t getYScrollSongViewWithoutPendingOverdubs();
	void swapClips(Clip* newClip, Clip* oldClip, int32_t clipIndex);
	Clip* replaceInstrumentClipWithAudioClip(Clip* oldClip, int32_t clipIndex);
	void setDefaultVelocityForAllInstruments(uint8_t newDefaultVelocity);
	void midiCableBendRangeUpdatedViaMessage(ModelStack* modelStack, MIDICable& cable, int32_t channelOrZone,
	                                         int32_t whichBendRange, int32_t bendSemitones);
	Error addInstrumentsToFileItems(OutputType outputType);

	uint32_t getQuarterNoteLength();
	uint32_t getBarLength();
	uint32_t getSixteenthNoteLength();
	ModelStackWithThreeMainThings* setupModelStackWithSongAsTimelineCounter(void* memory);
	ModelStackWithTimelineCounter* setupModelStackWithCurrentClip(void* memory);
	ModelStackWithThreeMainThings* addToModelStack(ModelStack* modelStack);
	/// Gets a modelstack with the song-global unpatched param paramID.
	/// used in performance view and in automation arranger view
	ModelStackWithAutoParam* getModelStackWithParam(ModelStackWithThreeMainThings* modelStack, int32_t paramID);

	// TimelineCounter implementation
	[[nodiscard]] int32_t getLastProcessedPos() const override;
	[[nodiscard]] uint32_t getLivePos() const override;
	[[nodiscard]] int32_t getLoopLength() const override;
	[[nodiscard]] bool isPlayingAutomationNow() const override;
	[[nodiscard]] bool backtrackingCouldLoopBackToEnd() const override;
	[[nodiscard]] int32_t getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const override;
	void getActiveModControllable(ModelStackWithTimelineCounter* modelStack) override;
	void expectEvent() override;
	TimelineCounter* getTimelineCounterToRecordTo() override;

	// Reverb params to be stored here between loading and song being made the active one
	dsp::Reverb::Model model;
	float reverbRoomSize;
	float reverbHPF;
	float reverbLPF;
	float reverbDamp;
	float reverbWidth;
	int32_t reverbPan;
	int32_t reverbSidechainVolume;
	int32_t reverbSidechainShape;
	int32_t reverbSidechainAttack;
	int32_t reverbSidechainRelease;
	SyncLevel reverbSidechainSync;
	uint8_t reverbGateThreshold; ///< 0 = off (dsp/reverb/gate.h)
	uint8_t reverbGateHold;
	uint8_t reverbGateRelease;

	// START ~ new Automation Arranger View Variables
	int32_t lastSelectedParamID; // last selected Parameter to be edited in Automation Arranger View
	deluge::modulation::params::Kind
	    lastSelectedParamKind; // 0 = patched, 1 = unpatched, 2 = global effectable, 3 = none
	int32_t lastSelectedParamShortcutX;
	int32_t lastSelectedParamShortcutY;
	int32_t lastSelectedParamArrayPosition;
	// END ~ new Automation Arranger View Variables

	// Song level transpose control (encoder actions)
	void commandTranspose(int32_t interval);
	int32_t masterTransposeInterval = 0;
	void transpose(int32_t interval);
	void adjustMasterTransposeInterval(int32_t interval);
	void displayMasterTransposeInterval();

	// MIDI controlled song transpose
	bool hasBeenTransposed = 0;
	int16_t transposeOffset = 0;

	int32_t countAudioVoices() const;

	// Chord memory
	uint8_t chordMemNoteCount[kDisplayHeight] = {0};
	uint8_t chordMem[kDisplayHeight][MAX_NOTES_CHORD_MEM] = {0};

	// Tempo automation
	void clearTempoAutomation();
	void updateBPMFromAutomation();

	float calculateBPM() {
		float timePerTimerTick = getTimePerTimerTickFloat();
		return calculateBPM(timePerTimerTick);
	}
	float calculateBPM(float timePerTimerTick) {

		if (insideWorldTickMagnitude > 0) {
			timePerTimerTick *= ((uint32_t)1 << (insideWorldTickMagnitude));
		}
		float tempoBPM = (float)110250 / timePerTimerTick;
		if (insideWorldTickMagnitude < 0) {
			tempoBPM *= ((uint32_t)1 << (-insideWorldTickMagnitude));
		}
		return tempoBPM;
	}

	int8_t defaultAudioClipOverdubOutputCloning = -1; // -1 means no default set

	// Threshold
	void changeThresholdRecordingMode(int8_t offset);
	void displayThresholdRecordingMode();
	ThresholdRecordingMode thresholdRecordingMode;

private:
	void changeRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor,
	                    InstrumentClip* clipEnteringScaleMode);
	ScaleMapper scaleMapper;
	NoteSet userScaleNotes;
	bool fillModeActive;
	Clip* currentClip_ = nullptr;

	// Lifetime hooks: everything in the song that keeps a raw pointer to a Clip or Output is told here, and the UI
	// through lifetime::notifyUi(). Each only forgets pointers to what's going, so being told twice does no harm.
	/// Before clip leaves the song: deleted, or kept only by the undo history
	void clipLeaving(Clip& clip);
	/// Before output leaves the list of outputs: deleted, hibernated, or kept only by the undo history. Its instances
	/// go from the other arrangement version, with the white clips of it only that one had.
	void outputLeaving(Output& output);
	/// After newOutput took oldOutput's place in the list of outputs, with its clips (replaceInstrument(),
	/// replaceOutputLowLevel()). oldOutput is deleted or hibernated next.
	void outputReplaced(Output& oldOutput, Output& newOutput);
	/// Forgets every pointer to output, which isn't in the list of outputs (any more), before it's deleted or
	/// hibernated. Part of outputLeaving().
	void forgetOutputReferences(Output& output);

	// The low-level steps of retireClip(), retireOutput() and replaceOutput()
	void deleteClipObject(Clip* clip, bool songBeingDestroyedToo, InstrumentRemoval instrumentRemovalInstruction);
	void deleteOutputThatIsInMainList(Output* output, bool stopAnyAuditioningFirst = true);
	void deleteOrHibernateOutput(Output* output);
	void deleteOrHibernateOutputIfNoClips(Output* output);
	void deleteOrAddToHibernationListOutput(Output* output);
	void moveInstrumentToHibernationList(Instrument* instrument);
	void deleteOutput(Output* output);
	void replaceInstrument(Instrument* oldInstrument, Instrument* newInstrument, bool keepNoteRowsWithMIDIInput);
	void replaceOutputLowLevel(Output* newOutput, Output* oldOutput);
	int32_t removeOutputFromMainList(Output* output, bool stopAnyAuditioningFirst = true);
	void removeSessionClipLowLevel(Clip* clip, int32_t clipIndex);
	[[nodiscard]] bool isInMainList(Output const& output) const;

	void inputTickScalePotentiallyJustChanged(uint32_t oldScale);
	Error readClipsFromFile(Deserializer& reader, ClipArray* clipArray);
	void addInstrumentToHibernationList(Instrument* instrument);
	void deleteAllBackedUpParamManagers(bool shouldAlsoEmptyVector = true);
	void deleteAllBackedUpParamManagersWithClips();
	void deleteAllOutputs(Output** prevPointer);
	void setupClipIndexesForSaving();
	void setBPMInner(float tempoBPM, bool shouldLogAction);
	void clearTempoAutomation(float tempoBPM);
	int32_t intBPM{0};
};

extern Song* currentSong;
extern Song* preLoadedSong;
// preLoadedSong is published while it is still being built (code that runs during loading looks at it), so a swap to it
// must also wait for this, which the loader sets once the Song is complete. Cleared by doSongSwap().
extern bool preLoadedSongIsComplete;
