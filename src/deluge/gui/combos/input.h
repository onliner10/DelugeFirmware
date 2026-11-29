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

class RootUI;
class MenuItem;

/// Input as the views see it. A view can't ask which button was pressed or whether one is held: it can only ask
/// whether the input is a declared entry - a gesture (gesture_list.h), which command search lists, or a route
/// (routes.h), a button test that isn't an action. So an action can't be reachable without its entry, and the entry
/// says what the code checks. Files that take input this way include "gui/combos/input_only.h" last, which makes the
/// raw button reads a compile error there.
namespace deluge::gui::combos {

/// A gesture on a button: press, tap or hold
struct ButtonGesture : Gesture {};
/// Turning an encoder
struct TurnGesture : Gesture {};
/// A gesture on a pad. Which pad is the view's business (padAction's x and y), so only the held buttons are checked.
struct PadGesture : Gesture {};

/// A button test that isn't an action, so command search doesn't list it: passing a press on to another handler, a
/// modifier that stops an action, something shown while a button is held. They're all in gui/combos/routes.h, so the
/// part of the input handling that isn't tied to an action is in one place to review.
struct Route {
	hid::Button button;
	/// Also held. Pads aren't checked.
	hid::Button hold = kNoButton;
	/// held(): the button itself must be down, so sticky shift doesn't count
	bool physical = false;
};

/// Whether a button is down the way the gestures mean it: SHIFT counts sticky shift, either gold knob counts for
/// MOD_ENCODER_0 / 1, pads (pad::) aren't checked, kNoButton is always held
bool isHeldForGesture(hid::Button b);

/// Whether a route's button (and its `hold`) are held right now: for modifiers that stop an action, and for what's
/// shown while a button is held
bool held(Route const& route);

/// A press or release of a front-panel button
class ButtonInput {
public:
	constexpr ButtonInput(hid::Button b, bool on, bool inCardRoutine) : b_(b), on_(on), inCardRoutine_(inCardRoutine) {}

	[[nodiscard]] constexpr bool on() const { return on_; }
	[[nodiscard]] constexpr bool inCardRoutine() const { return inCardRoutine_; }

	/// The gesture's button, with the gesture's held buttons down
	[[nodiscard]] bool is(ButtonGesture const& gesture) const;
	/// The route's button, with its `hold` down
	[[nodiscard]] bool is(Route const& route) const;

private:
	// Only these see the button itself: RootUI to hand it to the UIs that still take buttons, the shortcut tables
	friend class ::RootUI;
	friend std::optional<ActionResult> dispatch(std::span<const Shortcut> table, ButtonInput const& in);
	friend ActionResult forwardToMenu(MenuItem& item, ButtonInput const& in);

	hid::Button b_;
	bool on_;
	bool inCardRoutine_;
};

/// A turn of an encoder. The encoder handler knows which encoder it is.
class TurnInput {
public:
	/// X_ENC, Y_ENC, SELECT_ENC, TEMPO_ENC, or MOD_ENCODER_0 for either gold knob
	explicit constexpr TurnInput(hid::Button encoder) : encoder_(encoder) {}

	/// The gesture's encoder, with the gesture's held buttons down
	[[nodiscard]] bool is(TurnGesture const& gesture) const;

private:
	hid::Button encoder_;
};

/// A press or release of a pad. The pad handler knows which pad it is.
class PadInput {
public:
	/// The gesture's held buttons are down
	[[nodiscard]] bool is(PadGesture const& gesture) const;
};

/// If a press matches a shortcut table entry, runs it (or, in card routine, asks to be called again) and returns the
/// result. Returns nullopt when nothing matched, so the caller carries on with its own handling.
std::optional<ActionResult> dispatch(std::span<const Shortcut> table, ButtonInput const& in);

/// Names the pad gesture the code is handling, for the pad gestures that a UI mode rather than a held button tells
/// apart (so there's nothing for PadInput::is to check). Debug builds log it and check the held buttons; release
/// builds: nothing.
#if ENABLE_TEXT_OUTPUT
void used(Gesture const& gesture);
#else
inline void used(Gesture const&) {
}
#endif

/// Hands a press on to a menu item, which still takes buttons: menus aren't views, so their presses have no entries
ActionResult forwardToMenu(MenuItem& item, ButtonInput const& in);

/// Input to the horizontal / vertical / select encoder handlers
inline constexpr TurnInput kTurnX{hid::button::X_ENC};
inline constexpr TurnInput kTurnY{hid::button::Y_ENC};
inline constexpr TurnInput kTurnSelect{hid::button::SELECT_ENC};
inline constexpr TurnInput kTurnTempo{hid::button::TEMPO_ENC};
inline constexpr TurnInput kTurnKnob{hid::button::MOD_ENCODER_0};
inline constexpr PadInput kPad{};

} // namespace deluge::gui::combos
