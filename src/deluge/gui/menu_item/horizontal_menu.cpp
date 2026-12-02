/*
 * Copyright (c) 2024 Nikodemus Siivola / Leonid Burygin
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

#include "horizontal_menu.h"

#include "etl/vector.h"
#include "gui/ui/menus.h"
#include "gui/views/automation_view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "horizontal_menu_container.h"
#include "model/settings/runtime_feature_settings.h"
#include "multi_range.h"
#include "processing/sound/sound.h"
#include "storage/flash_storage.h"
#include "submenu.h"
#include <algorithm>
#include <ranges>

namespace deluge::gui::menu_item {

using namespace hid::display;

void HorizontalMenu::beginSession(MenuItem* navigatedBackwardFrom) {
	::MultiRange* selected_range = soundEditor.currentMultiRange;
	int16_t selected_range_index = soundEditor.currentMultiRangeIndex;
	const bool current_child_is_range_dependent = current_item_ != items.end() && (*current_item_)->isRangeDependent();
	const bool should_preserve_range =
	    current_child_is_range_dependent
	    || (navigatedBackwardFrom != nullptr && navigatedBackwardFrom->isRangeDependent());

	Submenu::beginSession(navigatedBackwardFrom);

	if (should_preserve_range) {
		soundEditor.currentMultiRange = selected_range;
		soundEditor.currentMultiRangeIndex = selected_range_index;
	}

	for (const auto it : items) {
		it->parent = this;
	}
}

bool HorizontalMenu::focusChild(const MenuItem* child) {
	const bool result = Submenu::focusChild(child);

	if (result) {
		initializeItem(*current_item_);
	}

	return result;
}

ActionResult HorizontalMenu::buttonAction(hid::Button b, bool on, bool inCardRoutine) {
	using namespace hid::button;

	if (renderingStyle() != HORIZONTAL) {
		return Submenu::buttonAction(b, on, inCardRoutine);
	}

	if (!on) {
		return Submenu::buttonAction(b, on, inCardRoutine);
	}

	static double last_navigation_buttons_press_time = 0.0;
	constexpr double navigation_buttons_debounce_threshold = 0.06;
	const double time = getSystemTime();

	if (util::one_of(b, SYNTH, KIT, MIDI, CV, CROSS_SCREEN_EDIT, SCALE_MODE)
	    && time - last_navigation_buttons_press_time > navigation_buttons_debounce_threshold) {

		// use SCALE / CROSS SCREEN buttons to switch between pages or chained horizontal menus
		if (util::one_of(b, CROSS_SCREEN_EDIT, SCALE_MODE)) {
			const int32_t direction = b == CROSS_SCREEN_EDIT ? 1 : -1;
			const auto chain = soundEditor.getCurrentHorizontalMenusChain();
			if (chain.has_value() && Buttons::isShiftButtonPressed()) {
				switchHorizontalMenu(direction, chain.value());
			}
			else {
				switchVisiblePage(direction);
			}
		}

		// use SYNTH / KIT / MIDI / CV buttons to select menu item in the currently displayed horizontal menu page
		// (A plain lookup: a std::map here had to allocate, and running out of RAM on a button press froze the Deluge)
		const int32_t selectIndex = b == SYNTH ? 0 : b == KIT ? 1 : b == MIDI ? 2 : b == CV ? 3 : -1;
		if (selectIndex >= 0 && current_item_ != items.end()) {
			handleInstrumentButtonPress(paging.visiblePageItems, *current_item_, selectIndex);
		}

		last_navigation_buttons_press_time = time;
		return ActionResult::DEALT_WITH;
	}

	return Submenu::buttonAction(b, on, inCardRoutine);
}

void HorizontalMenu::renderOLED() {
	if (renderingStyle() != HORIZONTAL) {
		return Submenu::renderOLED();
	}
	// When none of the items is relevant, focusChild() leaves current_item_ at the end
	if (current_item_ == items.end()) {
		return;
	}

	const auto& paging = preparePaging(items, *current_item_);

	// Light up the scale and cross-screen buttons LEDs to indicate they can be used to switch between pages
	const auto has_pages = paging.totalPages > 1;
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, has_pages);
	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, has_pages);

	// did the selected horizontal menu item position change?
	// if yes, update the instrument LED corresponding to that menu item position
	// store the last selected horizontal menu item position so that we don't update the LED's more than we have to
	if (const auto pos_on_page = paging.selectedItemPositionOnPage; pos_on_page != lastSelectedItemPosition) {
		updateSelectedMenuItemLED(pos_on_page);
		lastSelectedItemPosition = pos_on_page;
		acceleration().reset();
	}

	renderTitle(paging);
	renderPageCounters(paging);
	renderMenuItems(paging.visiblePageItems, *current_item_);

	OLED::markChanged();
}

void HorizontalMenu::renderTitle(const Paging& paging) const {
	std::string title{getTitle()};

	// Check if we need to shorten the title
	if (paging.totalPages > 1) {
		const uint8_t title_width = OLED::main.getStringWidthInPixels(title.data(), kTextTitleSizeY);
		const uint8_t paging_width =
		    paging.totalPages <= 6 ? static_cast<uint8_t>(paging.totalPages * 5 + 4) : (kTextSpacingX * 2 + 10);

		if (title_width > OLED_MAIN_WIDTH_PIXELS - paging_width) {
			std::string title_copy(title);

			// Split into words
			std::vector<std::string> words;
			int32_t start = 0;
			while (start < title_copy.size()) {
				// skip leading spaces
				while (start < title_copy.size() && title_copy[start] == ' ') {
					start++;
				}
				if (start >= title_copy.size())
					break;

				int32_t end = start;
				while (end < title_copy.size() && title_copy[end] != ' ') {
					end++;
				}

				words.emplace_back(title_copy.substr(start, end - start));
				start = end;
			}

			// Shorten the first word
			if (words.size() == 2) {
				title = std::string(1, words[0][0]) + ". " + words[1];
			}
		}
	}

	OLED::main.drawScreenTitle(title, false);
}

void HorizontalMenu::renderPageCounters(const Paging& paging) {
	if (paging.totalPages <= 1) {
		return;
	}

	oled_canvas::Canvas& image = OLED::main;

	// Use compact Elektron-style page pips when <= 6 pages; fall back to numeric "X/Y" above that
	if (paging.totalPages <= 6) {
		constexpr int32_t pip_size = 3;
		constexpr int32_t pip_step = 5;
		constexpr int32_t y = OLED_MAIN_TOPMOST_PIXEL + 4;
		const int32_t total_w = paging.totalPages * pip_step - (pip_step - pip_size);
		int32_t x = OLED_MAIN_WIDTH_PIXELS - total_w - 2;

		for (int32_t p = 0; p < paging.totalPages; p++, x += pip_step) {
			image.drawRectangle(x, y, x + pip_size - 1, y + pip_size - 1);
			if (p == paging.visiblePageNumber) {
				image.drawPixel(x + 1, y + 1);
			}
		}
		return;
	}

	constexpr int32_t y = 1 + OLED_MAIN_TOPMOST_PIXEL;
	int32_t x = OLED_MAIN_WIDTH_PIXELS - kTextSpacingX - 1;

	// Draw total count
	DEF_STACK_STRING_BUF(currentPageNum, 2);
	currentPageNum.appendInt(paging.totalPages);
	image.drawString(currentPageNum.c_str(), x, y, kTextSpacingX, kTextSpacingY);
	x -= kTextSpacingX - 1;

	// Draw a separator line
	image.drawLine(x, y + kTextSpacingY - 2, x + 2, y + 1);
	x -= 6;

	// Draw the current page
	currentPageNum.clear();
	currentPageNum.appendInt(paging.visiblePageNumber + 1);
	image.drawString(currentPageNum.c_str(), x, y, kTextSpacingX, kTextSpacingY);
}

void HorizontalMenu::renderMenuItems(std::span<MenuItem*> items, const MenuItem* currentItem) {
	static auto containers_map = [&] {
		std::map<MenuItem*, HorizontalMenuContainer*> result;
		for (auto* container : horizontalMenuContainers) {
			for (auto item : container->getItems()) {
				result.emplace(item, container);
			}
		}
		return result;
	}();

	oled_canvas::Canvas& image = OLED::main;

	constexpr int32_t base_y = 14 + OLED_MAIN_TOPMOST_PIXEL;
	constexpr int32_t column_width = OLED_MAIN_WIDTH_PIXELS / 4;
	uint8_t current_x = 0;

	for (auto it = items.begin(); it != items.end();) {
		MenuItem* item = *it;
		const bool is_selected = item == currentItem;
		const bool is_relevant = isItemRelevant(item);

		const uint8_t box_width = column_width * item->getOccupiedSlots();
		constexpr uint8_t box_height = 25;
		constexpr uint8_t label_height = kTextSpacingY;
		constexpr uint8_t label_y = base_y + box_height - label_height;
		uint8_t content_height = box_height;

		if (containers_map.contains(item) && is_relevant) {
			// If item belongs to a container, delegate rendering to that container
			const auto container = containers_map[item];
			const auto slots_count = container->getOccupiedSlotsCount();

			container->render({.start_x = current_x,
			                   .start_y = base_y,
			                   .width = static_cast<uint8_t>(box_width * slots_count),
			                   .height = content_height},
			                  currentItem, this);

			current_x += box_width * slots_count;
			it += slots_count;
			continue;
		}

		if (item->showColumnLabel()) {
			// Draw the label at the bottom
			renderColumnLabel(item, label_y, current_x, box_width, is_selected);
			content_height -= label_height;
		}

		if (layout == FIXED && !isItemRelevant(item)) {
			// Draw a dash as a value indicating that the item is disabled
			image.drawStringCentered("-", current_x, base_y + kHorizontalMenuSlotYOffset, kTextTitleSpacingX,
			                         kTextTitleSizeY, box_width);
		}
		else {
			// Draw content of the menu item
			item->renderInHorizontalMenu({.start_x = current_x,
			                              .start_y = base_y,
			                              .width = static_cast<uint8_t>(box_width - 1),
			                              .height = content_height});
			// Draw a crisp modulation dot in the top-right corner when this parameter is modulated
			if (item->shouldDrawDotOnName() != 255) {
				int32_t dotX = current_x + box_width - 5;
				int32_t dotY = base_y + 1;
				image.drawRectangle(dotX, dotY, dotX + 2, dotY + 2);
				image.drawPixel(dotX + 1, dotY + 1);
			}
		}

		// Highlight the selected item if it doesn't occupy the whole page
		if (is_selected && (items.size() > 1 || items[0]->getOccupiedSlots() < 4)) {
			switch (FlashStorage::accessibilityMenuHighlighting) {
			case MenuHighlighting::FULL_INVERSION: {
				// Highlight by inversion of the label or whole slot
				const bool highlight_whole_slot = !item->showColumnLabel() || item->isSubmenu();
				const int32_t start_y = highlight_whole_slot ? base_y - 1 : label_y;
				const int32_t end_y = highlight_whole_slot ? base_y + box_height - 1 : label_y + label_height - 1;
				image.invertAreaRounded(current_x + 1, box_width - 3, start_y, end_y);
				break;
			}

			case MenuHighlighting::PARTIAL_INVERSION:
			case MenuHighlighting::NO_INVERSION:
				// Highlight by drawing a line below the item
				image.drawHorizontalLine(OLED_MAIN_VISIBLE_HEIGHT + 2, current_x, current_x + box_width - 2);
				break;
			}
		}

		current_x += box_width;
		it = std::next(it);
	}

	// Render minimalist crosshair placeholders for remaining empty slots
	for (int32_t n = current_x / (OLED_MAIN_WIDTH_PIXELS / 4); n < 4; n++) {
		const int32_t cx = n * column_width + column_width / 2;
		constexpr int32_t cy = base_y + 10;
		image.drawHorizontalLine(cy, cx - 1, cx + 1);
		image.drawVerticalLine(cx, cy - 1, cy + 1);
	}
}

void HorizontalMenu::selectEncoderAction(int32_t offset) {
	if (renderingStyle() != HORIZONTAL) {
		return Submenu::selectEncoderAction(offset);
	}
	if (current_item_ == items.end()) {
		return;
	}

	MenuItem* child = *current_item_;
	if (child == nullptr || child->isSubmenu()) {
		// No action for a submenu
		return;
	}

	// check if you're permitted to edit this horizontal menu item
	if (!child->selectEncoderActionIsPermitted()) {
		// No action if select encoder action is not permitted
		return;
	}

	const int32_t step = (std::abs(offset) > 1) ? offset : static_cast<int32_t>(offset * calcNextKnobSpeed(offset));
	const uint32_t popupGenBefore = display->getPopupGeneration();
	child->selectEncoderAction(step);
	soundEditor.notifyMenuEdit();
	focusChild(child);
	if (display->getPopupGeneration() == popupGenBefore) {
		displayNotification(child);
	}
}

void HorizontalMenu::displayNotification(MenuItem* menuItem) {
	if (!menuItem->showNotification()) {
		return;
	}

	DEF_STACK_STRING_BUF(notificationValueBuf, kShortStringBufferSize);
	menuItem->getNotificationValue(notificationValueBuf);
	display->displayNotification(menuItem->getName(), notificationValueBuf.data(), menuItem->getNotificationBar());
}

void HorizontalMenu::switchVisiblePage(int32_t direction) {
	if (paging.totalPages <= 1) {
		return;
	}

	int32_t target_page_number = paging.visiblePageNumber + direction;

	// Wrap around
	const int32_t count = paging.totalPages;
	target_page_number = (target_page_number % count + count) % count;

	// Select an item on the next / previous page, keeping the previous position if possible
	selectMenuItem(target_page_number, paging.selectedItemPositionOnPage);
	if (current_item_ == items.end()) {
		return;
	}

	initializeItem(*current_item_);
	renderUIsForOled();
	updatePadLights();

	if (display->hasPopupOfType(PopupType::NOTIFICATION)) {
		display->cancelPopup();
	}
}

void HorizontalMenu::switchHorizontalMenu(int32_t direction, std::span<HorizontalMenu* const> chain) {
	auto it = std::ranges::find_if(chain, [&](HorizontalMenu* m) {
		return m == this || (current_item_ != items.end() && m->hasItem(*current_item_));
	});
	if (it == chain.end()) {
		return;
	}

	const int32_t count = static_cast<int32_t>(chain.size());
	const int32_t current_menu_pos = static_cast<int32_t>(std::distance(chain.begin(), it));
	const int32_t step = (direction >= 0) ? 1 : -1;

	HorizontalMenu* target_menu = nullptr;
	uint8_t target_total_pages = 0;
	for (int32_t tries = 1; tries < count; ++tries) {
		int32_t candidate_pos = ((current_menu_pos + step * tries) % count + count) % count;
		HorizontalMenu* candidate = chain[candidate_pos];
		if (!isItemRelevant(candidate)) {
			continue;
		}
		const uint8_t pages = candidate->preparePaging(candidate->items, nullptr).totalPages;
		if (pages > 0) {
			target_menu = candidate;
			target_total_pages = pages;
			break;
		}
	}
	if (target_menu == nullptr || target_menu == this) {
		return;
	}

	endSession();
	target_menu->beginSession(nullptr);

	// For Mod FX menu we want to switch straight to the selected FX's controls that are on the second page
	auto desired_page =
	    (util::one_of<Submenu*>(target_menu, {&modFXMenu, &globalModFXMenu}) && target_total_pages > 1) ? 1 : 0;
	target_menu->selectMenuItem(desired_page, 0);
	if (target_menu->current_item_ != target_menu->items.end()) {
		target_menu->initializeItem(*target_menu->current_item_);
	}

	soundEditor.menuItemNavigationRecord[soundEditor.navigationDepth] = target_menu;
	renderUIsForOled();
	target_menu->updatePadLights();

	if (display->hasPopupOfType(PopupType::NOTIFICATION)) {
		display->cancelPopup();
	}
}

void HorizontalMenu::handleInstrumentButtonPress(std::span<MenuItem*> visible_page_items, const MenuItem* previous,
                                                 int32_t pressed_button_position) {
	// Find the item you're looking for by iterating through all items on the current page
	int32_t current_column = 0;

	for (size_t n = 0; n < visible_page_items.size(); n++) {
		MenuItem* item = visible_page_items[n];

		// Is this item covering the selected column?
		if (pressed_button_position >= current_column
		    && pressed_button_position < current_column + item->getOccupiedSlots()) {
			if (layout == FIXED && !isItemRelevant(item)) {
				// Item is disabled, do nothing
				return;
			}

			auto found = std::ranges::find(items, item);
			if (found == items.end()) {
				return;
			}
			current_item_ = found;

			// is the item already selected?
			if (*current_item_ == previous) {
				return handleItemAction(*current_item_);
			}

			// Update the currently selected item
			const MenuPermission permission = initializeItem(*current_item_);

			// Enter note range menu if we're selecting multi range item (e.g. sample transpose)
			if (permission == MenuPermission::MUST_SELECT_RANGE
			    && !(*current_item_)->allowToBeginSessionFromHorizontalMenu()) {
				soundEditor.currentMultiRange = nullptr;
				multiRangeMenu.menuItemHeadingTo = *current_item_;
				soundEditor.enterSubmenu(&multiRangeMenu);
				return;
			}

			updateDisplay();
			updatePadLights();
			return displayNotification(*current_item_);
		}

		current_column += item->getOccupiedSlots();
	}
}

void HorizontalMenu::selectMenuItem(int32_t page_number, int32_t item_pos) {
	lastSelectedItemPosition = kNoSelection;

	int32_t current_page_acquired_slots = 0;
	int32_t current_page_number = 0;
	int32_t position_on_page = 0;

	// Find the target item on the next / previous page
	for (const auto it : std::views::filter(items, [&](auto i) { return layout == FIXED || isItemRelevant(i); })) {
		const auto slots_count = it->getOccupiedSlots();

		// Check if we need to move to the next page
		if (current_page_acquired_slots + slots_count > 4) {
			current_page_number++;
			current_page_acquired_slots = 0;
			position_on_page = 0;
		}

		// Select an item with the target position
		// If the item at a given position is not relevant, select the closest relevant item instead
		if (current_page_number == page_number) {
			if (isItemRelevant(it)) {
				current_item_ = std::ranges::find(items, it);
			}
			if (position_on_page >= item_pos) {
				break;
			}
		}
		current_page_acquired_slots += slots_count;
		position_on_page++;
	}
}

HorizontalMenu::Paging& HorizontalMenu::preparePaging(std::span<MenuItem*> items, const MenuItem* currentItem) {
	static std::vector<MenuItem*> visible_page_items;
	visible_page_items.clear();
	visible_page_items.reserve(4);

	if (!isItemRelevant(this)) {
		paging = Paging{0, visible_page_items, 0, 0};
		return paging;
	}

	uint8_t visible_page_number = 0;
	uint8_t current_page_acquired_slots = 0;
	uint8_t total_pages = 1;
	uint8_t selected_item_position_on_page = 0;
	bool current_item_in_this_page = false;
	bool visible_page_completed = false;
	bool has_relevant_item = false;

	for (uint8_t i = 0; i < items.size(); ++i) {
		MenuItem* item = items[i];

		const bool is_relevant = isItemRelevant(item);
		if (is_relevant) {
			has_relevant_item = true;
			// Read value beforehand
			item->readCurrentValue();
		}
		// Skip non-relevant items in dynamic mode
		if (layout != FIXED && !is_relevant) {
			continue;
		}

		// If the item doesn't fit, start a new page
		const int32_t slots_count = item->getOccupiedSlots();
		if (current_page_acquired_slots + slots_count > 4 && is_relevant) {
			if (current_item_in_this_page) {
				// Finalize visible page
				visible_page_completed = true;
				visible_page_number = total_pages - 1;
				current_item_in_this_page = false;
			}

			if (!visible_page_completed) {
				visible_page_items.clear();
			}

			++total_pages;
			current_page_acquired_slots = 0;
		}

		if (!visible_page_completed) {
			visible_page_items.push_back(item);
		}

		if (item == currentItem) {
			selected_item_position_on_page = static_cast<uint8_t>(visible_page_items.size() - 1);
			current_item_in_this_page = true;
		}

		current_page_acquired_slots += slots_count;
	}

	// Handle the last page
	if (current_item_in_this_page) {
		visible_page_number = total_pages - 1;
	}
	// A menu with zero relevant items (even in FIXED layout) has nothing valid to select or render
	if (!has_relevant_item || (total_pages == 1 && current_page_acquired_slots == 0)) {
		visible_page_items.clear();
		total_pages = 0;
	}

	paging = Paging{visible_page_number, visible_page_items, selected_item_position_on_page, total_pages};
	return paging;
}

/// When updating the selected horizontal menu item, you need to refresh the lit instrument LED's
void HorizontalMenu::updateSelectedMenuItemLED(int32_t itemNumber) const {
	const auto& page_items = paging.visiblePageItems;
	// The page can be empty (DYNAMIC layout skips irrelevant items, and they may all be irrelevant)
	if (itemNumber < 0 || itemNumber >= static_cast<int32_t>(page_items.size())) {
		return;
	}
	const auto* selected_item = page_items[itemNumber];

	int32_t start_column = 0;
	int32_t end_column = 0;
	for (const auto* item : page_items) {
		if (item == selected_item) {
			end_column = start_column + item->getOccupiedSlots();
			break;
		}
		start_column += item->getOccupiedSlots();
	}

	// Light up all buttons whose columns are covered by the selected item
	std::array led_states{false, false, false, false};
	if (page_items.size() > 1 || page_items[0]->isSubmenu() || page_items[0]->getOccupiedSlots() < 4) {
		for (int32_t i = 0; i < led_states.size(); ++i) {
			led_states[i] = i >= start_column && i < end_column;
		}
	}

	indicator_leds::setLedState(IndicatorLED::SYNTH, led_states[0]);
	indicator_leds::setLedState(IndicatorLED::KIT, led_states[1]);
	indicator_leds::setLedState(IndicatorLED::MIDI, led_states[2]);
	indicator_leds::setLedState(IndicatorLED::CV, led_states[3]);
}

/// when exiting a horizontal menu, turn off the LED's and reset selected horizontal menu item position
/// so that next time you open a horizontal menu, it refreshes the LED for the selected horizontal menu item
void HorizontalMenu::endSession() {
	Submenu::endSession();

	paging.visiblePageItems = {};
	lastSelectedItemPosition = kNoSelection;
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);

	if (display->hasPopupOfType(PopupType::NOTIFICATION)) {
		display->cancelPopup();
	}

	for (const auto it : items) {
		it->parent = nullptr;
	}
}

Submenu::RenderingStyle HorizontalMenu::renderingStyle() const {
	if (display->haveOLED() && runtimeFeatureSettings.isOn(HorizontalMenus)) {
		return HORIZONTAL;
	}
	return VERTICAL;
}

void HorizontalMenu::renderColumnLabel(MenuItem* menuItem, int32_t labelY, int32_t slotStartX, int32_t slotWidth,
                                       bool isSelected) {
	oled_canvas::Canvas& image = OLED::main;

	DEF_STACK_STRING_BUF(label, kShortStringBufferSize);
	menuItem->getColumnLabel(label);
	label.removeSpaces();

	// If the name fits as-is, we'll squeeze it in. Otherwise, we chop off letters until
	// we have some padding between columns.
	int32_t label_width;
	while ((label_width = image.getStringWidthInPixels(label.c_str(), kTextSpacingY)) + 4 >= slotWidth) {
		label.truncate(label.size() - 1);
	}

	// Draw centered label
	const int32_t label_start_x = slotStartX + (slotWidth - label_width) / 2;
	image.drawString(label.c_str(), label_start_x, labelY, kTextSpacingX, kTextSpacingY);

	if (menuItem->getOccupiedSlots() > 1 && !menuItem->isSubmenu() && !isSelected) {
		// Draw small lines on the left and right side if the slot is too wide
		const int32_t y = labelY + 4;
		image.drawHorizontalLine(y, slotStartX + 4, label_start_x - 4);
		image.drawHorizontalLine(y, label_start_x + label_width + 2, slotStartX + slotWidth - 6);
	}
}

deluge::hid::encoders::EncoderAcceleration& HorizontalMenu::acceleration() {
	static deluge::hid::encoders::EncoderAcceleration state;
	return state;
}

double HorizontalMenu::calcNextKnobSpeed(int8_t offset) {
	return acceleration().advance(offset, getSystemTime(), deluge::hid::encoders::kHorizontalMenuAcceleration);
}

void HorizontalMenu::handleItemAction(MenuItem* menuItem) {
	if (!menuItem->isSubmenu() && !menuItem->allowToBeginSessionFromHorizontalMenu()) {
		const uint32_t popupGenBefore = display->getPopupGeneration();
		menuItem->selectButtonPress();
		soundEditor.notifyMenuEdit();
		if (display->getPopupGeneration() == popupGenBefore) {
			displayNotification(menuItem);
		}
		return;
	}

	const auto permission = initializeItem(menuItem);

	if (permission == MenuPermission::MUST_SELECT_RANGE) {
		soundEditor.currentMultiRange = nullptr;
		multiRangeMenu.menuItemHeadingTo = menuItem;
		menuItem = &multiRangeMenu;
	}

	soundEditor.enterSubmenu(menuItem);
}

bool HorizontalMenu::hasItem(const MenuItem* item) {
	return std::ranges::contains(items, item);
}

bool HorizontalMenu::selectEncoderActionEditsInstrument() {
	if (current_item_ == items.end()) {
		return false;
	}
	MenuItem* child = *current_item_;
	if (child) {
		return child->selectEncoderActionEditsInstrument();
	}
	return false;
}

MenuPermission HorizontalMenu::initializeItem(MenuItem* menuItem) {
	// if case the item is of type PatchCableStrength, we need to call this to properly set up a patch cable
	return menuItem->checkPermissionToBeginSession(soundEditor.currentModControllable, soundEditor.currentSourceIndex,
	                                               &soundEditor.currentMultiRange);
}

} // namespace deluge::gui::menu_item
