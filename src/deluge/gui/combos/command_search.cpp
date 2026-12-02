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

#include "gui/combos/command_search.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/combos/gesture_list.h"
#include "gui/combos/tables.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/menu_item.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/menus.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "model/clip/audio_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include <algorithm>
#include <cstring>
#include <span>
#include <string_view>

using deluge::gui::combos::Gesture;
using deluge::gui::combos::Gestures;
using deluge::gui::combos::Held;
using deluge::gui::combos::kNoButton;
using deluge::gui::combos::Shortcut;
using deluge::hid::display::oled_canvas::Canvas;
namespace button = deluge::hid::button;

PLACE_SDRAM_BSS CommandSearchUI commandSearchUI{};

namespace {

// ---- Matching ----

char lower(char c) {
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
}

bool startsWithAt(std::string_view text, size_t pos, std::string_view token) {
	if (pos + token.size() > text.size()) {
		return false;
	}
	for (size_t i = 0; i < token.size(); i++) {
		if (lower(text[pos + i]) != lower(token[i])) {
			return false;
		}
	}
	return true;
}

bool isWordStart(std::string_view text, size_t pos) {
	return pos == 0 || text[pos - 1] == ' ' || text[pos - 1] == ',' || text[pos - 1] == '-';
}

/// Whether `token` starts `text` at `pos` with at most one typo: a wrong, missing, extra or swapped letter
bool startsWithAtOneTypo(std::string_view text, size_t pos, std::string_view token) {
	size_t i = 0;
	while (i < token.size() && pos + i < text.size() && lower(text[pos + i]) == lower(token[i])) {
		i++;
	}
	if (i == token.size()) {
		return true;
	}
	size_t j = pos + i; // First difference: token[i] vs text[j]
	auto rest = [&](size_t tokenFrom, size_t textFrom) {
		return tokenFrom >= token.size() || startsWithAt(text, textFrom, token.substr(tokenFrom));
	};
	bool swapped = i + 1 < token.size() && j + 1 < text.size() && lower(text[j]) == lower(token[i + 1])
	               && lower(text[j + 1]) == lower(token[i]) && rest(i + 2, j + 2);
	return rest(i + 1, j + 1) || rest(i + 1, j) || rest(i, j + 1) || swapped;
}

/// How well one typed word matches: 0 best ... 5 worst, -1 no match
int32_t tokenScore(std::string_view name, std::string_view keywords, std::string_view token, bool typos) {
	if (startsWithAt(name, 0, token)) {
		return 0;
	}
	bool inName = false;
	for (size_t pos = 1; pos < name.size(); pos++) {
		if (startsWithAt(name, pos, token)) {
			if (isWordStart(name, pos)) {
				return 1;
			}
			inName = true;
		}
	}
	bool inKeywords = false;
	for (size_t pos = 0; pos < keywords.size(); pos++) {
		if (startsWithAt(keywords, pos, token)) {
			if (isWordStart(keywords, pos)) {
				return 2;
			}
			inKeywords = true;
		}
	}
	if (inName) {
		return 3;
	}
	if (inKeywords) {
		return 4; // Inside a keyword: "sample" finds "resample"
	}
	// A typo, in words long enough that one wrong letter still says which word was meant
	if (typos && token.size() >= 4) {
		for (std::string_view text : {name, keywords}) {
			for (size_t pos = 0; pos < text.size(); pos++) {
				if (isWordStart(text, pos) && startsWithAtOneTypo(text, pos, token)) {
					return 5;
				}
			}
		}
	}
	return -1;
}

/// Every typed word has to match somewhere; the total says how well. -1: no match.
int32_t matchScore(std::string_view name, std::string_view keywords, std::string_view query, bool typos) {
	int32_t total = 0;
	size_t start = 0;
	while (start < query.size()) {
		size_t end = query.find(' ', start);
		if (end == std::string_view::npos) {
			end = query.size();
		}
		if (end > start) {
			int32_t score = tokenScore(name, keywords, query.substr(start, end - start), typos);
			if (score < 0) {
				return -1;
			}
			total += score;
		}
		start = end + 1;
	}
	return total;
}

// What the view command search was opened from has: its combos, its gestures, and whether Shift + pad opens params
struct Sources {
	std::array<std::span<const Shortcut>, 3> shortcuts{};
	std::array<Gestures, 6> gestures{};
	bool params = false;
};

Sources sourcesHere() {
	namespace c = deluge::gui::combos;
	RootUI* root = getRootUI();
	Sources sources;
	sources.shortcuts[0] = View::shortcuts();
	sources.gestures[0] = c::globalGestures();
	sources.gestures[1] = c::viewGestures();
	if (root == &instrumentClipView) {
		sources.shortcuts[1] = InstrumentClipView::shortcuts();
		sources.shortcuts[2] = InstrumentClipMinder::shortcuts();
		sources.gestures[2] = c::timelineGestures();
		sources.gestures[3] = c::clipGestures();
		sources.gestures[4] = c::instrumentClipGestures();
		sources.params = true;
	}
	else if (root == &automationView) {
		// Arranger automation has no clip of its own: the current clip is just whichever was last entered
		if (!automationView.onArrangerView && currentInstrumentClip()) {
			sources.shortcuts[1] = InstrumentClipMinder::shortcuts();
		}
		sources.gestures[2] = c::timelineGestures();
		sources.gestures[3] = c::automationGestures();
	}
	else if (root == &keyboardScreen) {
		sources.shortcuts[1] = InstrumentClipMinder::shortcuts();
		sources.gestures[2] = c::keyboardGestures();
		sources.params = true;
	}
	else if (root == &audioClipView) {
		sources.gestures[2] = c::timelineGestures();
		sources.gestures[3] = c::clipGestures();
		sources.gestures[4] = c::audioClipGestures();
		sources.params = true;
	}
	else if (root == &sessionView) {
		sources.gestures[2] = c::timelineGestures();
		sources.gestures[3] = c::sessionGestures();
	}
	else if (root == &arrangerView) {
		sources.gestures[2] = c::timelineGestures();
		sources.gestures[3] = c::arrangerGestures();
	}
	else if (root == &performanceView) {
		sources.gestures[2] = c::performanceGestures();
	}
	return sources;
}

/// Case-insensitive, for listing alphabetically
int32_t compareNames(std::string_view a, std::string_view b) {
	for (size_t i = 0; i < a.size() && i < b.size(); i++) {
		if (lower(a[i]) != lower(b[i])) {
			return lower(a[i]) < lower(b[i]) ? -1 : 1;
		}
	}
	return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

using MenuChain = std::span<deluge::gui::menu_item::HorizontalMenu* const>;

/// The horizontal menus params are grouped in for what's being edited
MenuChain paramMenus(bool audio, bool affectEntire) {
	return SoundEditor::horizontalMenusChainForClip(audio, affectEntire);
}

/// The menu a param shortcut's item sits in ("Reverb" for "Time")
std::string_view parentTitle(MenuItem* item, MenuChain chain) {
	for (deluge::gui::menu_item::HorizontalMenu* menu : chain) {
		if (deluge::gui::menu_item::HorizontalMenu* found = menu->menuWithItem(item)) {
			return found->getTitle();
		}
	}
	return {};
}

/// Some titles are only filled in once their menu has been open ("Samp1 mode"): the plain name does until then
std::string_view paramName(MenuItem* item) {
	std::string_view title = item->getTitle();
	return title.empty() ? item->getName() : title;
}

MenuItem* const kComingSoon = reinterpret_cast<MenuItem*>(0xFFFFFFFF); // menus.cpp's comingSoonMenu

bool isAvailable(Shortcut const& shortcut) {
	return shortcut.available == nullptr || shortcut.available();
}

bool applies(Gesture const& gesture) {
	return gesture.applies == nullptr || gesture.applies();
}

deluge::hid::Button heldButton(Held held) {
	switch (held) {
	case Held::SAVE:
		return button::SAVE;
	case Held::LOAD:
		return button::LOAD;
	case Held::SHIFT:
		return button::SHIFT;
	case Held::LEARN:
	default:
		return button::LEARN;
	}
}

// ---- Drawing ----

constexpr int32_t kTop = OLED_MAIN_TOPMOST_PIXEL;
constexpr int32_t kRight = OLED_MAIN_WIDTH_PIXELS - 1;
constexpr int32_t kNameY = kTop + 13;
constexpr int32_t kComboCentreY = kTop + 32;
constexpr int32_t kArrowX = kRight - 4; // Centre of the ▲▼ next to the name
constexpr int32_t kNameAreaWidth = kArrowX - 5;
// Buttons are shown as key caps with what's printed on the panel, encoders with what to do to them ("PUSH GOLD KNOB").
// Words beat icons here: a drawn knob doesn't say which one. Too wide for the screen: the small font.
struct KeyStyle {
	int32_t textWidth;
	int32_t textHeight;
	int32_t padding;
	int32_t gap; // Either side of a "+"
};
constexpr KeyStyle kNormalKeys{kTextSpacingX, kTextSpacingY, 3, 3};
constexpr KeyStyle kSmallKeys{kTextSmallSpacingX, kTextSmallSizeY, 2, 1};

int32_t textWidth(Canvas& canvas, std::string_view text, KeyStyle const& style) {
	char buffer[24];
	buffer[text.copy(buffer, sizeof(buffer) - 1)] = 0;
	return canvas.getStringWidthInPixels(buffer, style.textHeight);
}

int32_t partWidth(Canvas& canvas, std::string_view label, KeyStyle const& style) {
	return textWidth(canvas, label, style) + 2 * style.padding;
}

void drawTriangle(Canvas& canvas, int32_t tipX, int32_t tipY, int32_t dx, int32_t dy, int32_t size = 3) {
	// A triangle `size` rows (or columns) deep, pointing in (dx, dy), with its tip at (tipX, tipY)
	for (int32_t i = 0; i < size; i++) {
		for (int32_t j = -i; j <= i; j++) {
			if (dx != 0) {
				canvas.drawPixel(tipX - dx * i, tipY + j);
			}
			else {
				canvas.drawPixel(tipX + j, tipY - dy * i);
			}
		}
	}
}

int32_t drawPart(Canvas& canvas, std::string_view label, int32_t x, int32_t centreY, KeyStyle const& style) {
	int32_t width = partWidth(canvas, label, style);
	int32_t halfHeight = style.textHeight / 2 + 2;
	canvas.drawRectangleRounded(x, centreY - halfHeight, x + width - 1, centreY + halfHeight);
	canvas.drawString(label, x + style.padding, centreY - style.textHeight / 2, style.textWidth, style.textHeight);
	return width;
}

// A result's combo as key cap labels: what to hold, then what to press or turn. Params end with their pad.
struct ComboLabels {
	std::array<std::string_view, 4> parts;
	size_t numParts = 0;
	char inputBuffer[24];
	void add(std::string_view label) { parts[numParts++] = label; }
};

// Fills in `labels`, which may point into its own buffer - so it isn't returned by value
// With `drawingPads`, a gesture on one particular pad leaves it out: it's drawn on a grid after the labels
void labelsOf(ComboLabels& labels, Shortcut const* combo, Gesture const* gesture, bool param, bool drawingPads) {
	using deluge::gui::combos::buttonName;
	if (param) {
		labels.add(buttonName(button::SHIFT));
	}
	else if (combo != nullptr) {
		labels.add(buttonName(heldButton(combo->held)));
		if (combo->with != kNoButton) {
			labels.add(buttonName(combo->with));
		}
		labels.add(buttonName(combo->trigger));
	}
	else {
		if (gesture->hold != kNoButton) {
			labels.add(buttonName(gesture->hold));
		}
		if (gesture->hold2 != kNoButton) {
			labels.add(buttonName(gesture->hold2));
		}
		if (gesture->padX < 0 || !drawingPads) {
			labels.add(deluge::gui::combos::inputName(gesture->input, gesture->action, labels.inputBuffer));
		}
	}
}

// The main pads, with the one to press marked: rows go up from the bottom like on the Deluge
constexpr int32_t kPadPitch = 2;
constexpr int32_t kPadGridWidth = kDisplayWidth * kPadPitch + 3;
constexpr int32_t kPadGridHeight = kDisplayHeight * kPadPitch + 3;

void drawPadGrid(Canvas& canvas, int32_t x, int32_t centreY, int32_t padX, int32_t padY) {
	int32_t top = centreY - kPadGridHeight / 2;
	canvas.drawRectangleRounded(x, top, x + kPadGridWidth - 1, top + kPadGridHeight - 1);
	auto padPixel = [&](int32_t px, int32_t py) {
		return std::pair{x + 2 + px * kPadPitch, top + 2 + (kDisplayHeight - 1 - py) * kPadPitch};
	};
	for (int32_t py = 0; py < kDisplayHeight; py++) {
		for (int32_t px = 0; px < kDisplayWidth; px++) {
			if (std::abs(px - padX) > 1 || std::abs(py - padY) > 1) {
				auto [dotX, dotY] = padPixel(px, py);
				canvas.drawPixel(dotX, dotY);
			}
		}
	}
	auto [centreX, centreYPad] = padPixel(padX, padY);
	canvas.drawRectangle(centreX - 1, centreYPad - 1, centreX + 1, centreYPad + 1);
	canvas.drawPixel(centreX, centreYPad);
}

} // namespace

CommandSearchUI::CommandSearchUI() : QwertyUI() {
	title = "Search";
	oledShowsUIUnderneath = false;
}

bool CommandSearchUI::canOpen() {
	RootUI* root = getRootUI();
	return display->haveOLED() && getCurrentUI() == root
	       && (root == &instrumentClipView || root == &automationView || root == &keyboardScreen
	           || root == &audioClipView || root == &sessionView || root == &arrangerView || root == &performanceView);
}

bool CommandSearchUI::opened() {
	if (!QwertyUI::opened()) {
		return false;
	}
	scrollPosHorizontal = 0;
	collectCandidates();
	level_ = Level::TOPICS;
	topic_ = 0;
	searching_ = false;
	buildTopics(); // Nothing typed yet
	drawKeys();
	renderUIsForOled();
	return true;
}

void CommandSearchUI::addCandidate(Result const& result, std::string_view name, std::string_view keywords,
                                   Category category, Where where) {
	if (numCandidates_ == kMaxResults) {
		return;
	}
	for (size_t i = 0; i < numCandidates_; i++) {
		Candidate const& other = candidates_[i];
		bool sameParam = result.param != nullptr && other.result.param == result.param;
		bool sameCombo = result.combo != nullptr && other.result.combo != nullptr && name == other.name;
		bool sameGesture = result.gesture != nullptr && other.result.gesture == result.gesture;
		if (sameParam || sameCombo || sameGesture) {
			return; // The same action from another pad or button (e.g. either gold knob)
		}
	}
	if (name.empty()) {
		return; // Nothing to find it by
	}
	Candidate& candidate = candidates_[numCandidates_++];
	candidate.result = result;
	candidate.name[name.copy(candidate.name, sizeof(candidate.name) - 1)] = 0;
	candidate.keywords = keywords;
	candidate.category = category;
	candidate.where = where;
}

bool CommandSearchUI::haveActionCalled(std::string_view name) const {
	for (size_t i = 0; i < numCandidates_; i++) {
		if (candidates_[i].result.param == nullptr && name == candidates_[i].name) {
			return true;
		}
	}
	return false;
}

void CommandSearchUI::collectCandidates() {
	namespace c = deluge::gui::combos;
	numCandidates_ = 0;
	Sources sources = sourcesHere();

	auto add = [&](Shortcut const& shortcut, Where where) {
		addCandidate({.combo = &shortcut}, deluge::l10n::getView(shortcut.name),
		             shortcut.keywords ? shortcut.keywords : "", shortcut.category, where);
	};
	auto addGesture = [&](Gesture const* gesture, Where where) {
		addCandidate({.gesture = gesture}, deluge::l10n::getView(gesture->name),
		             gesture->keywords ? gesture->keywords : "", gesture->category, where);
	};

	// What works here and now
	for (std::span<const Shortcut> table : sources.shortcuts) {
		for (Shortcut const& shortcut : table) {
			if (isAvailable(shortcut)) {
				add(shortcut, Where::HERE);
			}
		}
	}
	for (Gestures table : sources.gestures) {
		for (Gesture const* gesture : table) {
			if (applies(*gesture)) {
				addGesture(gesture, Where::HERE);
			}
		}
	}
	if (sources.params) {
		AudioEngine::routineWithClusterLoading(); // Main loop: let audio render between the lists
		collectParams();
	}

	AudioEngine::routineWithClusterLoading(); // Each of these passes is a few ms in a debug build

	// This view's actions that don't apply now, unless one called the same does (the same thing on another button)
	for (std::span<const Shortcut> table : sources.shortcuts) {
		for (Shortcut const& shortcut : table) {
			if (!isAvailable(shortcut) && !haveActionCalled(deluge::l10n::getView(shortcut.name))) {
				add(shortcut, Where::NOT_NOW);
			}
		}
	}
	for (Gestures table : sources.gestures) {
		for (Gesture const* gesture : table) {
			// Which of the PLAY variants starts from where is a setting, not something to do: only list the one that
			// applies
			namespace g = c::gesture;
			auto a = gesture->applies;
			bool playSetting = a == g::applies_restartx || a == g::applies_restartcross || a == g::applies_fromscreenx
			                   || a == g::applies_fromstartx || a == g::applies_fromscreencross
			                   || a == g::applies_fromstartcross;
			if (!applies(*gesture) && !playSetting && !haveActionCalled(deluge::l10n::getView(gesture->name))) {
				addGesture(gesture, Where::NOT_NOW);
			}
		}
	}

	AudioEngine::routineWithClusterLoading();

	// Other views' actions, so browsing shows everything there is. Their conditions aren't asked: they're about a view
	// that isn't open.
	auto isHere = [&](void const* table) {
		for (std::span<const Shortcut> here : sources.shortcuts) {
			if (here.data() == table) {
				return true;
			}
		}
		for (Gestures here : sources.gestures) {
			if (here.data() == table) {
				return true;
			}
		}
		return false;
	};
	struct ShortcutTable {
		std::span<const Shortcut> table;
		Where where;
	};
	for (ShortcutTable other : {ShortcutTable{InstrumentClipView::shortcuts(), Where::CLIP_VIEW},
	                            ShortcutTable{InstrumentClipMinder::shortcuts(), Where::CLIP_VIEW}}) {
		if (!isHere(other.table.data())) {
			for (Shortcut const& shortcut : other.table) {
				if (!haveActionCalled(deluge::l10n::getView(shortcut.name))) {
					add(shortcut, other.where);
				}
			}
		}
	}
	struct GestureTable {
		Gestures table;
		Where where;
	};
	for (GestureTable other : {
	         GestureTable{c::instrumentClipGestures(), Where::CLIP_VIEW},
	         GestureTable{c::clipGestures(), Where::CLIP_VIEW},
	         GestureTable{c::timelineGestures(), Where::CLIP_VIEW},
	         GestureTable{c::keyboardGestures(), Where::KEYBOARD},
	         GestureTable{c::automationGestures(), Where::AUTOMATION},
	         GestureTable{c::audioClipGestures(), Where::AUDIO_CLIP},
	         GestureTable{c::sessionGestures(), Where::SONG},
	         GestureTable{c::arrangerGestures(), Where::ARRANGER},
	         GestureTable{c::performanceGestures(), Where::PERFORMANCE},
	     }) {
		if (!isHere(other.table.data())) {
			AudioEngine::routineWithClusterLoading();
			for (Gesture const* gesture : other.table) {
				if (!haveActionCalled(deluge::l10n::getView(gesture->name))) {
					addGesture(gesture, other.where);
				}
			}
		}
	}
}

void CommandSearchUI::collectParams() {
	// Shift + pad shortcuts, as the Shift overlay shows them for this clip
	size_t firstParam = numCandidates_;
	auto clip = currentClip();
	if (!clip) {
		return; // The params of a clip (sources.params is only set in clip views)
	}
	bool audio = (*clip).type == ClipType::AUDIO;
	ModControllableAudio* target = audio ? static_cast<ModControllableAudio*>((*clip).output->toModControllable())
	                                     : instrumentClipView.getModControllableAudioOrNone();
	bool affectEntire = !audio && SoundEditor::shouldEditKitAffectEntire();
	bool kit = currentOutputType() == OutputType::KIT;
	MenuChain menus = paramMenus(audio, affectEntire);

	// Param names and relevance read the sound editor's current sound (a filter's "Drive" is "FM" in some modes).
	// That's whatever was edited last - maybe nothing yet, or something deleted since - so point it at this clip's.
	Sound* const previousSound = soundEditor.currentSound;
	ModControllableAudio* const previousModControllable = soundEditor.currentModControllable;
	bool targetIsSound = target != nullptr && (currentOutputType() == OutputType::SYNTH || (kit && !affectEntire));
	Sound* const targetSound = targetIsSound ? static_cast<Sound*>(target) : nullptr;
	auto pointEditorAt = [&](ModControllableAudio* modControllable, Sound* sound) {
		soundEditor.currentModControllable = modControllable;
		soundEditor.currentSound = sound;
	};
	pointEditorAt(target, targetSound);

	for (int8_t x = 0; x < kDisplayWidth; x++) {
		// This all happens in the main loop, so let audio render now and then, with the editor as it was
		if (x > 0 && x % 4 == 0) {
			pointEditorAt(previousModControllable, previousSound);
			AudioEngine::routineWithClusterLoading();
			pointEditorAt(target, targetSound);
		}
		for (int8_t y = 0; y < kDisplayHeight; y++) {
			auto [item, isSound] = SoundEditor::get_basic_shortcut_action(x, y, affectEntire);
			MenuItem* secondLayer = nullptr;
			if (isSound) {
				// The right two columns patch mod sources rather than open a param, apart from the randomizer
				if (!(x < 14 || (x == 14 && y < 5) || (x == 15 && y >= 1 && y <= 3))) {
					item = nullptr;
				}
				if (kit && item == &editNameMenu) {
					item = &drumNameEditMenu;
				}
				secondLayer = paramShortcutsForSoundsSecondLayer[x][y];
			}
			// The menu it's in ("Reverb") finds it too
			if (item != kComingSoon && SoundEditor::shortcutIsRelevant(target, item, x)) {
				addCandidate({.param = item, .x = x, .y = y}, paramName(item), parentTitle(item, menus),
				             Category::PARAMS, Where::HERE);
			}
			if (SoundEditor::shortcutIsRelevant(target, secondLayer, x)) {
				addCandidate({.param = secondLayer, .x = x, .y = y, .secondLayer = true}, paramName(secondLayer),
				             parentTitle(secondLayer, menus), Category::PARAMS, Where::HERE);
			}
		}
	}

	pointEditorAt(previousModControllable, previousSound);

	// Params called the same (each filter's "Drive") get their menu's name in front
	std::array<bool, kMaxResults> shared{};
	for (size_t i = firstParam; i < numCandidates_; i++) {
		for (size_t j = i + 1; j < numCandidates_; j++) {
			if (strcmp(candidates_[i].name, candidates_[j].name) == 0) {
				shared[i] = shared[j] = true;
			}
		}
	}
	for (size_t i = firstParam; i < numCandidates_; i++) {
		Candidate& candidate = candidates_[i];
		if (shared[i] && !candidate.keywords.empty()) {
			char title[sizeof(candidate.name)];
			strcpy(title, candidate.name);
			size_t n = candidate.keywords.copy(candidate.name, sizeof(candidate.name) - 2);
			candidate.name[n++] = ' ';
			candidate.name[n + std::string_view(title).copy(candidate.name + n, sizeof(candidate.name) - 1 - n)] = 0;
		}
	}
}

void CommandSearchUI::search() {
	std::string_view query = enteredText.get();
	numResults_ = 0;
	selected_ = 0;

	// Typos only when nothing matches as typed: checking every word for one is most of the time a search takes
	for (bool typos : {false, true}) {
		for (size_t i = 0; i < numCandidates_; i++) {
			Candidate const& candidate = candidates_[i];
			int32_t score = matchScore(candidate.name, candidate.keywords, query, typos);
			if (score >= 0) {
				// What works here first, then what doesn't now, then other views' - however well those match
				score += candidate.where == Where::HERE ? 0 : candidate.where == Where::NOT_NOW ? 100 : 200;
				scores_[i] = score;
				results_[numResults_++] = static_cast<uint16_t>(i);
			}
		}
		if (numResults_ > 0) {
			break;
		}
	}

	// Best match first, then alphabetically
	std::sort(results_.begin(), results_.begin() + numResults_, [this](uint16_t a, uint16_t b) {
		if (scores_[a] != scores_[b]) {
			return scores_[a] < scores_[b];
		}
		return compareNames(candidates_[a].name, candidates_[b].name) < 0;
	});
}

bool CommandSearchUI::browsing() const {
	return enteredText.isEmpty();
}

void CommandSearchUI::buildTopics() {
	std::array<uint16_t, kNumTopics> counts{};
	for (size_t i = 0; i < numCandidates_; i++) {
		counts[static_cast<size_t>(candidates_[i].category)]++;
	}
	size_t numRecent = 0;
	for (Result const& recent : recent_) {
		for (size_t i = 0; i < numCandidates_ && !recent.empty(); i++) {
			if (candidates_[i].result == recent) {
				numRecent++;
				break;
			}
		}
	}
	numTopics_ = 0;
	if (numRecent > 0) {
		topics_[numTopics_] = Category::NONE;
		topicCounts_[numTopics_++] = numRecent;
	}
	for (size_t c = 1; c < kNumTopics; c++) {
		if (counts[c] > 0) {
			topics_[numTopics_] = static_cast<Category>(c);
			topicCounts_[numTopics_++] = counts[c];
		}
	}
	topic_ = std::min(topic_, numTopics_ > 0 ? numTopics_ - 1 : 0);
}

void CommandSearchUI::buildGroups() {
	// Sound params by the menu they're in. Ones in no menu go last, as "Other".
	numGroups_ = 0;
	for (size_t i = 0; i < numCandidates_; i++) {
		if (candidates_[i].category != Category::PARAMS) {
			continue;
		}
		size_t g = 0;
		while (g < numGroups_ && candidates_[groups_[g]].keywords != candidates_[i].keywords) {
			g++;
		}
		if (g == numGroups_) {
			if (numGroups_ == kMaxGroups) {
				continue;
			}
			groups_[numGroups_] = static_cast<uint16_t>(i);
			groupCounts_[numGroups_++] = 0;
		}
		groupCounts_[g]++;
	}
	// Sort both arrays together; a few dozen groups, so insertion sort
	for (size_t i = 1; i < numGroups_; i++) {
		for (size_t j = i; j > 0; j--) {
			std::string_view a = candidates_[groups_[j - 1]].keywords;
			std::string_view b = candidates_[groups_[j]].keywords;
			bool inOrder = b.empty() || (!a.empty() && compareNames(a, b) <= 0);
			if (inOrder) {
				break;
			}
			std::swap(groups_[j - 1], groups_[j]);
			std::swap(groupCounts_[j - 1], groupCounts_[j]);
		}
	}
	group_ = std::min(group_, numGroups_ > 0 ? numGroups_ - 1 : 0);
}

void CommandSearchUI::buildEntries() {
	numResults_ = 0;
	selected_ = 0;
	if (numTopics_ == 0) {
		return;
	}
	Category category = topics_[topic_];
	if (category == Category::NONE) {
		// Recently used, most recent first
		for (Result const& recent : recent_) {
			for (size_t i = 0; i < numCandidates_ && !recent.empty(); i++) {
				if (candidates_[i].result == recent) {
					results_[numResults_++] = static_cast<uint16_t>(i);
					break;
				}
			}
		}
		return;
	}
	std::string_view group =
	    (category == Category::PARAMS && numGroups_ > 0) ? candidates_[groups_[group_]].keywords : std::string_view{};
	for (size_t i = 0; i < numCandidates_; i++) {
		Candidate const& candidate = candidates_[i];
		if (candidate.category == category && (category != Category::PARAMS || candidate.keywords == group)) {
			results_[numResults_++] = static_cast<uint16_t>(i);
		}
	}
	// What works here first, then the rest by where it works; alphabetically within each
	std::sort(results_.begin(), results_.begin() + numResults_, [this](uint16_t a, uint16_t b) {
		if (candidates_[a].where != candidates_[b].where) {
			return candidates_[a].where < candidates_[b].where;
		}
		return compareNames(candidates_[a].name, candidates_[b].name) < 0;
	});
}

std::string_view CommandSearchUI::topicName(size_t topic) const {
	using enum deluge::l10n::String;
	Category category = topics_[topic];
	return deluge::l10n::getView(category == Category::NONE ? STRING_FOR_COMMAND_SEARCH_RECENT
	                                                        : deluge::gui::combos::categoryName(category));
}

std::string_view CommandSearchUI::groupName(size_t group) const {
	std::string_view name = candidates_[groups_[group]].keywords;
	return name.empty() ? deluge::l10n::getView(deluge::l10n::String::STRING_FOR_COMMAND_SEARCH_GROUP_OTHER) : name;
}

void CommandSearchUI::enterSelected() {
	if (!browsing() || level_ == Level::CARD) {
		runSelected();
		return;
	}
	switch (level_) {
	case Level::TOPICS:
		if (numTopics_ == 0) {
			return;
		}
		if (topics_[topic_] == Category::PARAMS) {
			group_ = 0;
			buildGroups();
			level_ = Level::GROUPS;
		}
		else {
			buildEntries();
			level_ = Level::ENTRIES;
		}
		break;
	case Level::GROUPS:
		buildEntries();
		level_ = Level::ENTRIES;
		break;
	case Level::ENTRIES:
		if (numResults_ > 0 && topics_[topic_] == Category::NONE) {
			runSelected(); // Recently used: already seen, so straight away
			return;
		}
		if (numResults_ > 0) {
			level_ = Level::CARD;
		}
		break;
	default:
		break;
	}
	renderUIsForOled();
}

void CommandSearchUI::goBack() {
	if (!browsing()) {
		enteredText.clear();
		enteredTextEditPos = 0;
		level_ = Level::TOPICS;
		displayText();
		return;
	}
	switch (level_) {
	case Level::CARD:
		level_ = Level::ENTRIES;
		break;
	case Level::ENTRIES:
		level_ = (numTopics_ > 0 && topics_[topic_] == Category::PARAMS) ? Level::GROUPS : Level::TOPICS;
		break;
	case Level::GROUPS:
		level_ = Level::TOPICS;
		break;
	case Level::TOPICS:
		exit();
		return;
	}
	renderUIsForOled();
}

void CommandSearchUI::displayText(bool blinkImmediately) {
	// The text may have changed. Just emptied: back to the topics. Still empty: stay where the browsing was.
	if (!browsing()) {
		search();
	}
	else if (searching_) {
		level_ = Level::TOPICS;
		buildTopics();
	}
	searching_ = !browsing();
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		QwertyUI::displayText(blinkImmediately);
	}
}

namespace {

/// A short tag for where an action works, by CommandSearchUI::Where
deluge::l10n::String whereName(uint8_t where) {
	using enum deluge::l10n::String;
	constexpr deluge::l10n::String kNames[] = {
	    STRING_FOR_COMMAND_SEARCH_NOT_NOW,        // HERE: not shown
	    STRING_FOR_COMMAND_SEARCH_NOT_NOW,        // NOT_NOW
	    STRING_FOR_COMMAND_SEARCH_IN_CLIP,        // CLIP_VIEW
	    STRING_FOR_COMMAND_SEARCH_IN_AUDIO_CLIP,  // AUDIO_CLIP
	    STRING_FOR_COMMAND_SEARCH_IN_AUTOMATION,  // AUTOMATION
	    STRING_FOR_COMMAND_SEARCH_IN_KEYBOARD,    // KEYBOARD
	    STRING_FOR_COMMAND_SEARCH_IN_SONG,        // SONG
	    STRING_FOR_COMMAND_SEARCH_IN_ARRANGER,    // ARRANGER
	    STRING_FOR_COMMAND_SEARCH_IN_PERFORMANCE, // PERFORMANCE
	};
	return kNames[std::min<size_t>(where, std::size(kNames) - 1)];
}

/// A number, for counts and the "12/40" counter
std::string_view numberText(char* buffer, size_t value) {
	size_t n = 0;
	if (value >= 100) {
		buffer[n++] = static_cast<char>('0' + value / 100 % 10);
	}
	if (value >= 10) {
		buffer[n++] = static_cast<char>('0' + value / 10 % 10);
	}
	buffer[n++] = static_cast<char>('0' + value % 10);
	buffer[n] = 0;
	return {buffer, n};
}

int32_t smallWidth(Canvas& canvas, std::string_view text) {
	return text.empty() ? 0 : textWidth(canvas, text, kSmallKeys);
}

/// Small text, right-aligned to `right`; returns where it starts
int32_t drawSmallRight(Canvas& canvas, std::string_view text, int32_t right, int32_t y) {
	char buffer[24];
	buffer[text.copy(buffer, sizeof(buffer) - 1)] = 0;
	int32_t left = right - smallWidth(canvas, text);
	canvas.drawString(buffer, left, y, kTextSmallSpacingX, kTextSmallSizeY);
	return left;
}

// Lists: three lines below the header, like the menus
constexpr int32_t kListTop = kTop + 12;
constexpr size_t kListRows = 3;

} // namespace

void CommandSearchUI::renderHeader(Canvas& canvas, std::string_view title, std::string_view tag, TagStyle tagStyle,
                                   size_t position, size_t count) {
	// Right: how far through the list we are, and where/how the action works. Left: what's typed, or where we are.
	int32_t right = kRight - 1;
	if (count > 0) {
		char buffer[12];
		size_t n = numberText(buffer, position).size();
		buffer[n++] = '/';
		numberText(buffer + n, count);
		right = drawSmallRight(canvas, buffer, right, kTop + 2) - 5;
	}
	if (!tag.empty() && tagStyle != TagStyle::NONE) {
		int32_t left = drawSmallRight(canvas, tag, right, kTop + 2);
		if (tagStyle == TagStyle::RUN) {
			canvas.invertArea(left - 2, right - left + 4, kTop, kTop + 8);
			right = left - 6;
		}
		else if (tagStyle == TagStyle::HINT) {
			canvas.drawRectangle(left - 2, kTop, right + 1, kTop + 8);
			right = left - 6;
		}
		else {
			right = left - 5;
		}
	}
	if (title.empty()) {
		drawTextForOLEDEditing(3, std::min<int32_t>(right, kRight - 24), kTop, 15, canvas);
		if (enteredText.isEmpty()) {
			canvas.drawString(deluge::l10n::get(deluge::l10n::String::STRING_FOR_COMMAND_SEARCH_HINT),
			                  3 + kTextSpacingX + 3, kTop + 2, kTextSmallSpacingX, kTextSmallSizeY, 0, right);
		}
	}
	else {
		canvas.drawString(title, 3, kTop + 1, kTextSpacingX, kTextSpacingY, 0, right);
	}
	for (int32_t x = 0; x <= kRight; x += 2) {
		canvas.drawPixel(x, kTop + 10);
	}
}

void CommandSearchUI::renderOLED(Canvas& canvas) {
	canvas.clearAreaExact(0, kTop, kRight, OLED_MAIN_HEIGHT_PIXELS - 1);
	if (!browsing() || level_ == Level::CARD) {
		renderCard(canvas);
	}
	else {
		renderList(canvas);
	}
}

void CommandSearchUI::renderList(Canvas& canvas) {
	// Topics, a topic's groups, or its entries - each line with something small on the right: a count, or where the
	// action works when it isn't here
	size_t count;
	size_t selected;
	std::string_view title;
	switch (level_) {
	case Level::TOPICS:
		count = numTopics_;
		selected = topic_;
		break;
	case Level::GROUPS:
		count = numGroups_;
		selected = group_;
		title = topicName(topic_);
		break;
	default:
		count = numResults_;
		selected = selected_;
		title = topics_[topic_] == Category::PARAMS ? groupName(group_) : topicName(topic_);
		break;
	}
	renderHeader(canvas, title, {}, TagStyle::NONE, selected + 1, count);

	if (count == 0) {
		canvas.drawStringCentred(deluge::l10n::get(deluge::l10n::String::STRING_FOR_COMMAND_SEARCH_NO_MATCH),
		                         kNameY + 2, kTextSpacingX, kTextSpacingY);
		return;
	}

	// The selection stays on the middle line, except at the ends
	size_t first = selected > 0 ? selected - 1 : 0;
	first = count > kListRows ? std::min(first, count - kListRows) : 0;

	for (size_t row = 0; row < kListRows && first + row < count; row++) {
		size_t i = first + row;
		int32_t y = kListTop + static_cast<int32_t>(row) * kTextSpacingY;
		std::string_view name;
		std::string_view side;
		char number[6];
		switch (level_) {
		case Level::TOPICS:
			name = topicName(i);
			side = numberText(number, topicCounts_[i]);
			break;
		case Level::GROUPS:
			name = groupName(i);
			side = numberText(number, groupCounts_[i]);
			break;
		default: {
			Candidate const& candidate = candidates_[results_[i]];
			name = candidate.name;
			if (candidate.where != Where::HERE) {
				side = deluge::l10n::getView(whereName(static_cast<uint8_t>(candidate.where)));
			}
			break;
		}
		}

		int32_t endX = kRight;
		if (!side.empty()) {
			endX = drawSmallRight(canvas, side, kRight - 1, y + 2) - 4;
		}
		canvas.drawString(name, 4, y, kTextSpacingX, kTextSpacingY, 0, endX);
		if (i == selected) {
			canvas.invertLeftEdgeForMenuHighlighting(0, OLED_MAIN_WIDTH_PIXELS, y, y + 8);
			deluge::hid::display::OLED::setupSideScroller(0, name, 4, endX, y, y + 8, kTextSpacingX, kTextSpacingY,
			                                              true);
		}
	}
}

void CommandSearchUI::renderCard(Canvas& canvas) {
	// Header: browsing, the topic it's in; searching, what's typed
	std::string_view title;
	if (browsing()) {
		title = topics_[topic_] == Category::PARAMS ? groupName(group_) : topicName(topic_);
	}
	std::string_view tag;
	TagStyle tagStyle = TagStyle::NONE;
	if (numResults_ > 0) {
		Candidate const& cur = candidates_[results_[selected_]];
		if (cur.where != Where::HERE) {
			tag = deluge::l10n::getView(whereName(static_cast<uint8_t>(cur.where)));
			tagStyle = TagStyle::OTHER_VIEW;
		}
		else {
			bool runnable = (cur.result.param != nullptr)
			                || (cur.result.combo != nullptr && isAvailable(*cur.result.combo))
			                || (cur.result.gesture != nullptr && cur.result.gesture->run != nullptr
			                    && applies(*cur.result.gesture));
			if (runnable) {
				tag = "RUN";
				tagStyle = TagStyle::RUN;
			}
			else {
				tag = "HINT";
				tagStyle = TagStyle::HINT;
			}
		}
	}
	renderHeader(canvas, title, tag, tagStyle, selected_ + 1, numResults_);

	if (numResults_ == 0) {
		canvas.drawStringCentred(deluge::l10n::get(deluge::l10n::String::STRING_FOR_COMMAND_SEARCH_NO_MATCH),
		                         kNameY + 2, kTextSpacingX, kTextSpacingY);
		if (!browsing()) {
			canvas.drawStringCentred("BACK:clear  SH+BACK:exit", kNameY + 16, kTextSmallSpacingX, kTextSmallSizeY);
		}
		return;
	}

	// The action: big, unless it's too long for that
	Result const& result = candidates_[results_[selected_]].result;
	char const* name = candidates_[results_[selected_]].name;
	int32_t width = canvas.getStringWidthInPixels(name, kTextTitleSizeY);
	if (width <= kNameAreaWidth) {
		canvas.drawString(name, (kNameAreaWidth - width) / 2, kNameY, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else if ((width = canvas.getStringWidthInPixels(name, kTextSpacingY)) <= kNameAreaWidth) {
		canvas.drawString(name, (kNameAreaWidth - width) / 2, kNameY + 1, kTextSpacingX, kTextSpacingY);
	}
	else {
		width = canvas.getStringWidthInPixels(name, kTextSmallSizeY);
		canvas.drawString(name, std::max<int32_t>(0, (kNameAreaWidth - width) / 2), kNameY + 3, kTextSmallSpacingX,
		                  kTextSmallSizeY, 0, kNameAreaWidth);
	}

	// More above / below: turn select
	if (selected_ > 0) {
		drawTriangle(canvas, kArrowX, kNameY, 0, -1, 4);
	}
	if (selected_ + 1 < numResults_) {
		drawTriangle(canvas, kArrowX, kNameY + 9, 0, 1, 4);
	}

	drawCombo(canvas, result, kComboCentreY);
}

void CommandSearchUI::drawCombo(Canvas& canvas, Result const& result, int32_t centreY) {
	ComboLabels labels;
	labelsOf(labels, result.combo, result.gesture, result.param != nullptr, true);
	char const* const kTwice = "x2";
	bool gesturePad = result.gesture != nullptr && result.gesture->padX >= 0;
	bool pad = result.param != nullptr || gesturePad;
	int32_t padX = gesturePad ? result.gesture->padX : result.x;
	int32_t padY = gesturePad ? result.gesture->padY : result.y;
	size_t numPluses = labels.numParts == 0 ? 0 : labels.numParts - 1 + (pad ? 1 : 0);

	auto totalWidth = [&](KeyStyle const& style) {
		int32_t total = numPluses * (textWidth(canvas, "+", style) + 2 * style.gap);
		for (size_t i = 0; i < labels.numParts; i++) {
			total += partWidth(canvas, labels.parts[i], style);
		}
		if (pad) {
			total += kPadGridWidth;
			if (result.secondLayer) {
				total += style.gap + textWidth(canvas, kTwice, style);
			}
		}
		return total;
	};
	KeyStyle const& style = totalWidth(kNormalKeys) <= OLED_MAIN_WIDTH_PIXELS ? kNormalKeys : kSmallKeys;
	int32_t plusWidth = textWidth(canvas, "+", style);

	// Wide multi-part combos (e.g. MoveCcAutomation): wrap onto two centered rows so nothing clips off-screen
	if (totalWidth(style) > OLED_MAIN_WIDTH_PIXELS && labels.numParts >= 2) {
		size_t split = labels.numParts - 1;
		int32_t row1Width = 0;
		for (size_t i = 0; i < split; i++) {
			if (i > 0) {
				row1Width += plusWidth + 2 * style.gap;
			}
			row1Width += partWidth(canvas, labels.parts[i], style);
		}
		int32_t row2Width = plusWidth + 2 * style.gap + partWidth(canvas, labels.parts[split], style);
		if (pad) {
			row2Width += plusWidth + 2 * style.gap + kPadGridWidth;
			if (result.secondLayer) {
				row2Width += style.gap + textWidth(canvas, kTwice, style);
			}
		}

		constexpr int32_t kBottom = OLED_MAIN_HEIGHT_PIXELS - 1;
		int32_t keyHalfHeight = style.textHeight / 2 + 2;
		int32_t row2HalfHeight = pad ? std::max(keyHalfHeight, kPadGridHeight / 2) : keyHalfHeight;
		constexpr int32_t kRowGap = 2; // 1 blank pixel between inclusive rounded borders
		int32_t row1Y = kTop + 28;
		int32_t row2Y = row1Y + keyHalfHeight + kRowGap + row2HalfHeight;
		if (row2Y + row2HalfHeight > kBottom) {
			int32_t overflow = (row2Y + row2HalfHeight) - kBottom;
			row2Y -= overflow;
			row1Y -= overflow;
		}
		int32_t x1 = std::max<int32_t>(0, (OLED_MAIN_WIDTH_PIXELS - row1Width) / 2);
		for (size_t i = 0; i < split; i++) {
			if (i > 0) {
				canvas.drawString("+", x1 + style.gap, row1Y - style.textHeight / 2, style.textWidth, style.textHeight);
				x1 += plusWidth + 2 * style.gap;
			}
			x1 += drawPart(canvas, labels.parts[i], x1, row1Y, style);
		}

		int32_t x2 = std::max<int32_t>(0, (OLED_MAIN_WIDTH_PIXELS - row2Width) / 2);
		canvas.drawString("+", x2 + style.gap, row2Y - style.textHeight / 2, style.textWidth, style.textHeight);
		x2 += plusWidth + 2 * style.gap;
		x2 += drawPart(canvas, labels.parts[split], x2, row2Y, style);
		if (pad) {
			canvas.drawString("+", x2 + style.gap, row2Y - style.textHeight / 2, style.textWidth, style.textHeight);
			x2 += plusWidth + 2 * style.gap;
			drawPadGrid(canvas, x2, row2Y, padX, padY);
			if (result.secondLayer) {
				canvas.drawString(kTwice, x2 + kPadGridWidth + style.gap, row2Y - style.textHeight / 2, style.textWidth,
				                  style.textHeight);
			}
		}
		return;
	}

	int32_t textY = centreY - style.textHeight / 2;

	int32_t x = std::max<int32_t>(0, (OLED_MAIN_WIDTH_PIXELS - totalWidth(style)) / 2);
	auto plus = [&] {
		canvas.drawString("+", x + style.gap, textY, style.textWidth, style.textHeight);
		x += plusWidth + 2 * style.gap;
	};
	for (size_t i = 0; i < labels.numParts; i++) {
		if (i > 0) {
			plus();
		}
		x += drawPart(canvas, labels.parts[i], x, centreY, style);
	}
	if (pad) {
		if (labels.numParts > 0) {
			plus();
		}
		drawPadGrid(canvas, x, centreY, padX, padY);
		if (result.secondLayer) {
			canvas.drawString(kTwice, x + kPadGridWidth + style.gap, textY, style.textWidth, style.textHeight);
		}
	}
}

size_t CommandSearchUI::comboText(Result const& result, char* text, size_t size) {
	ComboLabels labels;
	labelsOf(labels, result.combo, result.gesture, false, false);
	size_t n = 0;
	for (size_t i = 0; i < labels.numParts; i++) {
		if (i > 0 && n + 3 < size) {
			text[n++] = ' ';
			text[n++] = '+';
			text[n++] = ' ';
		}
		n += labels.parts[i].copy(text + n, size - 1 - n);
	}
	text[n] = 0;
	return n;
}

void CommandSearchUI::selectEncoderAction(int8_t offset) {
	if (offset == 0) {
		return;
	}
	const bool shiftHeld = Buttons::isShiftButtonPressed();
	const int32_t dir = (offset > 0) ? 1 : -1;
	const int32_t steps = std::abs(offset) * (shiftHeld ? 5 : 1);
	const bool allowWrap = (steps == 1);

	auto step = [dir, steps, allowWrap](size_t& position, size_t count) {
		if (count <= 1) {
			return;
		}
		if (dir > 0) {
			if (position + 1 >= count) {
				if (allowWrap) {
					position = 0;
				}
			}
			else {
				position = std::min<size_t>(position + static_cast<size_t>(steps), count - 1);
			}
		}
		else {
			if (position == 0) {
				if (allowWrap) {
					position = count - 1;
				}
			}
			else {
				position = (position > static_cast<size_t>(steps)) ? (position - static_cast<size_t>(steps)) : 0;
			}
		}
	};
	if (browsing() && level_ == Level::TOPICS) {
		step(topic_, numTopics_);
	}
	else if (browsing() && level_ == Level::GROUPS) {
		step(group_, numGroups_);
	}
	else {
		step(selected_, numResults_);
	}
	renderUIsForOled();
}

void CommandSearchUI::enterKeyPress() {
	enterSelected();
}

void CommandSearchUI::runSelected() {
	if (numResults_ == 0) {
		return;
	}
	Candidate const& candidate = candidates_[results_[selected_]];
	Result result = candidate.result;

	// Listed for finding out about, not for doing here: say where it works and stay
	if (candidate.where != Where::HERE) {
		if (candidate.where == Where::NOT_NOW) {
			display->popupTextTemporary(deluge::l10n::get(deluge::l10n::String::STRING_FOR_COMMAND_SEARCH_UNAVAILABLE));
		}
		else {
			char text[40];
			std::string_view prefix = deluge::l10n::getView(deluge::l10n::String::STRING_FOR_COMMAND_SEARCH_ONLY_IN);
			std::string_view where = deluge::l10n::getView(whereName(static_cast<uint8_t>(candidate.where)));
			size_t n = prefix.copy(text, sizeof(text) - 1);
			n += where.copy(text + n, sizeof(text) - 1 - n);
			text[n] = 0;
			display->popupTextTemporary(text);
		}
		return;
	}

	// Remember it, most recent first
	auto it = std::find(recent_.begin(), recent_.end(), result);
	if (it == recent_.end()) {
		it = recent_.end() - 1; // New: the oldest makes room
	}
	std::rotate(recent_.begin(), it, it + 1);
	recent_[0] = result;

	exit(); // Back to the view it acts on
	UI* uiAfterExit = getCurrentUI();

	if (result.param != nullptr) {
		// The sound editor opens on it and blinks its pad, which shows where the shortcut is
		soundEditor.openShortcutFromSearch(result.x, result.y, result.secondLayer);
		return;
	}

	if (result.combo != nullptr) {
		if (!isAvailable(*result.combo)) {
			return;
		}
		result.combo->run(result.combo->trigger);
	}
	else if (result.gesture->run != nullptr && applies(*result.gesture)) {
		result.gesture->run();
	}

	// Show the combo, so next time it's quicker without searching — unless the command opened a new UI or showed its
	// own status popup. Gestures that need a turn or a pad always reach here.
	if (getCurrentUI() == uiAfterExit && !display->hasPopup()) {
		char text[64];
		comboText(result, text, sizeof(text));
		display->popupTextTemporary(text);
	}
}

void CommandSearchUI::exit() {
	display->setNextTransitionDirection(-1);
	close();
}

ActionResult CommandSearchUI::exitUI() {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}
	exit();
	return ActionResult::DEALT_WITH;
}

bool CommandSearchUI::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	*cols = 0b11;
	return true;
}

ActionResult CommandSearchUI::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	if (b == button::BACK || b == button::SELECT_ENC) {
		if (on && !currentUIMode) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (b == button::BACK) {
				if (Buttons::isShiftButtonPressed()) {
					exit();
				}
				else {
					goBack();
				}
			}
			else {
				enterSelected();
			}
		}
		return ActionResult::DEALT_WITH;
	}
	return ActionResult::NOT_DEALT_WITH;
}

ActionResult CommandSearchUI::padAction(int32_t x, int32_t y, int32_t on) {
	if (x < kDisplayWidth) {
		return QwertyUI::padAction(x, y, on);
	}
	// Sidebar: leave, like the other text entry screens
	if (on && !currentUIMode) {
		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		exit();
	}
	return ActionResult::DEALT_WITH;
}

ActionResult CommandSearchUI::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	return ActionResult::DEALT_WITH;
}
