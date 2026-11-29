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
#pragma once
#include "dsp/reverb/gate.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/integer.h"
#include "processing/engines/audio_engine.h"

/// The reverb's gate (dsp/reverb/gate.h): Threshold (OFF, 1-50), Hold and Release (0-50)
namespace deluge::gui::menu_item::reverb::gate {

class Threshold final : public IntegerWithOff {
public:
	using IntegerWithOff::IntegerWithOff;
	void readCurrentValue() override { this->setValue(AudioEngine::reverbGate.threshold()); }
	void writeCurrentValue() override { AudioEngine::reverbGate.setThreshold(this->getValue()); }
	[[nodiscard]] int32_t getMaxValue() const override { return dsp::reverb::Gate::kMaxSetting; }
	void getNotificationValue(StringBuf& value) override {
		if (this->getValue() == 0) {
			value.append(l10n::get(l10n::String::STRING_FOR_OFF));
		}
		else {
			IntegerWithOff::getNotificationValue(value);
		}
	}
};

class Hold final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override { this->setValue(AudioEngine::reverbGate.hold()); }
	void writeCurrentValue() override { AudioEngine::reverbGate.setHold(this->getValue()); }
	[[nodiscard]] int32_t getMaxValue() const override { return dsp::reverb::Gate::kMaxSetting; }
};

class Release final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override { this->setValue(AudioEngine::reverbGate.release()); }
	void writeCurrentValue() override { AudioEngine::reverbGate.setRelease(this->getValue()); }
	[[nodiscard]] int32_t getMaxValue() const override { return dsp::reverb::Gate::kMaxSetting; }
};

} // namespace deluge::gui::menu_item::reverb::gate
