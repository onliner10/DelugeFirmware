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

#include "gui/combos/combo.h"
#include "gui/ui/qwerty_ui.h"
#include <array>
#include <string_view>

class MenuItem;

/// Command search (Shift + keyboard button): type on the pad keyboard to find an action, see its button combo, turn
/// select to go through the matches and press select or enter to do it. Lists the combo tables and the Shift + pad
/// parameter shortcuts, so whatever has a shortcut can be found here.
///
/// With nothing typed it's a browser for when you don't know what to search for: topics (Notes, Clip, ...), then the
/// actions in one, three lines at a time, then one action with its combo. Sound params go by their menu in between.
/// Picking one of the recently used actions does it straight away.
/// Actions of other views, and ones that don't apply right now, are listed too, last and tagged with where they work.
class CommandSearchUI final : public QwertyUI {
public:
	CommandSearchUI();
	bool opened() override;
	void displayText(bool blinkImmediately = false) override;
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override;
	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) override;
	ActionResult exitUI() override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	void selectEncoderAction(int8_t offset) override;
	ActionResult verticalEncoderAction(int32_t offset, bool inCardRoutine) override;
	UIType getUIType() override { return UIType::COMMAND_SEARCH; }

	/// Whether it can open here: OLED, and the view on screen is one with a list
	static bool canOpen();

protected:
	void enterKeyPress() override;
	bool usesInsertEditing() const override { return true; }

private:
	using Shortcut = deluge::gui::combos::Shortcut;

	/// One thing command search can find: a button combo, or a Shift + pad shortcut to a parameter
	struct Result {
		Shortcut const* combo = nullptr;
		MenuItem* param = nullptr;
		deluge::gui::combos::Gesture const* gesture = nullptr;
		int8_t x = 0; // The param's shortcut pad
		int8_t y = 0;
		bool secondLayer = false; // Pad pressed twice
		bool operator==(Result const& other) const = default;
		bool empty() const { return combo == nullptr && param == nullptr && gesture == nullptr; }
	};

	using Category = deluge::gui::combos::Category;

	/// Where an action works: here, or why not
	enum class Where : uint8_t {
		HERE,
		NOT_NOW, // This view, but not for this clip or state (a kit row action in a synth clip)
		CLIP_VIEW,
		AUDIO_CLIP,
		AUTOMATION,
		KEYBOARD,
		SONG,
		ARRANGER,
		PERFORMANCE,
	};

	/// Something command search can list, found when it opens
	struct Candidate {
		Result result;
		char name[40];
		std::string_view keywords; // For a param: the menu it's in, which is also its group when browsing
		Category category;
		Where where;
	};

	/// What the screen shows with nothing typed. Typing searches instead, from any of them.
	enum class Level : uint8_t {
		TOPICS,  // Recently used, then the categories
		GROUPS,  // Sound params by menu
		ENTRIES, // One topic's actions
		CARD,    // One action and its combo
	};

	static constexpr size_t kMaxResults = 512;
	static constexpr size_t kNumRecent = 4;
	static constexpr size_t kMaxGroups = 48;
	static constexpr size_t kNumTopics = static_cast<size_t>(Category::COUNT); // NONE stands for "Recently used"

	void collectCandidates();
	void collectParams();
	size_t comboText(Result const& result, char* text, size_t size);
	void addCandidate(Result const& result, std::string_view name, std::string_view keywords, Category category,
	                  Where where);
	bool haveActionCalled(std::string_view name) const;
	void search();
	void buildTopics();
	void buildGroups();
	void buildEntries();
	void enterSelected();
	void goBack();
	void runSelected();
	void exit();
	bool browsing() const;
	std::string_view topicName(size_t topic) const;
	std::string_view groupName(size_t group) const;
	enum class TagStyle : uint8_t {
		NONE,
		RUN,        // Solid inverted pill: SELECT executes directly
		HINT,       // Outlined badge: works here via manual gesture; SELECT closes and pops up combo
		OTHER_VIEW, // Plain muted label: NOT NOW or another view name
	};

	void renderHeader(deluge::hid::display::oled_canvas::Canvas& canvas, std::string_view title, std::string_view tag,
	                  TagStyle tagStyle, size_t position, size_t count);
	void renderList(deluge::hid::display::oled_canvas::Canvas& canvas);
	void renderCard(deluge::hid::display::oled_canvas::Canvas& canvas);
	void drawCombo(deluge::hid::display::oled_canvas::Canvas& canvas, Result const& result, int32_t centreY);

	std::array<Candidate, kMaxResults> candidates_{};
	size_t numCandidates_ = 0;
	std::array<uint16_t, kMaxResults> results_{}; // Indices into candidates_: search matches, or a topic's entries
	std::array<int32_t, kMaxResults> scores_{};
	size_t numResults_ = 0;
	size_t selected_ = 0;
	std::array<Result, kNumRecent> recent_{}; // Most recently run first

	Level level_ = Level::TOPICS;
	bool searching_ = false;                    // Text was typed when last shown
	std::array<Category, kNumTopics> topics_{}; // Category::NONE: recently used
	std::array<uint16_t, kNumTopics> topicCounts_{};
	size_t numTopics_ = 0;
	size_t topic_ = 0;
	std::array<uint16_t, kMaxGroups> groups_{}; // A candidate in each group, standing for its menu name
	std::array<uint16_t, kMaxGroups> groupCounts_{};
	size_t numGroups_ = 0;
	size_t group_ = 0;
};

extern CommandSearchUI commandSearchUI;
