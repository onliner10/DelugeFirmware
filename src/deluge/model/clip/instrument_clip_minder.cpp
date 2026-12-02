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

#include "model/clip/instrument_clip_minder.h"
#include "definitions_cxx.hpp"
#include "gui/combos/combo.h"
#include "gui/combos/gesture_list.h"
#include "gui/combos/input.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "gui/ui/load/load_midi_device_definition_ui.h"
#include "gui/ui/load/load_pattern_ui.h"
#include "gui/ui/menus.h"
#include "gui/ui/save/save_instrument_preset_ui.h"
#include "gui/ui/save/save_kit_row_ui.h"
#include "gui/ui/save/save_midi_device_definition_ui.h"
#include "gui/ui/save/save_pattern_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/scale/preset_scales.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "playback/mode/arrangement.h"
#include "processing/engines/cv_engine.h"
#include "processing/sound/sound_instrument.h"
#include "util/lookuptables/lookuptables.h"
#include <cstring>
#include <string.h>

extern "C" {
#include "RZA1/uart/sio_char.h"

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"
}

int16_t InstrumentClipMinder::defaultRootNote;
bool InstrumentClipMinder::toggleScaleModeOnButtonRelease;
uint32_t InstrumentClipMinder::scaleButtonPressTime;
bool InstrumentClipMinder::flashDefaultRootNoteOn;
uint8_t InstrumentClipMinder::editingMIDICCForWhichModKnob;

InstrumentClipMinder::InstrumentClipMinder() {
}

void InstrumentClipMinder::selectEncoderAction(int32_t offset) {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	if (currentUIMode == UI_MODE_SELECTING_MIDI_CC) {
		if (editingMIDICCForWhichModKnob < kNumPhysicalModKnobs) {
			MIDIInstrument* instrument = &*currentOutput().as<MIDIInstrument>();
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addOtherTwoThingsButNoNoteRow(
			    instrument, &currentSong->requireInstrumentClip().paramManager);

			int32_t ccOffset = held(deluge::gui::combos::route::Shift) ? (offset * 5) : offset;
			int32_t newCC;

			// The gold knob is held in this mode (that's what the gestures' holds say)
			if (!held(deluge::gui::combos::route::SelectPushed)) {
				deluge::gui::combos::used(deluge::gui::combos::gesture::instrumentClip::KnobMidiCc);
				newCC = instrument->changeControlNumberForModKnob(ccOffset, editingMIDICCForWhichModKnob,
				                                                  instrument->modKnobMode);
				view.setKnobIndicatorLevels();
			}
			else {
				deluge::gui::combos::used(deluge::gui::combos::gesture::instrumentClip::MoveCcAutomation);
				newCC = instrument->moveAutomationToDifferentCC(ccOffset, editingMIDICCForWhichModKnob,
				                                                instrument->modKnobMode, modelStackWithThreeMainThings);
				if (newCC == -1) {
					display->displayPopup(
					    deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_FURTHER_UNUSED_MIDI_PARAMS));
					return;
				}
			}

			bool automationExists = instrument->doesAutomationExistOnMIDIParam(modelStackWithThreeMainThings, newCC);

			drawMIDIControlNumber(newCC, automationExists);
		}
	}
	else if (deluge::gui::combos::kTurnSelect.is(deluge::gui::combos::gesture::instrumentClip::BrowsePresets)) {
		view.navigateThroughPresetsForInstrumentClip(offset, modelStack);
	}
}

void InstrumentClipMinder::redrawNumericDisplay() {
	if (stemExport.processStarted) {
		return;
	}
	if (display->have7SEG()) {
		if (getCurrentUI()->toClipMinder()) { // Seems a redundant check now? Maybe? Or not?
			view.displayOutputName(&currentSong->requireOutput(), false);
		}
	}
}

void InstrumentClipMinder::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	if (stemExport.processStarted) {
		stemExport.displayStemExportProgressOLED(StemExportType::DRUM);
		return;
	}
	view.displayOutputName(&currentSong->requireOutput(), false, &currentSong->requireClip());
}

// GCC is fine with 29 or 5 for the size, but does not like that it could be either
#pragma GCC push
#pragma GCC diagnostic ignored "-Wstack-usage="
void InstrumentClipMinder::drawMIDIControlNumber(int32_t controlNumber, bool automationExists) {

	DEF_STACK_STRING_BUF(buffer, 30);

	MIDIInstrument& midiInstrument = *currentOutput().as<MIDIInstrument>();
	bool usedCustomName = midiInstrument.appendCCName(buffer, controlNumber);
	bool doScroll = usedCustomName && buffer.size() > 4;

	if (display->haveOLED()) {
		if (automationExists) {
			buffer.append("\n");
			buffer.append("(automated)");
		}
		display->popupText(buffer.c_str());
	}
	else {
		if (doScroll) {
			display->setScrollingText(buffer.c_str(), 0, 600, -1, automationExists ? 3 : 255);
		}
		else {
			display->setText(buffer.c_str(), true, automationExists ? 3 : 255, false);
		}
	}
}
#pragma GCC pop
bool InstrumentClipMinder::createNewInstrument(OutputType newOutputType, bool is_dx) {
	Error error;

	OutputType oldOutputType = currentOutputType();

	InstrumentClip* clip = &currentSong->requireInstrumentClip();

	// don't allow clip type change if clip is not empty
	// only impose this restriction if switching to/from kit clip
	if ((oldOutputType != newOutputType) && ((oldOutputType == OutputType::KIT) || (newOutputType == OutputType::KIT))
	    && (!clip->isEmpty() || !clip->output->isEmpty())) {
		display->displayPopup(display->haveOLED() ? "Clear clip to switch Kit" : "CLER");
		return false;
	}

	bool shouldReplaceWholeInstrument = currentSong->shouldOldOutputBeReplaced(clip);

	String newName;
	char const* thingName = (newOutputType == OutputType::SYNTH) ? "SYNT" : "KIT";
	error = Browser::currentDir.set(getInstrumentFolder(newOutputType));
	if (error != Error::NONE) {
gotError:
		display->displayError(error);
		return false;
	}

	error = loadInstrumentPresetUI.getUnusedSlot(newOutputType, &newName, thingName);
	if (error != Error::NONE) {
		goto gotError;
	}

	if (newName.isEmpty()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_FURTHER_UNUSED_INSTRUMENT_NUMBERS));
		return false;
	}

	ParamManagerForTimeline newParamManager;
	lifetime::Unattached<Instrument> ownedInstrument =
	    StorageManager::createNewInstrument(newOutputType, &newParamManager);
	Instrument* newInstrument = ownedInstrument.get();
	if (!newInstrument) {
		error = Error::INSUFFICIENT_RAM;
		goto gotError;
	}

	// Set dirPath.
	error = newInstrument->dirPath.set(getInstrumentFolder(newOutputType));
	if (error != Error::NONE) {
		goto gotError; // Leaving ownedInstrument's scope deletes it
	}

	actionLogger.resetHistory(UndoBarrier::INSTRUMENT); // Can't undo past this!

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E059", "H059");

	clip->backupPresetSlot();

	if (newOutputType == OutputType::KIT) {
		display->consoleText(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NEW_KIT_CREATED));
	}
	else {
		if (is_dx) {
			display->consoleText(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NEW_FM_SYNTH_CREATED));
		}
		else {
			display->consoleText(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NEW_SYNTH_CREATED));
		}
	}

	if (newOutputType == OutputType::SYNTH) {
		((SoundInstrument*)newInstrument)->setupAsBlankSynth(&newParamManager, is_dx);
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// If replacing whole Instrument
	if (shouldReplaceWholeInstrument) {
		// newInstrument->loadAllSamples(true); // There'll be no samples cos it's new and blank
		//  This is how we feed a ParamManager into the replaceInstrument() function
		currentSong->backUpParamManager((ModControllableAudio*)newInstrument->toModControllable(), nullptr,
		                                &newParamManager, true);
		currentSong->replaceOutput(currentSong->requireInstrument(), std::move(ownedInstrument),
		                           OutputReplacement::MOVE_CLIPS_DROPPING_MIDI_ONLY_ROWS);
	}

	// Or if just adding new Instrument
	else {
		// There'll be no samples cos it's new and blank
		// TODO: deal with errors
		Error error = clip->changeInstrument(modelStack, newInstrument, &newParamManager,
		                                     InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED, nullptr, false);

		currentSong->addOutput(std::move(ownedInstrument));
	}

	newInstrument->editedByUser = true;
	newInstrument->mightExistOnCard = false;

	if (newOutputType == OutputType::KIT) {
		// If we weren't a Kit already...
		if (oldOutputType != OutputType::KIT) {
			clip->yScroll = 0;
		}

		// Or if we were...
		else {
			clip->ensureScrollWithinKitBounds();
		}
	}

	view.instrumentChanged(modelStack, newInstrument);

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E060", "H060");

	setLedStates();

	newInstrument->name.set(&newName);

	if (is_dx) {
		soundEditor.setup(&currentSong->requireInstrumentClip(), &dxMenu, 0);
		openUI(&soundEditor);
	}

	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		redrawNumericDisplay();
	}

	return true;
}

void InstrumentClipMinder::displayOrLanguageChanged() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		redrawNumericDisplay();
	}
}

void InstrumentClipMinder::setLedStates() {
	OutputType outputType = currentOutputType();

	indicator_leds::setLedState(IndicatorLED::SYNTH, outputType == OutputType::SYNTH);
	indicator_leds::setLedState(IndicatorLED::KIT, outputType == OutputType::KIT);
	indicator_leds::setLedState(IndicatorLED::MIDI, outputType == OutputType::MIDI_OUT);
	indicator_leds::setLedState(IndicatorLED::CV, outputType == OutputType::CV);

	InstrumentClip& clip = currentSong->requireInstrumentClip();

	bool inAutomationView = ((getCurrentUI() == &automationView) && !automationView.inNoteEditor());
	if (clip.hasPlayWindow()) {
		// Loop view (Shift + cross screen) is on
		indicator_leds::blinkLed(IndicatorLED::CROSS_SCREEN_EDIT);
	}
	else if (!inAutomationView) {
		// only light cross screen led up if you're in the automation view note editor or outside automation view
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, clip.wrapEditing);
	}
	else {
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	}

	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, clip.isScaleModeClip());
	indicator_leds::setLedState(IndicatorLED::BACK, false);

#ifdef currentClipStatusButtonX
	view.drawCurrentClipPad(clip);
#endif

	view.setLedStates();
	playbackHandler.setLedStates();
}

void InstrumentClipMinder::focusRegained() {
	view.focusRegained();
	view.setActiveModControllableTimelineCounter(&currentSong->requireInstrumentClip());
	MIDITranspose::exitScaleModeForMIDITransposeClips();
	if (display->have7SEG()) {
		redrawNumericDisplay();
	}
}

// Save / load shortcuts, shared by every view of an instrument clip. Command search lists them from this same
// table.
namespace {
using deluge::gui::combos::Category;
using deluge::gui::combos::Held;
using deluge::gui::combos::kNoButton;
using deluge::gui::combos::Shortcut;
using deluge::hid::Button;
using enum deluge::l10n::String;
namespace button = deluge::hid::button;

bool isSynthClip() {
	return currentOutputType() == OutputType::SYNTH;
}
bool isKitClip() {
	return currentOutputType() == OutputType::KIT;
}
bool isMIDIClip() {
	return currentOutputType() == OutputType::MIDI_OUT;
}

// New tracks have no drum selected, but a kit row pattern needs one
bool kitRowPatternImpossible() {
	if (currentOutputType() == OutputType::KIT && !getRootUI()->getAffectEntire()
	    && (!currentKit() || currentSong->requireKit().selectedDrum == nullptr)) {
		display->displayPopup(deluge::l10n::get(STRING_FOR_PATTERN_NODRUM));
		return true;
	}
	return false;
}

ActionResult savePattern(Button) {
	if (!kitRowPatternImpossible()) {
		openUI(&savePatternUI);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult saveInstrumentPreset(Button) {
	openUI(&saveInstrumentPresetUI);
	return ActionResult::DEALT_WITH;
}

ActionResult saveMIDIDeviceDefinition(Button) {
	openUI(&saveMidiDeviceDefinitionUI);
	return ActionResult::DEALT_WITH;
}

ActionResult loadMIDIDeviceDefinition(Button) {
	openUI(&loadMidiDeviceDefinitionUI);
	return ActionResult::DEALT_WITH;
}

ActionResult loadPattern(bool overwriteExisting, bool noScaling) {
	if (kitRowPatternImpossible()) {
		return ActionResult::DEALT_WITH;
	}
	// Need to stop Playback before loading a new Pattern to prevent Stuck notes on big Midi files
	playbackHandler.endPlayback();
	openUI(&loadPatternUI);
	loadPatternUI.setupLoadPatternUI(overwriteExisting, noScaling);
	return ActionResult::DEALT_WITH;
}

ActionResult loadPatternReplacing(Button) {
	return loadPattern(true, false);
}
ActionResult loadPatternMerging(Button) {
	return loadPattern(false, false);
}
ActionResult loadPatternUnscaled(Button) {
	return loadPattern(true, true);
}

ActionResult loadInstrumentOfType(Button b) {
	OutputType newOutputType = (b == button::KIT)    ? OutputType::KIT
	                           : (b == button::MIDI) ? OutputType::MIDI_OUT
	                                                 : OutputType::SYNTH;
	InstrumentClip* clip = &currentSong->requireInstrumentClip();
	Output* output = clip->output;
	OutputType oldOutputType = output->type;
	Instrument* instrument = (Instrument*)output;
	// don't allow clip type change if clip is not empty
	// only impose this restriction if switching to/from kit clip
	if (!((oldOutputType != newOutputType) && ((oldOutputType == OutputType::KIT) || (newOutputType == OutputType::KIT))
	      && (!clip->isEmpty() || !clip->output->isEmpty()))) {
		loadInstrumentPresetUI.setupLoadInstrument(newOutputType, instrument, clip);
		openUI(&loadInstrumentPresetUI);
	}
	else {
		display->displayPopup(display->haveOLED() ? "Clear clip to switch Kit" : "CLER");
	}
	return ActionResult::DEALT_WITH;
}

// clang-format off
PLACE_SDRAM_RODATA constexpr Shortcut kShortcuts[] = {
    {Held::SAVE, button::X_ENC,         kNoButton,                 STRING_FOR_SHORTCUT_SAVE_PATTERN, Category::FILES,            nullptr,     savePattern, "midi file"},
    {Held::SAVE, button::SYNTH,         kNoButton,                 STRING_FOR_SHORTCUT_PRESET, Category::FILES,             isSynthClip, saveInstrumentPreset, "synth kit sound"},
    {Held::SAVE, button::KIT,           kNoButton,                 STRING_FOR_SHORTCUT_PRESET, Category::FILES,             isKitClip,   saveInstrumentPreset, "synth kit sound"},
    {Held::SAVE, button::MIDI,          kNoButton,                 STRING_FOR_SHORTCUT_PRESET, Category::FILES,             isMIDIClip,  saveInstrumentPreset, "synth kit sound"},
    {Held::SAVE, button::MOD_ENCODER_0, kNoButton,                 STRING_FOR_SHORTCUT_SAVE_MIDI_DEVICE, Category::FILES,        isMIDIClip,  saveMIDIDeviceDefinition},
    {Held::SAVE, button::MOD_ENCODER_1, kNoButton,                 STRING_FOR_SHORTCUT_SAVE_MIDI_DEVICE, Category::FILES,        isMIDIClip,  saveMIDIDeviceDefinition},
    {Held::LOAD, button::X_ENC,         button::CROSS_SCREEN_EDIT, STRING_FOR_SHORTCUT_PATTERN_MERGE, Category::FILES,      nullptr,     loadPatternMerging, "midi file"},
    {Held::LOAD, button::X_ENC,         button::SCALE_MODE,        STRING_FOR_SHORTCUT_PATTERN_NO_SCALING, Category::FILES, nullptr,     loadPatternUnscaled, "midi file length"},
    {Held::LOAD, button::X_ENC,         kNoButton,                 STRING_FOR_SHORTCUT_LOAD_PATTERN, Category::FILES,            nullptr,     loadPatternReplacing, "midi file"},
    {Held::LOAD, button::SYNTH,         kNoButton,                 STRING_FOR_SHORTCUT_LOAD_SYNTH, Category::SOUND,         nullptr,     loadInstrumentOfType},
    {Held::LOAD, button::KIT,           kNoButton,                 STRING_FOR_SHORTCUT_LOAD_KIT, Category::SOUND,         nullptr,     loadInstrumentOfType},
    {Held::LOAD, button::MIDI,          kNoButton,                 STRING_FOR_SHORTCUT_LOAD_MIDI, Category::SOUND,         nullptr,     loadInstrumentOfType},
    {Held::LOAD, button::MOD_ENCODER_0, kNoButton,                 STRING_FOR_SHORTCUT_LOAD_MIDI_DEVICE, Category::FILES,        isMIDIClip,  loadMIDIDeviceDefinition},
    {Held::LOAD, button::MOD_ENCODER_1, kNoButton,                 STRING_FOR_SHORTCUT_LOAD_MIDI_DEVICE, Category::FILES,        isMIDIClip,  loadMIDIDeviceDefinition},
};
// clang-format on
static_assert(deluge::gui::combos::isValidTable(kShortcuts));
} // namespace

std::span<const deluge::gui::combos::Shortcut> InstrumentClipMinder::shortcuts() {
	return kShortcuts;
}

ActionResult InstrumentClipMinder::handleButton(deluge::gui::combos::ButtonInput const& in) {
	using namespace deluge::gui::combos;
	bool on = in.on();

	if (in.inCardRoutine()) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	if (auto result = dispatch(shortcuts(), in)) {
		return *result;
	}

	// Holding save: any other press just ends it
	if (currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON && on) {
		currentUIMode = UI_MODE_NONE;
		indicator_leds::setLedState(IndicatorLED::SAVE, false);
	}

	// Holding load: other presses do nothing
	else if (currentUIMode == UI_MODE_HOLDING_LOAD_BUTTON && on) {}

	// Select button, without shift
	else if (in.is(gesture::instrumentClip::SoundMenu) && !held(route::Shift)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			// todo: this should probably be inside the sound editor but I don't want to deal with it right now
			// Set it both ways: one left over from earlier would open the drum menu on the kit's params (E411)
			soundEditor.setupKitGlobalFXMenu = SoundEditor::shouldEditKitAffectEntire();

			if (!soundEditor.setup(&currentSong->requireClip())) {
				return ActionResult::DEALT_WITH;
			}
			openUI(&soundEditor);
		}
	}

	// Affect-entire
	else if (in.is(gesture::instrumentClip::AffectEntire)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (currentOutputType() == OutputType::KIT) {
				bool nowEntire = !currentSong->requireInstrumentClip().affectEntire;
				currentSong->requireInstrumentClip().affectEntire = nowEntire;
				view.setActiveModControllableTimelineCounter(&currentSong->requireInstrumentClip());
				display->displayPopup(display->haveOLED() ? (nowEntire ? "Affect entire: ON" : "Affect entire: OFF")
				                                          : (nowEntire ? "ENT" : "ROW"));
				if (display->haveOLED()) {
					renderUIsForOled();
				}
				uiNeedsRendering(&instrumentClipView, 0, 0xFFFFFFFF);
			}
		}
	}

	// Back button to clear Clip
	else if (in.is(gesture::instrumentClip::ClearClip) && currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		if (on) {
			// Clear Clip
			ActionScope actionScope(ActionType::CLIP_CLEAR, ActionAddition::NOT_ALLOWED);
			ActionRef action = actionScope.ref();

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack =
			    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, &currentSong->requireClip());

			UI* currentUI = getCurrentUI();

			// If you're in Automation View, only clear automation if you're not in the Note Editor
			// or also clear Automation when default setting to only clear automation in Automation View is false
			bool clearAutomation = ((currentUI == &automationView && !automationView.inNoteEditor())
			                        || (currentUI != &automationView && !FlashStorage::automationClear));

			// If you're in Automation View, only clear Notes and MPE if you're in the Note Editor
			// Always clear Notes and MPE when you're not in Automation View
			bool clearSequenceAndMPE =
			    ((currentUI != &automationView) || (currentUI == &automationView && automationView.inNoteEditor()));

			currentSong->requireInstrumentClip().clear(action, modelStack, clearAutomation, clearSequenceAndMPE);

			// New default as part of Automation Clip View Implementation
			// If this is enabled, then when you are in a regular Instrument Clip View (Synth, Kit, MIDI, CV), clearing
			// a clip will only clear the Notes (automations remain intact). If this is enabled, if you want to clear
			// automations, you will enter Automation Clip View and clear the clip there. If this is enabled, the
			// message displayed on the OLED screen is adjusted to reflect the nature of what is being cleared

			// if you're in automation view but not in the note editor, you're clearing non-MPE automation
			if (currentUI == &automationView) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_AUTOMATION_CLEARED));
			}
			// if you're not in automation view and automationClear default is on, you're only clearing Notes and MPE
			else if (FlashStorage::automationClear) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTES_CLEARED));
			}
			// if you're not in automation view and automationClear default is off, you're clearing everything
			else {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_CLIP_CLEARED));
			}

			uiNeedsRendering(currentUI, 0xFFFFFFFF, 0);
		}
	}

	// Which-instrument-type buttons
	else if (in.is(gesture::instrumentClip::ToSynth)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (in.is(gesture::instrumentClip::NewFmSynth)) {
				createNewInstrument(OutputType::SYNTH, true);
			}
			else if (held(route::Shift)) { // Shift + synth (new synth) is in the instrument clip view's table
				createNewInstrument(OutputType::SYNTH);
			}
			else {
				changeOutputType(OutputType::SYNTH);
			}
		}
	}

	else if (in.is(gesture::instrumentClip::ToMidi)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			changeOutputType(OutputType::MIDI_OUT);
		}
	}

	else if (in.is(gesture::instrumentClip::ToCv)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			changeOutputType(OutputType::CV);
		}
	}

	else {
		return ClipMinder::handleButton(in);
	}

	return ActionResult::DEALT_WITH;
}

bool InstrumentClipMinder::changeOutputType(OutputType newOutputType) {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	bool success = view.changeOutputType(newOutputType, modelStack);

	if (success) {
		setLedStates(); // Might need to change the scale LED's state
	}

	return success;
}

void InstrumentClipMinder::calculateDefaultRootNote() {
	// Entering scale mode keeps the song's key: the root only changes when the user picks one (audition pad + scale).
	// Guessing it from the clip's notes would let notes outside the scale (accidentals) change the key.
	defaultRootNote = currentSong->key.rootNote;
}

void InstrumentClipMinder::drawActualNoteCode(int16_t noteCode) {
	// If we're in Chords mode, don't display the note name because the Chord class will display the chord name
	InstrumentClip& clip = currentSong->requireInstrumentClip();
	if (clip.onKeyboardScreen
	    && ((clip.keyboardState.currentLayout == KeyboardLayoutType::KeyboardLayoutTypeChordLibrary)
	        || (clip.keyboardState.currentLayout == KeyboardLayoutType::KeyboardLayoutTypeChord))) {
		return;
	}

	char noteName[kNoteCodeStringBufferSize];
	int32_t isNatural = 1; // gets modified inside noteCodeToString to be 0 if sharp.
	noteCodeToString(noteCode, noteName, &isNatural, true, useSharpsForNoteNames());

	if (display->haveOLED()) {
		display->popupTextTemporary(noteName);
	}
	else {
		uint8_t drawDot = !isNatural ? 0 : 255;
		display->setText(noteName, false, drawDot, true);
	}
}

void InstrumentClipMinder::cycleThroughScales() {
	// Holding SCALE used to set this barrier on press; it now goes with each scale change, and cycling is one
	actionLogger.resetHistory(UndoBarrier::SCALE); // Can't undo past this!
	displayScaleName(currentSong->cycleThroughScales());
	if (display->haveOLED()) {
		renderUIsForOled();
	}
}

// Returns if the scale could be changed or not
bool InstrumentClipMinder::setScale(Scale newScale) {
	Scale result = currentSong->setScale(newScale);
	if (result == NO_SCALE) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_CHANGE_SCALE));
		return false;
	}
	else {
		displayScaleName(result);
		return true;
	}
}

void InstrumentClipMinder::displayScaleName(Scale scale) {
	display->displayPopup(getScaleName(scale));
}

void InstrumentClipMinder::displayCurrentScaleName() {
	displayScaleName(currentSong->getCurrentScale());
}

// Returns whether currentClip is now active on Output / Instrument
bool InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible(ModelStack* modelStack) {
	bool clipIsActiveOnInstrument = (currentSong->requireInstrumentClip().isActiveOnOutput());

	if (!clipIsActiveOnInstrument) {
		if (currentPlaybackMode->isOutputAvailable(&currentSong->requireOutput())) {
			currentSong->requireOutput().setActiveClip(
			    modelStack->addTimelineCounter(&currentSong->requireInstrumentClip()));
			clipIsActiveOnInstrument = true;
		}
	}

	return clipIsActiveOnInstrument;
}
