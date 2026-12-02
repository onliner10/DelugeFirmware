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
	return deluge::overlay::isEligibleOutputType(currentOutputType()) && !soundEditor.editingKitRow();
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

		auto maybeOut = currentOutput();
		if (currentSong == nullptr || !maybeOut) {
			return opts;
		}
		Output& currentOut = *maybeOut;

		if (hasGuideOption(&currentOut)) {
			if (optType == OptType::SHORT) {
				opts.push_back(l10n::getView(STRING_FOR_OVERLAY_GUIDE_SHORT));
			}
			else {
				char nameBuf[28];
				ClipOverlay::formatOutputLabel(currentSong->overlayGuide.output, nameBuf, sizeof(nameBuf));
				snprintf(guideLabel_.data(), guideLabel_.size(), "Guide: %s", nameBuf);
				opts.push_back(std::string_view{guideLabel_.data()});
			}
		}

		size_t trackCount = 0;
		for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
			if (o != &currentOut && deluge::overlay::isEligibleOutputType(o->type)) {
				trackCount++;
			}
		}
		trackLabels_.clear();
		trackLabels_.reserve(trackCount);
		for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
			if (o == &currentOut || !deluge::overlay::isEligibleOutputType(o->type)) {
				continue;
			}
			auto& label = trackLabels_.emplace_back();
			ClipOverlay::formatOutputLabel(o, label.data(), label.size());
			opts.push_back(std::string_view{label.data()});
		}
		return opts;
	}

	void readCurrentValue() override {
		auto maybeOut = currentOutput();
		if (currentSong == nullptr || !maybeOut || !(*maybeOut).overlayEnabled) {
			this->setValue(0);
			return;
		}
		Output& currentOut = *maybeOut;

		bool hasGuide = hasGuideOption(&currentOut);
		int32_t firstTrackIdx = hasGuide ? 2 : 1;

		if (currentOut.overlayTarget.empty()) {
			this->setValue(hasGuide ? 1 : 0);
			return;
		}

		int32_t idx = firstTrackIdx;
		for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
			if (o == &currentOut || !deluge::overlay::isEligibleOutputType(o->type)) {
				continue;
			}
			if (o == currentOut.overlayTarget.output) {
				this->setValue(idx);
				return;
			}
			idx++;
		}
		this->setValue(0);
	}

	void writeCurrentValue() override {
		auto maybeOut = currentOutput();
		if (currentSong == nullptr || !maybeOut) {
			return;
		}
		Output& currentOut = *maybeOut;

		int32_t val = this->getValue();
		bool hasGuide = hasGuideOption(&currentOut);
		int32_t firstTrackIdx = hasGuide ? 2 : 1;

		if (val <= 0) {
			currentOut.overlayEnabled = false;
		}
		else if (hasGuide && val == 1) {
			currentOut.overlayTarget.clear();
			currentOut.overlayEnabled = true;
		}
		else {
			int32_t targetIdx = val - firstTrackIdx;
			int32_t cur = 0;
			for (Output* o = currentSong->firstOutput; o != nullptr; o = o->next) {
				if (o == &currentOut || !deluge::overlay::isEligibleOutputType(o->type)) {
					continue;
				}
				if (cur == targetIdx) {
					currentOut.overlayTarget.output = o;
					currentOut.overlayTarget.clip = nullptr;
					currentOut.overlayEnabled = true;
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
	deluge::vector<std::array<char, 28>> trackLabels_{};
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
		auto currentOut = currentOutput();
		this->setValue(currentOut ? static_cast<int32_t>((*currentOut).overlayMode) : 0);
	}

	void writeCurrentValue() override {
		auto currentOut = currentOutput();
		if (!currentOut) {
			return;
		}
		(*currentOut).overlayMode = static_cast<deluge::overlay::OverlayMode>(this->getValue());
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
		auto currentOut = currentOutput();
		if (currentSong == nullptr || !currentOut || currentOut != currentSong->overlayGuide.output) {
			this->setValue(0);
		}
		else if (currentSong->overlayGuide.clip == nullptr) {
			this->setValue(1);
		}
		else if (currentClip() == currentSong->overlayGuide.clip) {
			this->setValue(2);
		}
		else {
			this->setValue(0);
		}
	}

	void writeCurrentValue() override {
		auto maybeOut = currentOutput();
		if (currentSong == nullptr || !maybeOut) {
			return;
		}
		Output* currentOut = &*maybeOut;
		auto clip = currentInstrumentClip();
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
		else if (val == 2 && clip && (*clip).output == currentOut) {
			currentSong->overlayGuide.output = currentOut;
			currentSong->overlayGuide.clip = clip.orNull();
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
