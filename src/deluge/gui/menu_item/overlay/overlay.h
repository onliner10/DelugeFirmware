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

#include "gui/l10n/l10n.h"
#include "gui/menu_item/selection.h"
#include "gui/menu_item/submenu.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/clip_overlay.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/overlay.h"
#include "model/song/song.h"
#include <array>
#include <cstdio>

namespace deluge::gui::menu_item::overlay {

inline bool isOverlayMenuRelevant() {
	Output* out = getCurrentOutput();
	return out != nullptr && deluge::overlay::isEligibleOutputType(out->type) && !soundEditor.editingKitRow();
}

/// Selects which track (or the song's Overlay Guide, or Off) is overlaid onto the current track.
class Source final : public Selection {
public:
	using Selection::Selection;

	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return isOverlayMenuRelevant();
	}

	deluge::vector<std::string_view> getOptions(OptType optType = OptType::FULL) override {
		using enum l10n::String;
		deluge::vector<std::string_view> opts;
		opts.push_back(l10n::getView(STRING_FOR_OFF));

		Output* currentOut = getCurrentOutput();
		if (currentSong == nullptr || currentOut == nullptr) {
			return opts;
		}

		if (hasGuideOption(currentOut)) {
			if (optType == OptType::SHORT) {
				opts.push_back(l10n::getView(STRING_FOR_OVERLAY_GUIDE_SHORT));
			}
			else {
				Output* guideOut = currentSong->overlayGuide.output;
				char const* name =
				    !guideOut->name.isEmpty() ? guideOut->name.get() : outputTypeToString(guideOut->type);
				snprintf(guideLabel_.data(), guideLabel_.size(), "Guide: %s", name);
				opts.push_back(std::string_view{guideLabel_.data()});
			}
		}

		for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
			if (o == currentOut || !deluge::overlay::isEligibleOutputType(o->type)) {
				continue;
			}
			opts.push_back(!o->name.isEmpty() ? std::string_view{o->name.get()}
			                                  : std::string_view{outputTypeToString(o->type)});
		}
		return opts;
	}

	void readCurrentValue() override {
		Output* currentOut = getCurrentOutput();
		if (currentSong == nullptr || currentOut == nullptr || !currentOut->overlayEnabled) {
			this->setValue(0);
			return;
		}

		bool hasGuide = hasGuideOption(currentOut);
		int32_t firstTrackIdx = hasGuide ? 2 : 1;

		if (currentOut->overlayTarget.empty()) {
			this->setValue(hasGuide ? 1 : 0);
			return;
		}

		int32_t idx = firstTrackIdx;
		for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
			if (o == currentOut || !deluge::overlay::isEligibleOutputType(o->type)) {
				continue;
			}
			if (o == currentOut->overlayTarget.output) {
				this->setValue(idx);
				return;
			}
			idx++;
		}
		this->setValue(0);
	}

	void writeCurrentValue() override {
		Output* currentOut = getCurrentOutput();
		if (currentSong == nullptr || currentOut == nullptr) {
			return;
		}

		int32_t val = this->getValue();
		bool hasGuide = hasGuideOption(currentOut);
		int32_t firstTrackIdx = hasGuide ? 2 : 1;

		if (val <= 0) {
			currentOut->overlayEnabled = false;
		}
		else if (hasGuide && val == 1) {
			currentOut->overlayTarget.clear();
			currentOut->overlayEnabled = true;
		}
		else {
			int32_t targetIdx = val - firstTrackIdx;
			int32_t cur = 0;
			for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
				if (o == currentOut || !deluge::overlay::isEligibleOutputType(o->type)) {
					continue;
				}
				if (cur == targetIdx) {
					currentOut->overlayTarget.output = o;
					currentOut->overlayTarget.clip = nullptr;
					currentOut->overlayEnabled = true;
					break;
				}
				cur++;
			}
		}

		ClipOverlay::refreshViews();
	}

private:
	static bool hasGuideOption(Output const* currentOut) {
		return currentSong != nullptr && currentSong->overlayGuide.output != nullptr
		       && currentSong->overlayGuide.output != currentOut;
	}

	std::array<char, 40> guideLabel_{};
};

/// Selects whether overlay notes fold across all octaves (Harmony) or match exact MIDI pitches only.
class Mode final : public Selection {
public:
	using Selection::Selection;

	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return isOverlayMenuRelevant();
	}

	deluge::vector<std::string_view> getOptions(OptType /*optType*/ = OptType::FULL) override {
		using enum l10n::String;
		return {l10n::getView(STRING_FOR_OVERLAY_MODE_OCTAVES), l10n::getView(STRING_FOR_OVERLAY_MODE_EXACT)};
	}

	void readCurrentValue() override {
		Output* currentOut = getCurrentOutput();
		this->setValue(currentOut != nullptr ? static_cast<int32_t>(currentOut->overlayMode) : 0);
	}

	void writeCurrentValue() override {
		Output* currentOut = getCurrentOutput();
		if (currentOut == nullptr) {
			return;
		}
		currentOut->overlayMode = static_cast<deluge::overlay::OverlayMode>(this->getValue());
		ClipOverlay::refreshViews();
	}
};

/// Sets (or clears) the current track or clip as the song-wide Overlay Guide.
class Guide final : public Selection {
public:
	using Selection::Selection;

	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return isOverlayMenuRelevant();
	}

	deluge::vector<std::string_view> getOptions(OptType /*optType*/ = OptType::FULL) override {
		using enum l10n::String;
		return {l10n::getView(STRING_FOR_OFF), l10n::getView(STRING_FOR_OVERLAY_FOLLOW_TRACK),
		        l10n::getView(STRING_FOR_OVERLAY_PIN_CLIP)};
	}

	void readCurrentValue() override {
		Output* currentOut = getCurrentOutput();
		Clip* currentClip = getCurrentClip();
		if (currentSong == nullptr || currentOut == nullptr || currentSong->overlayGuide.output != currentOut) {
			this->setValue(0);
		}
		else if (currentSong->overlayGuide.clip == nullptr) {
			this->setValue(1);
		}
		else if (currentSong->overlayGuide.clip == currentClip) {
			this->setValue(2);
		}
		else {
			this->setValue(0);
		}
	}

	void writeCurrentValue() override {
		Output* currentOut = getCurrentOutput();
		Clip* currentClip = getCurrentClip();
		if (currentSong == nullptr || currentOut == nullptr) {
			return;
		}
		int32_t val = this->getValue();
		if (val == 0) {
			if (currentSong->overlayGuide.output == currentOut) {
				currentSong->overlayGuide.clear();
			}
		}
		else if (val == 1) {
			currentSong->overlayGuide.output = currentOut;
			currentSong->overlayGuide.clip = nullptr;
		}
		else if (val == 2 && currentClip != nullptr && currentClip->type == ClipType::INSTRUMENT
		         && currentClip->output == currentOut) {
			currentSong->overlayGuide.output = currentOut;
			currentSong->overlayGuide.clip = currentClip;
		}
		ClipOverlay::refreshViews();
	}
};

class Menu final : public Submenu {
public:
	using Submenu::Submenu;
	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return isOverlayMenuRelevant();
	}
};

} // namespace deluge::gui::menu_item::overlay
