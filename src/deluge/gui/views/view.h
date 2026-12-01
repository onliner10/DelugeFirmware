/*
 * Copyright Â© 2014-2023 Synthstrom Audible Limited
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
#include "gui/colour/colour.h"
#include "gui/combos/input.h"
#include "hid/button.h"
#include "model/model_stack.h"
#include "modulation/params/param.h"
#include "processing/audio_output.h"
#include "util/maybe.h"
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

class InstrumentClip;
class NoteRow;
class UI;
class ModControllable;
class ParamManagerForTimeline;
class RootUI;
class ParamManagerForTimeline;
class MelodicInstrument;
class Drum;
class Instrument;
class TimelineCounter;
class Clip;
class Output;
class AudioClip;
class ModelStackWithThreeMainThings;
class ParamManagerForTimeline;
class LearnedMIDI;
class Kit;

// A view is where the user can interact with the pads - song view, Clip view, automation view and keyboard view.
// (Is that still a good description? This class is a bit of a mishmash of poorly organised code, sorry.)

/// Assorted utilities for manging the user interface.
namespace deluge::gui::combos {
struct Shortcut;
}
struct ViewShortcuts;

class View {
	friend struct ViewShortcuts;

public:
	/// Sum type for the item currently held during MIDI Learn. Each active alternative holds only the pointers
	/// valid for that target, preventing mismatched kind/pointer combinations and stale pointers after release.
	struct MidiLearnNone {};
	struct MidiLearnPlayButton {
		LearnedMIDI* command;
	};
	struct MidiLearnRecordButton {
		LearnedMIDI* command;
	};
	struct MidiLearnTapTempoButton {
		LearnedMIDI* command;
	};
	struct MidiLearnSection {
		LearnedMIDI* command;
	};
	struct MidiLearnClipMute {
		LearnedMIDI* command;
	};
	struct MidiLearnNoteRowMute {
		LearnedMIDI* command;
	};
	struct MidiLearnInstrumentInput {
		Instrument* instrument;
	};
	struct MidiLearnDrumInput {
		Drum* drum;
		Kit* kit;
	};
	using MidiLearnTarget = std::variant<MidiLearnNone, MidiLearnPlayButton, MidiLearnRecordButton,
	                                     MidiLearnTapTempoButton, MidiLearnSection, MidiLearnClipMute,
	                                     MidiLearnNoteRowMute, MidiLearnInstrumentInput, MidiLearnDrumInput>;

	View();
	void focusRegained();
	ActionResult handleButton(deluge::gui::combos::ButtonInput const& in);
	/// No SYNTH, KIT, MIDI or CV held (nor KEYBOARD in performance view): SAVE and LOAD combos with those are their own
	static bool noTypeButtonHeld();
	/// Shift + button combos that work in every view
	static std::span<const deluge::gui::combos::Shortcut> shortcuts();
	void setTimeBaseScaleLedState();
	void setLedStates();

	void clipStatusMidiLearnPadPressed(bool on, Clip* whichLoopable);
	void noteRowMuteMidiLearnPadPressed(bool on, NoteRow* whichNoteRow);
	void endMidiLearnPressSession(MidiLearnTarget newTarget = MidiLearnNone{});
	void clearMidiLearnTarget() { midiLearnTarget_ = MidiLearnNone{}; }
	[[nodiscard]] bool isLearningSection(LearnedMIDI const* command) const {
		auto const* s = std::get_if<MidiLearnSection>(&midiLearnTarget_);
		return s != nullptr && s->command == command;
	}
	[[nodiscard]] bool isLearningClipMute(LearnedMIDI const* command) const {
		auto const* c = std::get_if<MidiLearnClipMute>(&midiLearnTarget_);
		return c != nullptr && c->command == command;
	}
	[[nodiscard]] bool isLearningNoteRowMute(LearnedMIDI const* command) const {
		auto const* n = std::get_if<MidiLearnNoteRowMute>(&midiLearnTarget_);
		return n != nullptr && n->command == command;
	}
	[[nodiscard]] bool isLearningInstrumentInput() const {
		return std::holds_alternative<MidiLearnInstrumentInput>(midiLearnTarget_);
	}
	[[nodiscard]] bool isLearningInstrumentInput(Output const* output) const;
	[[nodiscard]] bool isLearningDrumInput(Drum const* drum) const {
		auto const* d = std::get_if<MidiLearnDrumInput>(&midiLearnTarget_);
		return d != nullptr && d->drum == drum;
	}
	[[nodiscard]] bool isLearningKit(Output const* output) const;
	[[nodiscard]] Maybe<Instrument> midiLearnInstrument() const {
		if (auto const* i = std::get_if<MidiLearnInstrumentInput>(&midiLearnTarget_)) {
			return Maybe<Instrument>{i->instrument};
		}
		return {};
	}
	[[nodiscard]] Maybe<Kit> midiLearnKit() const {
		if (auto const* d = std::get_if<MidiLearnDrumInput>(&midiLearnTarget_)) {
			return Maybe<Kit>{d->kit};
		}
		return {};
	}
	void noteOnReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t note, int32_t velocity);
	void pcReceivedForMIDILearn(MIDICable& cable, int32_t channel, int32_t pc) {}
	void ccReceivedForMIDILearn(MIDICable& cable, int32_t channel, int32_t cc, int32_t value);
	void drumMidiLearnPadPressed(bool on, Drum* drum, Kit* kit);
	void instrumentMidiLearnPadPressed(bool on, Instrument* instrument);
	void sectionMidiLearnPadPressed(bool on, uint8_t section);
	void midiLearnFlash();
	void setModLedStates();
	/// The active ModControllable's selected mod button, or nullopt if nothing is active or it has no mod-button modes.
	std::optional<uint8_t> getModKnobMode();
	void modEncoderAction(int32_t whichModEncoder, int32_t offset);
	void modEncoderButtonAction(uint8_t whichModEncoder, bool on);
	void modButtonAction(uint8_t whichButton, bool on);
	void setKnobIndicatorLevels();
	void setKnobIndicatorLevel(uint8_t whichModEncoder);
	int32_t convertPatchCableKnobPosToIndicatorLevel(int32_t knobPos);
	/// Forgets the active ModControllable if it belongs to this Clip, which is about to be deleted - the knobs and mod
	/// buttons would otherwise act on freed memory (E410 / E411)
	void forgetActiveModControllableOfClip(Clip* clip);
	/// Re-derives the active ModControllable and ParamManager from the active Clip, the way they were chosen
	void refreshActiveModControllable();
	void setActiveModControllableTimelineCounter(TimelineCounter* playPositionCounter,
	                                             bool shouldSendMidiFeedback = true);
	void setActiveModControllableWithoutTimelineCounter(ModControllable* modControllable, ParamManager* paramManager);
	void cycleThroughReverbPresets();
	char const* getReverbPresetDisplayName(int32_t preset);
	int32_t getCurrentReverbPreset();
	void setModRegion(uint32_t pos = 0xFFFFFFFF, uint32_t length = 0, int32_t noteRowId = 0);
	// Called for every automated parameter value change during playback, from the audio routine. It only
	// records a change to a parameter which may be on display; the UI routine then starts the display and
	// MIDI feedback timers (see handleParamAutomationNotice()), so no GUI code runs on the audio path.
	void notifyParamAutomationOccurred(ParamManager* paramManager, bool updateModLevels = true) {
		uint8_t mod_levels = updateModLevels ? kParamNoticeModLevels : 0;
		if (paramManager == activeModControllableModelStack.paramManager) {
			paramAutomationNotice_ |= kParamNoticeActive | mod_levels;
		}
		else if (paramManager == soundEditorParamManager_) {
			paramAutomationNotice_ |= kParamNoticeSoundEditor | mod_levels;
		}
	}
	// From the UI routine.
	void handleParamAutomationNotice() {
		if (paramAutomationNotice_ != 0) {
			startParamAutomationTimers();
		}
	}
	// The sound editor's parameter manager, which notifyParamAutomationOccurred() compares against.
	void setSoundEditorParamManager(ParamManager* paramManager) { soundEditorParamManager_ = paramManager; }
	void displayAutomation();
	void displayOutputName(Output* output, bool doBlink = true, Clip* clip = nullptr);
	/// The name an output is shown by on OLED: its own name if it has one, else for MIDI its channel ("1", "1A"), MPE
	/// zone ("Lower" / "Upper") or "Transpose", for CV its channel ("1", "1 and 2"), for audio its mode ("Audio
	/// Looper"), else `fallback`. `buffer` needs 12 chars.
	char const* getOutputDisplayName(Output* output, char* buffer, char const* fallback);
	void instrumentChanged(ModelStackWithTimelineCounter* modelStack, Instrument* newInstrument);
	void navigateThroughPresetsForInstrumentClip(int32_t offset, ModelStackWithTimelineCounter* modelStack,
	                                             bool doBlink = false);
	void navigateThroughAudioOutputsForAudioClip(int32_t offset, AudioClip* clip, bool doBlink = false);
	bool changeOutputType(OutputType newOutputType, ModelStackWithTimelineCounter* modelStack, bool doBlink = false);
	void drawOutputNameFromDetails(OutputType outputType, int32_t slot, int32_t subSlot, char const* name,
	                               bool isNameEmpty, bool editedByUser, bool doBlink, Clip* clip = nullptr);
	void startMIDILearn();
	void endMIDILearn();
	[[nodiscard]] RGB getClipMuteSquareColour(Clip* clip, RGB thisColour, bool allowMIDIFlash = true);
	ActionResult clipStatusPadAction(Clip* clip, bool on, int32_t yDisplayIfInSessionView = -1);
	void flashPlayEnable();
	void flashPlayDisable();
	void flashPlayRoutine();

	void activateMacro(uint32_t y);
	Clip* findNextClipForOutput(Output* output);
	bool renderMacros(int32_t column, uint32_t y, int32_t selectedMacro, RGB image[][kDisplayWidth + kSideBarWidth],
	                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);

	// MIDI learn stuff
	bool deleteMidiCommandOnRelease;
	bool midiLearnFlashOn;
	bool shouldSaveSettingsAfterMidiLearn;

	ModelStackWithThreeMainThings activeModControllableModelStack;
	uint8_t dummy[MODEL_STACK_MAX_SIZE - sizeof(ModelStackWithThreeMainThings)];

	bool pendingParamAutomationUpdatesModLevels;

private:
	MidiLearnTarget midiLearnTarget_{MidiLearnNone{}};
	static constexpr uint8_t kParamNoticeActive = 1;
	static constexpr uint8_t kParamNoticeSoundEditor = 2;
	static constexpr uint8_t kParamNoticeModLevels = 4;
	// Set by notifyParamAutomationOccurred() and taken by the UI routine.
	uint8_t paramAutomationNotice_ = 0;
	ParamManager* soundEditorParamManager_ = nullptr;
	void startParamAutomationTimers();

public:
	bool clipArmFlashOn;
	bool blinkOn;

	uint32_t timeSaveButtonPressed;

	int32_t modNoteRowId;
	uint32_t modPos;
	// 0 if not currently editing a region / step / holding a note. If you're gonna refer to this, you absolutely have
	// to first check that the TimelineCounter you're thinking of setting some automation on
	// == activeModControllableTimelineCounter
	uint32_t modLength;

	int32_t calculateKnobPosForDisplay(deluge::modulation::params::Kind kind, int32_t paramID, int32_t knobPos);
	/// What a knob turn on held note pads is doing to the param, shown in the value popup
	enum class HeldPadEdit : uint8_t {
		NONE,
		NOTE_LOCK,  // Locking it on the held notes
		AUTOMATING, // It can't be locked, so step-automating it over the held notes
	};
	void displayModEncoderValuePopup(deluge::modulation::params::Kind kind, int32_t paramID, int32_t newKnobPos,
	                                 PatchSource source1 = PatchSource::NONE, PatchSource source2 = PatchSource::NONE,
	                                 HeldPadEdit heldPadEdit = HeldPadEdit::NONE);
	void flushPendingModEncoderValuePopup();
	void potentiallyMakeItHarderToTurnKnob(int32_t whichModEncoder, ModelStackWithAutoParam* modelStackWithParam,
	                                       int32_t newKnobPos);
	void sendMidiFollowFeedback(ModelStackWithAutoParam* modelStackWithParam = nullptr, int32_t knobPos = kNoSelection,
	                            bool isAutomation = false);

	// vu meter rendering
	bool displayVUMeter;
	bool potentiallyRenderVUMeter(RGB image[][kDisplayWidth + kSideBarWidth]);

	void getParameterNameFromModEncoder(int32_t whichModEncoder, char* parameterName);

	bool isClipContext();

	int32_t calculateKnobPosForModEncoderTurn(deluge::modulation::params::Kind kind, int32_t knobPos, int32_t offset);

private:
	void pretendModKnobsUntouchedForAWhile();
	void instrumentBeenEdited();
	void clearMelodicInstrumentMonoExpressionIfPossible(Instrument& instrument);

	// vu meter rendering
	int32_t getMaxYDisplayForVUMeter(float level);
	int32_t cachedMaxYDisplayForVUMeterL;
	int32_t cachedMaxYDisplayForVUMeterR;
	void renderVUMeter(int32_t maxYDisplay, int32_t xDisplay, RGB thisImage[][kDisplayWidth + kSideBarWidth]);
	bool renderedVUMeter;

	// mod encoder action
	void modEncoderAction_nonExistentParam(int32_t whichModEncoder, int32_t offset,
	                                       ModelStackWithAutoParam* modelStackWithParam);
	void modEncoderAction_existentParam(int32_t whichModEncoder, int32_t offset,
	                                    ModelStackWithAutoParam* modelStackWithParam, bool noteTailsAllowedBefore);
	ModelStackWithAutoParam* getModelStackWithParam(int32_t whichModEncoder, bool& noteTailsAllowedBefore);

	// mod encoder button action
	void modEncoderButtonAction_deleteAutomation(uint8_t whichModEncoder);
	void modEncoderButtonAction_changeModControllable(uint8_t whichModEncoder, bool on);

	// Timing constants for display arbitration in displayModEncoderValuePopup (in AudioEngine sample units)
	static constexpr uint32_t MIN_DISPLAY_OWNERSHIP_TIME = kSampleRate; // 1 second (minimum juggling time)
	static constexpr uint32_t DISPLAY_TIMEOUT = kSampleRate / 4;        // 0.25 seconds (ball drop timeout)
	static constexpr uint32_t MIN_UPDATE_INTERVAL = kSampleRate / 22;   // ~45ms (minimum perceptible update frequency)

	bool hasPendingModEncoderValuePopup = false;
	deluge::modulation::params::Kind pendingPopupKind = deluge::modulation::params::Kind::NONE;
	int32_t pendingPopupParamID = -1;
	int32_t pendingPopupKnobPos = 0;
	PatchSource pendingPopupSource1 = PatchSource::NONE;
	PatchSource pendingPopupSource2 = PatchSource::NONE;
	HeldPadEdit pendingPopupHeldPadEdit = HeldPadEdit::NONE;
};

extern View view;
