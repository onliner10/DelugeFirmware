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

#pragma once
#include "definitions_cxx.hpp"
#include "modulation/params/param.h"
#include <cstdint>
#include <optional>

class ParamManagerForTimeline;
class ParamManagerForTimeline;
class InstrumentClip;
class Action;
class ParamManagerForTimeline;
class AutoParam;
class ParamCollection;
class Sound;
class TimelineCounter;
class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class MIDIKnob;
class ModelStackWithSoundFlags;

/// Base class for things that the internal modulation engine knows how to control.
///
/// Responsible for reacting to the mod (gold) encoders and MIDI data (CC+MPE) as well as providing a consistent
/// interface to the rest of the system when displaying information about the underlying modulation state.
class ModControllable {
public:
	ModControllable() = default;
	virtual ~ModControllable() = default;
	virtual bool modEncoderButtonAction(uint8_t whichModEncoder, bool on, ModelStackWithThreeMainThings* modelStack) {
		return false;
	} // Returns whether Instrument was changed
	virtual void modButtonAction(uint8_t whichModButton, bool on, ParamManagerForTimeline* paramManager) {};
	virtual ModelStackWithAutoParam*
	getParamFromModEncoder(int32_t whichModEncoder, ModelStackWithThreeMainThings* modelStack,
	                       bool allowCreation = true); // Check that autoParam isn't NULL, after calling this.

	/// Check that autoParam isn't NULL, after calling this
	virtual ModelStackWithAutoParam* getParamFromMIDIKnob(MIDIKnob& knob, ModelStackWithThreeMainThings* modelStack);

	/// The selected mod button (0..kNumModButtons-1), or nullopt for things that have no mod-button modes: CV/gate
	/// instruments and MIDI/CV/gate kit rows. No raw pointer, so a caller can't dereference "no modes": compare it
	/// directly (`getModKnobMode() == 0` is false when empty), or use value_or() where modes are known to exist.
	std::optional<uint8_t> getModKnobMode() {
		uint8_t const* mode = modKnobModeStorage();
		return mode != nullptr ? std::optional<uint8_t>{*mode} : std::nullopt;
	}
	/// Selects mod button `mode`. Does nothing for things that have no mod-button modes.
	void setModKnobMode(uint8_t mode) {
		if (uint8_t* storage = modKnobModeStorage(); storage != nullptr) {
			*storage = mode;
		}
	}
	virtual bool isKit() { return false; }
	virtual bool isSong() { return false; }
	virtual bool isEditingComp() { return false; }
	virtual bool valueChangedEnoughToMatter(int32_t old_value, int32_t new_value, deluge::modulation::params::Kind kind,
	                                        uint32_t paramID) {
		return old_value != new_value;
	}
	virtual int32_t getKnobPosForNonExistentParam(
	    int32_t whichModEncoder,
	    ModelStackWithAutoParam* modelStack); // modelStack->autoParam will be NULL in this rare case!!
	virtual ActionResult modEncoderActionForNonExistentParam(int32_t offset, int32_t whichModEncoder,
	                                                         ModelStackWithAutoParam* modelStack) {
		return ActionResult::NOT_DEALT_WITH;
	}
	virtual bool allowNoteTails(ModelStackWithSoundFlags* modelStack, bool disregardSampleLoop = false) { return true; }
	virtual void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                                      int32_t channelOrNoteNumber,
	                                                      MIDICharacteristic whichCharacteristic) {}
	virtual void monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) {}

protected:
	/// Where the selected mod button is kept, or nullptr if this has no mod-button modes. Only getModKnobMode() and
	/// setModKnobMode() read it, so nothing outside can dereference the null case.
	virtual uint8_t* modKnobModeStorage() { return nullptr; }

	/// What kind of unpatched parameters this ModControllable uses.
	///
	/// This should be UNPATCHED_GLOBAL for GlobalEffectable and UNPATCHED_SOUND for Sound. If a new ModControllable
	/// subclass is
	deluge::modulation::params::Kind unpatchedParamKind_;
};
