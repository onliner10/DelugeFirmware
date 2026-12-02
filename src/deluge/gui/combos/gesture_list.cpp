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

// Where gestures make sense, for command search (gesture_list.h). Asked with nothing held.
#include "gui/combos/gesture_list.h"
#include "extern.h"
#include "gui/combos/tables.h"
#include "gui/context_menu/arranger_time_menu.h"
#include "gui/context_menu/confirm_action.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/menus.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/skipback_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/clip_overlay.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "storage/flash_storage.h"

extern GlobalMIDICommand pendingGlobalMIDICommand;

namespace deluge::gui::combos::gesture {

namespace {
bool keyboardLayoutIs(KeyboardLayoutType layout) {
	auto clip = currentInstrumentClip();
	return clip && (*clip).keyboardState.currentLayout == layout;
}

// Whether plain PLAY starts from the screen (playback_handler.cpp), so the restart shortcut starts from the start
bool playStartsFromScreen() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::AlternativePlaybackStartBehaviour)
	           == RuntimeFeatureStateToggle::On
	       || (getRootUI() == &arrangerView && currentSong->arrangerAutoScrollModeActive);
}

ActionResult run_save_skipback() {
	if (currentUIMode == UI_MODE_NONE && getCurrentUI() == getRootUI()) {
		openUI(&skipbackUI);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_swap_display() {
	deluge::hid::display::swapDisplayType();
	return ActionResult::DEALT_WITH;
}

ActionResult run_save_song() {
	if (currentSong->hasAnyPendingNextOverdubs()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_SAVE_WHILE_OVERDUBS_PENDING));
	}
	else {
		openUI(&saveSongUI);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_load_song() {
	openUI(&loadSongUI);
	return ActionResult::DEALT_WITH;
}

ActionResult run_undo() {
	if (actionLogger.allowedToDoReversion()) {
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_song_view() {
	if (getRootUI() == &automationView && automationView.onArrangerView) {
		changeRootUI(&arrangerView);
	}
	else {
		changeRootUI((currentSong->lastClipInstanceEnteredStartPos != -1) ? static_cast<RootUI*>(&arrangerView)
		                                                                  : static_cast<RootUI*>(&sessionView));
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_session_view() {
	arrangerView.goToSongView();
	return ActionResult::DEALT_WITH;
}

ActionResult run_arranger_view() {
	sessionView.goToArrangementEditor();
	return ActionResult::DEALT_WITH;
}

ActionResult run_automation_view() {
	if (!currentClip()) {
		return ActionResult::DEALT_WITH;
	}
	automationView.onArrangerView = false;
	changeRootUI(&automationView);
	return ActionResult::DEALT_WITH;
}

ActionResult run_keyboard_view() {
	if (!currentInstrumentClip()) {
		return ActionResult::DEALT_WITH;
	}
	automationView.onArrangerView = false;
	changeRootUI(&keyboardScreen);
	return ActionResult::DEALT_WITH;
}

ActionResult run_performance_view() {
	performanceView.timeKeyboardShortcutPress = 0;
	changeRootUI(&performanceView);
	return ActionResult::DEALT_WITH;
}

ActionResult run_toggle_overlay() {
	if (deluge::overlay::isEligibleOutputType(currentOutputType())) {
		ClipOverlay::toggleOrOpenMenu();
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_export_clip_stems() {
	if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
	}
	else {
		stemExport.startStemExportProcess(StemExportType::CLIP);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_export_mixdown() {
	if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
	}
	else {
		stemExport.startStemExportProcess(stemExport.exportMixdown ? StemExportType::MIXDOWN : StemExportType::TRACK);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_show_scale() {
	currentSong->displayCurrentRootNoteAndScaleName();
	return ActionResult::DEALT_WITH;
}

ActionResult run_switch_version() {
	arrangerView.doSelectionAction(ArrangerView::SelectionAction::SWITCH_VERSION);
	return ActionResult::DEALT_WITH;
}

ActionResult run_delete_version() {
	arrangerView.doSelectionAction(ArrangerView::SelectionAction::DELETE_VERSION);
	return ActionResult::DEALT_WITH;
}

ActionResult run_clear_arrangement() {
	arrangerView.doSelectionAction(ArrangerView::SelectionAction::CLEAR_ARRANGEMENT);
	return ActionResult::DEALT_WITH;
}

ActionResult run_selection_actions() {
	if (deluge::gui::context_menu::arrangerTimeMenu.setupAndCheckAvailability()) {
		openUI(&deluge::gui::context_menu::arrangerTimeMenu);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_deselect_time() {
	arrangerView.doSelectionAction(ArrangerView::SelectionAction::DESELECT);
	return ActionResult::DEALT_WITH;
}

ActionResult run_loop_time() {
	arrangerView.doSelectionAction(ArrangerView::SelectionAction::LOOP);
	return ActionResult::DEALT_WITH;
}

ActionResult run_clear_tempo_automation() {
	playbackHandler.commandClearTempoAutomation();
	return ActionResult::DEALT_WITH;
}

ActionResult run_show_swing() {
	playbackHandler.commandDisplaySwingInterval();
	return ActionResult::DEALT_WITH;
}

ActionResult run_show_tempo() {
	playbackHandler.commandDisplayTempo();
	return ActionResult::DEALT_WITH;
}

ActionResult run_new_fm_synth() {
	instrumentClipView.createNewInstrument(OutputType::SYNTH, true);
	return ActionResult::DEALT_WITH;
}

ActionResult run_clear_instrument_clip() {
	auto clip = currentInstrumentClip();
	if (!clip) {
		return ActionResult::DEALT_WITH;
	}
	ActionScope actionScope(ActionType::CLIP_CLEAR, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, &(*clip));
	(*clip).clear(action, modelStack, !FlashStorage::automationClear, true);
	display->displayPopup(deluge::l10n::get(FlashStorage::automationClear
	                                            ? deluge::l10n::String::STRING_FOR_NOTES_CLEARED
	                                            : deluge::l10n::String::STRING_FOR_CLIP_CLEARED));
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	return ActionResult::DEALT_WITH;
}

ActionResult run_deselect_notes() {
	instrumentClipView.clearNoteSelection();
	display->displayPopup(display->haveOLED() ? "Selection ended" : "DONE");
	return ActionResult::DEALT_WITH;
}

ActionResult run_automation_overview() {
	automationView.returnToOverview();
	return ActionResult::DEALT_WITH;
}

ActionResult run_automation_to_clip() {
	if (automationView.onArrangerView) {
		changeRootUI(&arrangerView);
	}
	else if (currentAudioClip()) {
		changeRootUI(&audioClipView);
	}
	else {
		changeRootUI(&instrumentClipView);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_clear_automation() {
	automationView.clearAutomationFromSearch();
	return ActionResult::DEALT_WITH;
}

ActionResult run_clip_view() {
	instrumentClipView.recalculateColours();
	changeRootUI(&instrumentClipView);
	return ActionResult::DEALT_WITH;
}

ActionResult run_keyboard_back() {
	auto clip = currentInstrumentClip();
	if (!clip) {
		return ActionResult::DEALT_WITH;
	}
	instrumentClipView.recalculateColours();
	changeRootUI((*clip).onAutomationClipView ? static_cast<RootUI*>(&automationView)
	                                          : static_cast<RootUI*>(&instrumentClipView));
	return ActionResult::DEALT_WITH;
}

ActionResult run_keyboard_new_synth() {
	if (instrumentClipView.createNewInstrument(OutputType::SYNTH)) {
		keyboardScreen.selectLayout(0);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_keyboard_new_kit() {
	if (instrumentClipView.createNewInstrument(OutputType::KIT)) {
		keyboardScreen.selectLayout(0);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_length_to_sample() {
	audioClipView.setClipLengthEqualToSampleLength();
	return ActionResult::DEALT_WITH;
}

ActionResult run_clear_audio_clip() {
	audioClipView.clearClip();
	return ActionResult::DEALT_WITH;
}

ActionResult run_session_enter_clip() {
	sessionView.transitionToViewForClip();
	return ActionResult::DEALT_WITH;
}

ActionResult run_arranger_automation() {
	automationView.onArrangerView = true;
	changeRootUI(&automationView);
	return ActionResult::DEALT_WITH;
}

ActionResult run_performance_enter_clip() {
	performanceView.enterClipView();
	return ActionResult::DEALT_WITH;
}

ActionResult run_leave_performance() {
	performanceView.exitPerformanceView();
	return ActionResult::DEALT_WITH;
}

ActionResult run_performance_editing_mode() {
	performanceView.cycleEditingMode();
	return ActionResult::DEALT_WITH;
}

ActionResult run_performance_fx_menu() {
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
	}
	else if (!performanceView.defaultEditingMode && soundEditor.setup(nullptr, &soundEditorRootMenuPerformanceView)) {
		display->setNextTransitionDirection(1);
		openUI(&soundEditor);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_save_performance_layout() {
	if (performanceView.savePerformanceViewLayout()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PERFORM_DEFAULTS_SAVED));
	}
	return ActionResult::DEALT_WITH;
}

ActionResult run_load_performance_layout() {
	gui::context_menu::confirmAction.openLoadPerformanceLayout();
	return ActionResult::DEALT_WITH;
}

ActionResult run_reset_performance_fx() {
	if (performanceView.editingParam) {
		gui::context_menu::confirmAction.openResetPerformanceFx();
	}
	else {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		performanceView.resetPerformanceView(modelStack);
	}
	return ActionResult::DEALT_WITH;
}
} // namespace

bool applies_kit() {
	return currentOutputType() == OutputType::KIT;
}
bool applies_notkit() {
	return currentOutputType() != OutputType::KIT;
}
bool applies_synth() {
	return currentOutputType() == OutputType::SYNTH;
}
bool applies_midi() {
	return currentOutputType() == OutputType::MIDI_OUT;
}
bool applies_notsynth() {
	return currentOutputType() != OutputType::SYNTH;
}
bool applies_notmidi() {
	return currentOutputType() != OutputType::MIDI_OUT;
}
bool applies_notcv() {
	return currentOutputType() != OutputType::CV;
}
bool applies_clip_automation() {
	return !(getRootUI() == &automationView && automationView.onArrangerView);
}
bool applies_instrument() {
	return applies_clip_automation() && static_cast<bool>(currentInstrumentClip());
}
bool applies_audio() {
	return static_cast<bool>(currentAudioClip());
}
bool applies_dx7() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableDX7Engine) == RuntimeFeatureStateToggle::On;
}
bool applies_quantize() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize) == RuntimeFeatureStateToggle::On;
}
bool applies_randomizer() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::DrumRandomizer) == RuntimeFeatureStateToggle::On;
}
bool applies_kitrandom() {
	return currentOutputType() == OutputType::KIT
	       && runtimeFeatureSettings.get(RuntimeFeatureSettingType::DrumRandomizer) == RuntimeFeatureStateToggle::On;
}
bool applies_sticky() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShiftIsSticky) == RuntimeFeatureStateToggle::On;
}
bool applies_skipback() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::Skipback) != 0;
}
bool applies_overlay() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay)
	       != static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::Off);
}
bool applies_emudisplay() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::EmulatedDisplay)
	       != RuntimeFeatureStateEmulatedDisplay::Hardware;
}
bool applies_finetempo() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::FineTempoKnob) == RuntimeFeatureStateToggle::On;
}
bool applies_trimstart() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::TrimFromStartOfAudioClip)
	       == RuntimeFeatureStateToggle::On;
}
bool applies_loopads() {
	return runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableGridViewLoopPads)
	       == RuntimeFeatureStateToggle::On;
}
bool applies_rows() {
	return getRootUI() == &sessionView && currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeRows;
}
bool applies_grid() {
	return getRootUI() == &sessionView && currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
}
bool applies_isolayout() {
	return keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeIsomorphic)
	       || keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeInKey);
}
bool applies_chordkb() {
	return keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeChord);
}
bool applies_chordlib() {
	return keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeChordLibrary);
}
bool applies_drumkb() {
	return keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeDrums);
}
bool applies_columns() {
	return !keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeDrums)
	       && !keyboardLayoutIs(KeyboardLayoutType::KeyboardLayoutTypeNorns);
}
bool applies_restartx() {
	return playbackHandler.isPlaying() && !FlashStorage::accessibilityShortcuts;
}
bool applies_restartcross() {
	return playbackHandler.isPlaying() && FlashStorage::accessibilityShortcuts;
}
bool applies_fromscreenx() {
	return !playbackHandler.isPlaying() && !FlashStorage::accessibilityShortcuts && !playStartsFromScreen();
}
bool applies_fromstartx() {
	return !playbackHandler.isPlaying() && !FlashStorage::accessibilityShortcuts && playStartsFromScreen();
}
bool applies_fromscreencross() {
	return !playbackHandler.isPlaying() && FlashStorage::accessibilityShortcuts && !playStartsFromScreen();
}
bool applies_selection() {
	return getRootUI() == &instrumentClipView && instrumentClipView.hasNoteSelection();
}
bool applies_noselection() {
	return !(getRootUI() == &instrumentClipView && instrumentClipView.hasNoteSelection());
}
bool applies_fromstartcross() {
	return !playbackHandler.isPlaying() && FlashStorage::accessibilityShortcuts && playStartsFromScreen();
}
bool applies_timeselection() {
	return getRootUI() == &arrangerView && arrangerView.hasTimeSelection();
}
bool applies_notimeselection() {
	return !(getRootUI() == &arrangerView && arrangerView.hasTimeSelection());
}

// clang-format off
namespace global {
PLACE_SDRAM_RODATA constexpr ButtonGesture Play{{.input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_STOP, .category = Category::PLAYBACK, .keywords = "start transport"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RestartPlay{{.hold = gbtn::X_ENC, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RESTART_FROM_SCREEN, .category = Category::PLAYBACK, .applies = applies_restartx, .keywords = "playback here selection"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RestartPlayCross{{.hold = gbtn::CROSS_SCREEN_EDIT, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RESTART_FROM_SCREEN, .category = Category::PLAYBACK, .applies = applies_restartcross, .keywords = "playback here selection"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PlayFromScreen{{.hold = gbtn::X_ENC, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_FROM_SCREEN, .category = Category::PLAYBACK, .applies = applies_fromscreenx, .keywords = "here selection position start"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PlayFromScreenCross{{.hold = gbtn::CROSS_SCREEN_EDIT, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_FROM_SCREEN, .category = Category::PLAYBACK, .applies = applies_fromscreencross, .keywords = "here selection position start"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PlayFromStart{{.hold = gbtn::X_ENC, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_FROM_START, .category = Category::PLAYBACK, .applies = applies_fromstartx, .keywords = "beginning song zero"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PlayFromStartCross{{.hold = gbtn::CROSS_SCREEN_EDIT, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_FROM_START, .category = Category::PLAYBACK, .applies = applies_fromstartcross, .keywords = "beginning song zero"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PlayRecordOutput{{.hold = gbtn::RECORD, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_AND_RESAMPLE, .category = Category::RECORD, .keywords = "record output bounce"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RecordOutput{{.hold = gbtn::SHIFT, .input = gbtn::RECORD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RESAMPLE, .category = Category::RECORD, .keywords = "record output bounce"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture Record{{.input = gbtn::RECORD, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_RECORD, .category = Category::RECORD, .keywords = "arm overdub"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClearTempoAutomation{{.hold = gbtn::SHIFT, .input = gbtn::TEMPO_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLEAR_TEMPO_AUTOMATION, .category = Category::PLAYBACK, .keywords = "bpm", .run = run_clear_tempo_automation}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ShowSwing{{.hold = gbtn::TAP_TEMPO, .input = gbtn::TEMPO_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SHOW_SWING_INTERVAL, .category = Category::PLAYBACK, .keywords = "groove", .run = run_show_swing}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ShowTempo{{.input = gbtn::TEMPO_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SHOW_TEMPO, .category = Category::PLAYBACK, .keywords = "bpm", .run = run_show_tempo}};
PLACE_SDRAM_RODATA constexpr TurnGesture SwingInterval{{.hold = gbtn::TAP_TEMPO, .input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SWING_INTERVAL, .category = Category::PLAYBACK, .keywords = "groove"}};
PLACE_SDRAM_RODATA constexpr TurnGesture NudgeSync{{.hold = gbtn::X_ENC, .input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_NUDGE_CLOCK_SYNC, .category = Category::PLAYBACK, .keywords = "phase external"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SwingAmount{{.hold = gbtn::SHIFT, .input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SWING_AMOUNT, .category = Category::PLAYBACK, .keywords = "groove shuffle"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ClockOutScale{{.hold = gbtn::LEARN, .input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CLOCK_OUT_SCALE, .category = Category::PLAYBACK, .keywords = "midi sync ppqn"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Tempo{{.input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TEMPO, .category = Category::PLAYBACK, .keywords = "bpm speed"}};
PLACE_SDRAM_RODATA constexpr TurnGesture FineTempo{{.hold = gbtn::TEMPO_ENC, .input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_FINE_TEMPO, .category = Category::PLAYBACK, .applies = applies_finetempo, .keywords = "bpm"}};
PLACE_SDRAM_RODATA constexpr TurnGesture PadBrightness{{.hold = gbtn::SHIFT, .hold2 = gbtn::LEARN, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_PAD_BRIGHTNESS, .category = Category::SETTINGS, .keywords = "dim led"}};
PLACE_SDRAM_RODATA constexpr TurnGesture PadRefresh{{.hold = gbtn::CLIP_VIEW, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_PAD_REFRESH_RATE, .category = Category::SETTINGS, .keywords = "led"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ThresholdRecording{{.hold = gbtn::RECORD, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_THRESHOLD_RECORDING, .category = Category::RECORD, .keywords = "level trigger"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SaveSkipback{{.hold = gbtn::RECORD, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SAVE_SKIPBACK, .category = Category::RECORD, .applies = applies_skipback, .keywords = "capture retrospective sample midi", .run = run_save_skipback}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SwapDisplay{{.hold = gbtn::SHIFT, .hold2 = gbtn::LEARN, .input = gbtn::AFFECT_ENTIRE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SWAP_DISPLAY_TYPE, .category = Category::SETTINGS, .applies = applies_emudisplay, .keywords = "oled 7seg", .run = run_swap_display}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ExitMenus{{.input = gbtn::BACK, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_EXIT_ALL_MENUS, .category = Category::VIEWS, .keywords = "leave"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture StickyShift{{.input = gbtn::SHIFT, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_STICKY_SHIFT, .category = Category::SETTINGS, .applies = applies_sticky, .keywords = "latch"}};
} // namespace global
namespace view {
PLACE_SDRAM_RODATA constexpr ButtonGesture TapTempo{{.input = gbtn::TAP_TEMPO, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_TAP_TEMPO, .category = Category::PLAYBACK, .keywords = "bpm"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture MidiLearn{{.input = gbtn::LEARN, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_MIDI_LEARN, .category = Category::SETTINGS, .keywords = "controller map"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SaveSong{{.input = gbtn::SAVE, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_SAVE_SONG, .category = Category::FILES, .keywords = "project", .run = run_save_song}};
PLACE_SDRAM_RODATA constexpr ButtonGesture LoadSong{{.input = gbtn::LOAD, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_LOAD_SONG, .category = Category::FILES, .keywords = "open project", .run = run_load_song}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SyncScaling{{.input = gbtn::SYNC_SCALING, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SYNC_SCALING, .category = Category::CLIP, .keywords = "length fill"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture Undo{{.input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_UNDO, .category = Category::FILES, .keywords = "revert", .run = run_undo}};
PLACE_SDRAM_RODATA constexpr TurnGesture KnobParam{{.input = gbtn::MOD_ENCODER_0, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_EDIT_KNOB_PARAM, .category = Category::AUTOMATION, .keywords = "gold"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ParamLockNotes{{.hold = pad::NOTE, .input = gbtn::MOD_ENCODER_0, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_PARAM_LOCK_NOTES, .category = Category::NOTES, .keywords = "automate step note"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture KnobButton{{.input = gbtn::MOD_ENCODER_0, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_KNOB_BUTTON_ACTION, .category = Category::AUTOMATION, .keywords = "gold stutter mode"}};
PLACE_SDRAM_RODATA constexpr PadGesture LaunchNow{{.hold = gbtn::SHIFT, .input = pad::MUTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LAUNCH_CLIP_NOW, .category = Category::SONG, .applies = applies_rows, .keywords = "immediate unquantized"}};
PLACE_SDRAM_RODATA constexpr PadGesture SoloClip{{.hold = gbtn::X_ENC, .input = pad::MUTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SOLO_CLIP, .category = Category::SONG, .applies = applies_rows}};
PLACE_SDRAM_RODATA constexpr PadGesture ArmClip{{.hold = gbtn::RECORD, .input = pad::MUTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ARM_FOR_RECORDING, .category = Category::SONG, .applies = applies_rows, .keywords = "record"}};
} // namespace view
namespace timeline {
PLACE_SDRAM_RODATA constexpr ButtonGesture ShowZoom{{.input = gbtn::X_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SHOW_ZOOM_LEVEL, .category = Category::VIEWS}};
PLACE_SDRAM_RODATA constexpr ButtonGesture Triplets{{.input = gbtn::TRIPLETS, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_TRIPLETS_VIEW, .category = Category::VIEWS, .keywords = "swing 3"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Zoom{{.hold = gbtn::X_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ZOOM, .category = Category::VIEWS, .keywords = "horizontal"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Scroll{{.input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SCROLL, .category = Category::VIEWS, .applies = applies_noselection, .keywords = "horizontal"}};
} // namespace timeline
namespace clip {
PLACE_SDRAM_RODATA constexpr TurnGesture ClipLength{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CLIP_LENGTH, .category = Category::CLIP, .applies = applies_noselection, .keywords = "bars loop"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ShiftContents{{.hold = gbtn::Y_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SHIFT_CLIP_CONTENTS, .category = Category::CLIP, .keywords = "move rotate notes"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ShortcutOverview{{.input = gbtn::SHIFT, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_SHORTCUT_OVERVIEW, .category = Category::VIEWS, .applies = applies_overlay, .keywords = "help map"}};
} // namespace clip
namespace instrumentClip {
PLACE_SDRAM_RODATA constexpr ButtonGesture SongView{{.input = gbtn::SESSION_VIEW, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_SONG_VIEW, .category = Category::VIEWS, .keywords = "session arranger", .run = run_song_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SessionMacros{{.input = gbtn::SESSION_VIEW, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_SESSION_MACROS, .category = Category::SONG, .keywords = "sidebar"}};
PLACE_SDRAM_RODATA constexpr PadGesture RunMacro{{.hold = gbtn::SESSION_VIEW, .input = pad::MUTE, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_RUN_SESSION_MACRO, .category = Category::SONG, .keywords = "sidebar"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture AutomationView{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_AUTOMATION_VIEW, .category = Category::VIEWS, .keywords = "param", .run = run_automation_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture KeyboardView{{.input = gbtn::KEYBOARD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_KEYBOARD_VIEW, .category = Category::VIEWS, .keywords = "isomorphic notes", .run = run_keyboard_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture CrossScreen{{.input = gbtn::CROSS_SCREEN_EDIT, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_CROSS_SCREEN_EDITING, .category = Category::VIEWS, .keywords = "wrap"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RecordToRow{{.hold = pad::AUDITION, .input = gbtn::RECORD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RECORD_SAMPLE_TO_ROW, .category = Category::RECORD, .applies = applies_kit, .keywords = "drum audio"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture BrowseRowSample{{.hold = pad::AUDITION, .input = gbtn::LOAD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_BROWSE_ROW_SAMPLE, .category = Category::ROWS, .applies = applies_kit, .keywords = "drum file"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture BrowseOscSample{{.hold = pad::AUDITION, .input = gbtn::LOAD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_BROWSE_OSC_SAMPLE, .category = Category::SOUND, .applies = applies_synth, .keywords = "file"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToKit{{.input = gbtn::KIT, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_KIT, .category = Category::SOUND, .keywords = "drums type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToSynth{{.input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_SYNTH, .category = Category::SOUND, .keywords = "type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToMidi{{.input = gbtn::MIDI, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_MIDI, .category = Category::SOUND, .keywords = "type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToCv{{.input = gbtn::CV, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_CV, .category = Category::SOUND, .keywords = "gate type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture NewFmSynth{{.hold = gbtn::MOD7, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NEW_FM_SYNTH, .category = Category::SOUND, .applies = applies_dx7, .keywords = "dx7 create", .run = run_new_fm_synth}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SynthRow{{.hold = pad::AUDITION, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SYNTH_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "drum preset"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture MidiRow{{.hold = pad::AUDITION, .input = gbtn::MIDI, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MIDI_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "drum"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture GateRow{{.hold = pad::AUDITION, .input = gbtn::CV, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_GATE_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "drum cv"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SaveRow{{.hold = pad::AUDITION, .input = gbtn::SAVE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SAVE_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "drum preset"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeleteRow{{.hold = pad::NOTE, .input = gbtn::SAVE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DELETE_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "drum remove"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture MoveKitRowHere{{.hold = pad::AUDITION, .hold2 = pad::AUDITION, .input = gbtn::Y_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MOVE_KIT_ROW_HERE, .category = Category::ROWS, .applies = applies_kit, .keywords = "reorder drum"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture NoteEditor{{.hold = pad::NOTE, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NOTE_EDITOR, .category = Category::NOTES, .keywords = "menu velocity lock p-lock"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RowEditor{{.hold = pad::AUDITION, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ROW_EDITOR, .category = Category::ROWS, .keywords = "menu note row"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ScaleMode{{.input = gbtn::SCALE_MODE, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_SCALE_MODE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ShowScale{{.input = gbtn::SCALE_MODE, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_SHOW_SCALE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key root"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RootNote{{.hold = pad::AUDITION, .input = gbtn::SCALE_MODE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SET_ROOT_NOTE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key scale"}};
PLACE_SDRAM_RODATA constexpr PadGesture RandomizeDrum{{.hold = gbtn::LOAD, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RANDOMIZE_DRUM_SAMPLE, .category = Category::ROWS, .applies = applies_kitrandom, .keywords = "random kit", .padX = 15, .padY = 2}};
PLACE_SDRAM_RODATA constexpr PadGesture RandomizeAllDrums{{.hold = gbtn::LOAD, .hold2 = gbtn::AFFECT_ENTIRE, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RANDOMIZE_ALL_DRUMS, .category = Category::ROWS, .applies = applies_kitrandom, .keywords = "random kit", .padX = 15, .padY = 2}};
PLACE_SDRAM_RODATA constexpr PadGesture RandomizeHeldDrums{{.hold = gbtn::LOAD, .hold2 = pad::AUDITION, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RANDOMIZE_HELD_ROWS, .category = Category::ROWS, .applies = applies_kitrandom, .keywords = "random kit", .padX = 15, .padY = 2}};
PLACE_SDRAM_RODATA constexpr PadGesture VelocityEditor{{.hold = pad::AUDITION, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NOTE_VELOCITY_EDITOR, .category = Category::NOTES, .keywords = "automation", .padX = 15, .padY = 1}};
PLACE_SDRAM_RODATA constexpr TurnGesture DragKitRow{{.hold = pad::AUDITION, .hold2 = pad::MUTE, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "reorder drum drag"}};
PLACE_SDRAM_RODATA constexpr PadGesture MuteRow{{.input = pad::MUTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MUTE_ROW, .category = Category::ROWS, .keywords = "silence"}};
PLACE_SDRAM_RODATA constexpr PadGesture SilentAudition{{.hold = gbtn::SHIFT, .input = pad::AUDITION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SILENT_AUDITION, .category = Category::ROWS, .keywords = "select row quiet"}};
PLACE_SDRAM_RODATA constexpr PadGesture ResampleRow{{.hold = gbtn::RECORD, .input = pad::AUDITION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RESAMPLE_FROM_ROW, .category = Category::RECORD, .keywords = "record output"}};
PLACE_SDRAM_RODATA constexpr PadGesture AddKitRow{{.input = pad::AUDITION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ADD_KIT_ROW, .category = Category::ROWS, .applies = applies_kit, .keywords = "empty drum new"}};
PLACE_SDRAM_RODATA constexpr PadGesture NoteLength{{.hold = pad::NOTE, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NOTE_LENGTH, .category = Category::NOTES, .keywords = "tie sustain"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RowPitch{{.hold = pad::AUDITION, .hold2 = gbtn::SELECT_ENC, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROW_NOTE_PITCH, .category = Category::ROWS, .keywords = "drum note"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RowProbability{{.hold = pad::AUDITION, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROW_PROBABILITY, .category = Category::ROWS, .keywords = "iterance chance"}};
PLACE_SDRAM_RODATA constexpr TurnGesture NoteProbability{{.hold = pad::NOTE, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_NOTE_PROBABILITY, .category = Category::NOTES, .keywords = "iterance chance"}};
PLACE_SDRAM_RODATA constexpr TurnGesture BrowsePresets{{.input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_BROWSE_PRESETS, .category = Category::SOUND, .applies = applies_noselection, .keywords = "sound patch instrument"}};
PLACE_SDRAM_RODATA constexpr TurnGesture KnobMidiCc{{.hold = gbtn::MOD_ENCODER_0, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_KNOB_MIDI_CC, .category = Category::AUTOMATION, .applies = applies_midi, .keywords = "gold controller"}};
PLACE_SDRAM_RODATA constexpr TurnGesture MoveCcAutomation{{.hold = gbtn::MOD_ENCODER_0, .hold2 = gbtn::SELECT_ENC, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_CC_AUTOMATION, .category = Category::AUTOMATION, .applies = applies_midi, .keywords = "gold controller"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeScreen{{.hold = gbtn::X_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_SCREEN, .category = Category::SCALE, .applies = applies_notkit, .keywords = "scale step"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeInOctave{{.hold = gbtn::X_ENC, .hold2 = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_IN_OCTAVE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "wrap"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Euclidean{{.hold = pad::AUDITION, .hold2 = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_EUCLIDEAN_RHYTHM, .category = Category::NOTES, .keywords = "events steps"}};
PLACE_SDRAM_RODATA constexpr TurnGesture NoteRepeat{{.hold = pad::NOTE, .hold2 = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_NOTE_REPEAT, .category = Category::NOTES, .keywords = "ratchet roll"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeOctave{{.hold = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_OCTAVE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "pitch"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeClip{{.hold = gbtn::SHIFT, .hold2 = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_CLIP, .category = Category::SCALE, .applies = applies_notkit, .keywords = "semitone pitch key"}};
PLACE_SDRAM_RODATA constexpr TurnGesture NudgeSemitone{{.hold = pad::NOTE, .hold2 = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_NOTES_BY_SEMITONE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "accidental pitch"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ClipColour{{.hold = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CLIP_COLOUR, .category = Category::CLIP, .applies = applies_noselection, .keywords = "color hue"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RowColour{{.hold = pad::AUDITION, .hold2 = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROW_COLOUR, .category = Category::ROWS, .applies = applies_kit, .keywords = "color hue"}};
PLACE_SDRAM_RODATA constexpr TurnGesture MoveNotes{{.hold = pad::NOTE, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_NOTES_UP_DOWN, .category = Category::NOTES, .keywords = "pitch"}};
PLACE_SDRAM_RODATA constexpr TurnGesture NoteVelocity{{.hold = pad::NOTE, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_NOTE_VELOCITY, .category = Category::NOTES, .keywords = "loudness"}};
PLACE_SDRAM_RODATA constexpr TurnGesture NudgeNotes{{.hold = pad::NOTE, .hold2 = gbtn::X_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_NUDGE_NOTES, .category = Category::NOTES, .keywords = "timing shift"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RowLength{{.hold = pad::AUDITION, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROW_LENGTH, .category = Category::ROWS, .keywords = "polymeter loop"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RotateRow{{.hold = pad::AUDITION, .hold2 = gbtn::X_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROTATE_ROW, .category = Category::ROWS, .keywords = "shift"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Quantize{{.hold = pad::AUDITION, .input = gbtn::TEMPO_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_QUANTIZE_HUMANIZE, .category = Category::NOTES, .applies = applies_quantize, .keywords = "timing"}};
PLACE_SDRAM_RODATA constexpr TurnGesture DrumParam{{.hold = pad::AUDITION, .input = gbtn::MOD_ENCODER_0, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MIDI_GATE_DRUM_PARAM, .category = Category::ROWS, .applies = applies_kit, .keywords = "knob"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClearClip{{.hold = gbtn::X_ENC, .input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLEAR_CLIP, .category = Category::CLIP, .keywords = "delete notes erase", .run = run_clear_instrument_clip}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SoundMenu{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SOUND_MENU, .category = Category::SOUND, .keywords = "editor settings"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture AffectEntire{{.input = gbtn::AFFECT_ENTIRE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_AFFECT_ENTIRE, .category = Category::ROWS, .applies = applies_kit, .keywords = "whole kit"}};
PLACE_SDRAM_RODATA constexpr PadGesture SelectNotes{{.hold = gbtn::LEARN, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SELECT_NOTES, .category = Category::NOTES, .keywords = "range region area two pads"}};
PLACE_SDRAM_RODATA constexpr PadGesture SelectRows{{.hold = gbtn::LEARN, .input = pad::AUDITION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NARROW_SELECTED_ROWS, .category = Category::ROWS, .keywords = "range selection"}};
PLACE_SDRAM_RODATA constexpr TurnGesture MoveSelection{{.input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_SELECTION, .category = Category::NOTES, .applies = applies_selection, .keywords = "notes range shift"}};
PLACE_SDRAM_RODATA constexpr TurnGesture DuplicateSelection{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_DUPLICATE_SELECTION, .category = Category::NOTES, .applies = applies_selection, .keywords = "notes range copy"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeSelection{{.input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_SELECTION, .category = Category::NOTES, .applies = applies_selection, .keywords = "notes range scale step"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SelectionSemitone{{.hold = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SELECTION_BY_SEMITONE, .category = Category::NOTES, .applies = applies_selection, .keywords = "transpose notes range"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SelectionOctave{{.hold = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SELECTION_BY_OCTAVE, .category = Category::NOTES, .applies = applies_selection, .keywords = "transpose notes range"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SelectionVelocity{{.input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SELECTION_VELOCITY, .category = Category::NOTES, .applies = applies_selection, .keywords = "notes range loudness"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeleteSelection{{.hold = gbtn::SHIFT, .input = gbtn::SAVE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DELETE_SELECTED_NOTES, .category = Category::NOTES, .applies = applies_selection, .keywords = "range erase"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeselectNotes{{.input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DESELECT_TIME, .category = Category::NOTES, .applies = applies_selection, .keywords = "end selection done exit", .run = run_deselect_notes}};
PLACE_SDRAM_RODATA constexpr ButtonGesture EndSelection{{.input = gbtn::LEARN, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_END_SELECTION, .category = Category::NOTES, .applies = applies_selection, .keywords = "deselect range"}};
} // namespace instrumentClip
namespace automation {
PLACE_SDRAM_RODATA constexpr ButtonGesture Overview{{.hold = gbtn::SHIFT, .input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_AUTOMATION_OVERVIEW, .category = Category::AUTOMATION, .keywords = "params", .run = run_automation_overview}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SongView{{.input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SONG_VIEW, .category = Category::VIEWS, .keywords = "session arranger", .run = run_song_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture KeyboardView{{.input = gbtn::KEYBOARD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_KEYBOARD_VIEW, .category = Category::VIEWS, .applies = applies_instrument, .run = run_keyboard_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipView{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_BACK_TO_CLIP_VIEW, .category = Category::VIEWS, .keywords = "exit", .run = run_automation_to_clip}};
PLACE_SDRAM_RODATA constexpr ButtonGesture LoopView{{.hold = gbtn::SHIFT, .input = gbtn::CROSS_SCREEN_EDIT, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_LOOP_VIEW, .category = Category::PLAYBACK, .applies = applies_instrument, .keywords = "play window bar"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture CopyAutomation{{.hold = gbtn::LEARN, .input = gbtn::X_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_COPY_AUTOMATION, .category = Category::AUTOMATION, .keywords = "param"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PasteAutomation{{.hold = gbtn::LEARN, .hold2 = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PASTE_AUTOMATION, .category = Category::AUTOMATION, .keywords = "param"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DoubleClip{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DOUBLE_CLIP, .category = Category::CLIP, .applies = applies_instrument, .keywords = "multiply length"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClearAutomation{{.hold = gbtn::X_ENC, .input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLEAR_AUTOMATION, .category = Category::AUTOMATION, .keywords = "delete param", .run = run_clear_automation}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SoundMenu{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SOUND_MENU, .category = Category::SOUND, .keywords = "editor"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture FoldVelocity{{.input = gbtn::AFFECT_ENTIRE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_FOLD_VELOCITY_EDITOR, .category = Category::NOTES, .applies = applies_instrument, .keywords = "note"}};
PLACE_SDRAM_RODATA constexpr PadGesture Interpolation{{.hold = gbtn::SHIFT, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_INTERPOLATION, .category = Category::AUTOMATION, .keywords = "smooth ramp", .padX = 0, .padY = 6}};
PLACE_SDRAM_RODATA constexpr PadGesture PadSelection{{.hold = gbtn::SHIFT, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PAD_SELECTION_MODE, .category = Category::AUTOMATION, .keywords = "step", .padX = 0, .padY = 7}};
PLACE_SDRAM_RODATA constexpr PadGesture VelocityEditor{{.hold = pad::AUDITION, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NOTE_VELOCITY_EDITOR, .category = Category::NOTES, .applies = applies_instrument, .padX = 15, .padY = 1}};
PLACE_SDRAM_RODATA constexpr PadGesture PickParam{{.hold = gbtn::SHIFT, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PICK_PARAM_TO_AUTOMATE, .category = Category::AUTOMATION, .keywords = "shortcut"}};
PLACE_SDRAM_RODATA constexpr PadGesture SilentAudition{{.hold = gbtn::SHIFT, .input = pad::AUDITION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SILENT_AUDITION, .category = Category::ROWS, .applies = applies_instrument}};
PLACE_SDRAM_RODATA constexpr TurnGesture ShiftAutomation{{.hold = gbtn::Y_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SHIFT_AUTOMATION, .category = Category::AUTOMATION, .keywords = "move rotate"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RowLength{{.hold = pad::AUDITION, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROW_LENGTH, .category = Category::ROWS, .applies = applies_instrument}};
PLACE_SDRAM_RODATA constexpr TurnGesture NoteVelocity{{.hold = pad::NOTE, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_NOTE_VELOCITY, .category = Category::NOTES, .applies = applies_instrument}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeOctave{{.hold = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_OCTAVE, .category = Category::SCALE, .applies = applies_instrument, .keywords = "pitch"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ClipColour{{.hold = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CLIP_COLOUR, .category = Category::CLIP, .applies = applies_clip_automation, .keywords = "color"}};
PLACE_SDRAM_RODATA constexpr TurnGesture StepValue{{.hold = pad::GRID, .input = gbtn::MOD_ENCODER_0, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SET_STEP_VALUE, .category = Category::AUTOMATION, .keywords = "automation gold"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ParamValue{{.input = gbtn::MOD_ENCODER_0, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SET_VALUE_RECORD, .category = Category::AUTOMATION, .keywords = "automation gold"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture CopyKnobAutomation{{.hold = gbtn::LEARN, .input = gbtn::MOD_ENCODER_0, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_COPY_KNOB_AUTOMATION, .category = Category::AUTOMATION, .keywords = "gold"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PasteKnobAutomation{{.hold = gbtn::LEARN, .hold2 = gbtn::SHIFT, .input = gbtn::MOD_ENCODER_0, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PASTE_KNOB_AUTOMATION, .category = Category::AUTOMATION, .keywords = "gold"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeleteKnobAutomation{{.hold = gbtn::SHIFT, .input = gbtn::MOD_ENCODER_0, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DELETE_KNOB_AUTOMATION, .category = Category::AUTOMATION, .keywords = "gold clear"}};
PLACE_SDRAM_RODATA constexpr TurnGesture FastParamSelect{{.hold = gbtn::SHIFT, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_FAST_PARAM_SELECT, .category = Category::AUTOMATION}};
PLACE_SDRAM_RODATA constexpr TurnGesture SelectParam{{.input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SELECT_PARAM, .category = Category::AUTOMATION, .keywords = "automation"}};
} // namespace automation
namespace keyboard {
PLACE_SDRAM_RODATA constexpr ButtonGesture SelectScale{{.hold = gbtn::SHIFT, .input = gbtn::SCALE_MODE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SELECT_SCALE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ScaleMode{{.input = gbtn::SCALE_MODE, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_SCALE_MODE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RootNote{{.hold = pad::NOTE, .input = gbtn::SCALE_MODE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SET_ROOT_NOTE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture CycleScales{{.hold = gbtn::SCALE_MODE, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CYCLE_SCALES, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RootNoteTurn{{.hold = gbtn::SCALE_MODE, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_ROOT_NOTE, .category = Category::SCALE, .applies = applies_notkit, .keywords = "key"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture BackToClip{{.input = gbtn::KEYBOARD, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_BACK_TO_CLIP, .category = Category::VIEWS, .keywords = "exit", .run = run_keyboard_back}};
PLACE_SDRAM_RODATA constexpr TurnGesture Layout{{.hold = gbtn::KEYBOARD, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_KEYBOARD_LAYOUT, .category = Category::KEYBOARD, .keywords = "isomorphic piano chord"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SongView{{.input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SONG_VIEW, .category = Category::VIEWS, .keywords = "session arranger", .run = run_song_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToggleOverlay{{.hold = gbtn::SHIFT, .input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_SHORTCUT_TOGGLE_OVERLAY, .category = Category::KEYBOARD, .applies = applies_notkit, .keywords = "ghost harmony chord guide reference", .run = run_toggle_overlay}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipView{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_BACK_TO_CLIP_VIEW, .category = Category::VIEWS, .keywords = "clip view exit", .run = run_clip_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToKit{{.input = gbtn::KIT, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_KIT, .category = Category::SOUND, .keywords = "type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToSynth{{.input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_SYNTH, .category = Category::SOUND, .keywords = "type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToMidi{{.input = gbtn::MIDI, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_MIDI, .category = Category::SOUND, .keywords = "type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ToCv{{.input = gbtn::CV, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TO_CV, .category = Category::SOUND, .keywords = "type"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture NewSynth{{.hold = gbtn::SHIFT, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NEW_SYNTH, .category = Category::SOUND, .keywords = "create", .run = run_keyboard_new_synth}};
PLACE_SDRAM_RODATA constexpr ButtonGesture NewKit{{.hold = gbtn::SHIFT, .input = gbtn::KIT, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NEW_KIT, .category = Category::SOUND, .keywords = "create drums", .run = run_keyboard_new_kit}};
PLACE_SDRAM_RODATA constexpr ButtonGesture BrowseDrumSample{{.hold = pad::NOTE, .input = gbtn::LOAD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_BROWSE_DRUM_SAMPLE, .category = Category::ROWS, .applies = applies_kit, .keywords = "file"}};
PLACE_SDRAM_RODATA constexpr PadGesture Resample{{.hold = gbtn::RECORD, .input = pad::NOTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RESAMPLE, .category = Category::RECORD, .keywords = "record output"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Colours{{.hold = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_PAD_COLOURS, .category = Category::KEYBOARD, .keywords = "color hue"}};
PLACE_SDRAM_RODATA constexpr TurnGesture RowInterval{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROW_INTERVAL, .category = Category::KEYBOARD, .applies = applies_isolayout, .keywords = "step isomorphic in key"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ChordMode{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CHORD_ROWS_COLUMNS, .category = Category::KEYBOARD, .applies = applies_chordkb, .keywords = "mode layout"}};
PLACE_SDRAM_RODATA constexpr TurnGesture DrumZoom{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ZOOM_DRUM_PADS, .category = Category::KEYBOARD, .applies = applies_drumkb, .keywords = "size velocity"}};
PLACE_SDRAM_RODATA constexpr TurnGesture DrumZoomX{{.hold = gbtn::X_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ZOOM_DRUM_PADS, .category = Category::KEYBOARD, .applies = applies_drumkb, .keywords = "size velocity"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ChordVoicing{{.hold = gbtn::X_ENC, .hold2 = pad::NOTE, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CHORD_VOICING, .category = Category::KEYBOARD, .applies = applies_chordlib, .keywords = "library"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ColumnFunction{{.hold = pad::GRID, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SIDEBAR_FUNCTION, .category = Category::KEYBOARD, .applies = applies_columns, .keywords = "controls"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ColumnSetting{{.hold = pad::GRID, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SIDEBAR_COLUMN_SETTING, .category = Category::KEYBOARD, .applies = applies_columns, .keywords = "velocity mod min max scale"}};
PLACE_SDRAM_RODATA constexpr PadGesture ChordMemory{{.input = pad::GRID, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_CHORD_MEMORY, .category = Category::KEYBOARD, .applies = applies_columns, .keywords = "sidebar column shift overwrite"}};
} // namespace keyboard
namespace audioClip {
PLACE_SDRAM_RODATA constexpr ButtonGesture SongView{{.input = gbtn::SESSION_VIEW, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_SONG_VIEW, .category = Category::VIEWS, .keywords = "session arranger", .run = run_song_view}};
PLACE_SDRAM_RODATA constexpr PadGesture RunMacro{{.hold = gbtn::SESSION_VIEW, .input = pad::MUTE, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_RUN_SESSION_MACRO, .category = Category::SONG, .keywords = "sidebar"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture AutomationView{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_AUTOMATION_VIEW, .category = Category::VIEWS, .keywords = "param", .run = run_automation_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture LengthToSample{{.hold = gbtn::Y_ENC, .input = gbtn::X_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LENGTH_TO_SAMPLE, .category = Category::CLIP, .keywords = "remove timestretch", .run = run_length_to_sample}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SoundMenu{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SOUND_MENU, .category = Category::SOUND, .keywords = "editor"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClearClip{{.hold = gbtn::X_ENC, .input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLEAR_CLIP, .category = Category::CLIP, .keywords = "delete sample", .run = run_clear_audio_clip}};
PLACE_SDRAM_RODATA constexpr PadGesture GrabTempo{{.hold = gbtn::TEMPO_ENC, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_TEMPO_FROM_CLIP, .category = Category::PLAYBACK, .keywords = "grab bpm"}};
PLACE_SDRAM_RODATA constexpr PadGesture EndPoint{{.input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SET_END_POINT, .category = Category::CLIP, .keywords = "marker trim"}};
PLACE_SDRAM_RODATA constexpr PadGesture TrimStart{{.input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_TRIM_START, .category = Category::CLIP, .applies = applies_trimstart, .keywords = "marker"}};
PLACE_SDRAM_RODATA constexpr TurnGesture MoveToTrack{{.hold = gbtn::SHIFT, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_TO_AUDIO_TRACK, .category = Category::CLIP}};
PLACE_SDRAM_RODATA constexpr TurnGesture OutputMode{{.input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_AUDIO_OUTPUT_MODE, .category = Category::CLIP, .keywords = "monitor"}};
PLACE_SDRAM_RODATA constexpr TurnGesture LengthNoStretch{{.hold = gbtn::SHIFT, .hold2 = gbtn::X_ENC, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_LENGTH_NO_TIMESTRETCH, .category = Category::CLIP, .keywords = "crop"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ClipColour{{.hold = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CLIP_COLOUR, .category = Category::CLIP, .keywords = "color"}};
} // namespace audioClip
namespace session {
PLACE_SDRAM_RODATA constexpr ButtonGesture EnterClip{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ENTER_CLIP, .category = Category::SONG, .keywords = "edit", .run = run_session_enter_clip}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RecordArrangement{{.hold = gbtn::RECORD, .input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RECORD_ARRANGEMENT, .category = Category::RECORD, .keywords = "arranger"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipToArranger{{.hold = pad::CLIP, .input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_COPY_CLIP_TO_ARRANGER, .category = Category::ARRANGER, .applies = applies_rows}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ArrangerView{{.input = gbtn::SESSION_VIEW, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_ARRANGER_VIEW, .category = Category::VIEWS, .keywords = "timeline", .run = run_arranger_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture AffectEntire{{.input = gbtn::AFFECT_ENTIRE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_AFFECT_ENTIRE, .category = Category::SONG, .keywords = "song knobs"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RecordArming{{.input = gbtn::RECORD, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_RECORD_ARMING, .category = Category::RECORD, .keywords = "arm"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ExportStems{{.hold = gbtn::SAVE, .input = gbtn::RECORD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_EXPORT_CLIP_STEMS, .category = Category::RECORD, .keywords = "bounce render", .run = run_export_clip_stems}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeleteClip{{.hold = pad::CLIP, .input = gbtn::SAVE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DELETE_CLIP, .category = Category::SONG, .keywords = "remove"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SectionRepeats{{.hold = pad::SECTION, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SECTION_REPEATS, .category = Category::SONG, .keywords = "loop count infinite"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipSettings{{.hold = pad::CLIP, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLIP_SETTINGS, .category = Category::SONG, .keywords = "menu audio convert rename launch"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SongFx{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SONG_FX_MENU, .category = Category::SOUND, .keywords = "master global"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipType{{.hold = pad::CLIP, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_CLIP_TYPE, .category = Category::SOUND, .keywords = "kit midi cv"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipPreset{{.hold = pad::CLIP, .hold2 = gbtn::LOAD, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LOAD_PRESET_INTO_CLIP, .category = Category::SOUND, .keywords = "kit"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PerformanceView{{.input = gbtn::KEYBOARD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PERFORMANCE_VIEW, .category = Category::VIEWS, .keywords = "fx", .run = run_performance_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ShowScale{{.input = gbtn::Y_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SHOW_SCALE, .category = Category::SCALE, .keywords = "key root", .run = run_show_scale}};
PLACE_SDRAM_RODATA constexpr PadGesture Overdub{{.hold = gbtn::RECORD, .input = pad::EMPTY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_OVERDUB_CLIP, .category = Category::RECORD, .applies = applies_rows, .keywords = "record loop row below"}};
PLACE_SDRAM_RODATA constexpr PadGesture GrabTempo{{.hold = gbtn::TEMPO_ENC, .input = pad::CLIP, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_TEMPO_FROM_CLIP, .category = Category::PLAYBACK, .applies = applies_rows, .keywords = "bpm"}};
PLACE_SDRAM_RODATA constexpr PadGesture NewClip{{.input = pad::EMPTY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NEW_CLIP, .category = Category::SONG, .keywords = "create"}};
PLACE_SDRAM_RODATA constexpr PadGesture CloneClip{{.hold = pad::CLIP, .input = pad::EMPTY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_COPY_CLIP, .category = Category::SONG, .keywords = "clone duplicate"}};
PLACE_SDRAM_RODATA constexpr PadGesture LaunchSectionNow{{.hold = gbtn::SHIFT, .input = pad::SECTION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LAUNCH_SECTION_NOW, .category = Category::SONG, .applies = applies_grid, .keywords = "immediate"}};
PLACE_SDRAM_RODATA constexpr PadGesture ArmSection{{.input = pad::SECTION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ARM_SECTION, .category = Category::SONG, .keywords = "launch"}};
PLACE_SDRAM_RODATA constexpr PadGesture ChangeSection{{.hold = gbtn::SHIFT, .input = pad::SECTION, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_CLIP_SECTION, .category = Category::SONG, .applies = applies_rows, .keywords = "group"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SectionRepeatsTurn{{.hold = pad::SECTION, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_SECTION_REPEATS, .category = Category::SONG}};
PLACE_SDRAM_RODATA constexpr TurnGesture ClipPresetTurn{{.hold = pad::CLIP, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_BROWSE_CLIP_PRESET, .category = Category::SOUND, .keywords = "sound"}};
PLACE_SDRAM_RODATA constexpr TurnGesture Layout{{.hold = gbtn::SESSION_VIEW, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ROWS_GRID_LAYOUT, .category = Category::VIEWS, .keywords = "view"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ArmNextSection{{.input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_ARM_NEXT_SECTION, .category = Category::SONG, .keywords = "launch"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeSong{{.hold = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_SONG, .category = Category::SCALE, .keywords = "pitch key"}};
PLACE_SDRAM_RODATA constexpr TurnGesture MoveSection{{.hold = pad::SECTION, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_SECTION, .category = Category::SONG, .applies = applies_grid, .keywords = "reorder"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ClipColour{{.hold = pad::CLIP, .hold2 = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CLIP_COLOUR, .category = Category::SONG, .applies = applies_rows, .keywords = "color"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TrackColour{{.hold = pad::CLIP, .hold2 = gbtn::SHIFT, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRACK_COLOUR, .category = Category::SONG, .applies = applies_grid, .keywords = "color hue column"}};
PLACE_SDRAM_RODATA constexpr TurnGesture DragClip{{.hold = pad::CLIP, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_DRAG_CLIP, .category = Category::SONG, .keywords = "move"}};
PLACE_SDRAM_RODATA constexpr TurnGesture InsertEmptyPad{{.hold = pad::CLIP, .hold2 = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_INSERT_EMPTY_PAD, .category = Category::SONG, .applies = applies_grid, .keywords = "insert gap push down make room"}};
PLACE_SDRAM_RODATA constexpr TurnGesture ReorderTrack{{.hold = pad::CLIP, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_REORDER_TRACK, .category = Category::SONG, .applies = applies_grid, .keywords = "move"}};
PLACE_SDRAM_RODATA constexpr PadGesture SoloClip{{.hold = gbtn::X_ENC, .input = pad::CLIP, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SOLO_CLIP, .category = Category::SONG, .applies = applies_grid}};
PLACE_SDRAM_RODATA constexpr PadGesture LaunchClipNow{{.hold = gbtn::SHIFT, .input = pad::CLIP, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LAUNCH_CLIP_NOW, .category = Category::SONG, .applies = applies_grid, .keywords = "immediate"}};
PLACE_SDRAM_RODATA constexpr PadGesture ArmClipGrid{{.hold = gbtn::RECORD, .input = pad::CLIP, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ARM_FOR_RECORDING, .category = Category::RECORD, .applies = applies_grid, .keywords = "record"}};
} // namespace session
namespace arranger {
PLACE_SDRAM_RODATA constexpr ButtonGesture SongView{{.input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SONG_VIEW, .category = Category::VIEWS, .keywords = "session", .run = run_session_view}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClipToSession{{.hold = pad::CLIP, .input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MOVE_CLIP_TO_SESSION, .category = Category::ARRANGER}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ArrangerAutomation{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ARRANGER_AUTOMATION, .category = Category::AUTOMATION, .keywords = "param", .run = run_arranger_automation}};
PLACE_SDRAM_RODATA constexpr ButtonGesture AffectEntire{{.input = gbtn::AFFECT_ENTIRE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_AFFECT_ENTIRE, .category = Category::ARRANGER, .keywords = "song knobs"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture FollowPlayhead{{.input = gbtn::CROSS_SCREEN_EDIT, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_FOLLOW_PLAYHEAD, .category = Category::ARRANGER, .keywords = "auto scroll jump back return cursor"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ExportMixdown{{.hold = gbtn::SAVE, .input = gbtn::RECORD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_EXPORT_MIXDOWN_STEMS, .category = Category::RECORD, .keywords = "bounce render", .run = run_export_mixdown}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RecordArming{{.input = gbtn::RECORD, .action = Action::HOLD, .name = l10n::String::STRING_FOR_GESTURE_RECORD_ARMING, .category = Category::RECORD, .keywords = "arm"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeleteTrack{{.hold = pad::AUDITION, .input = gbtn::SAVE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DELETE_TRACK, .category = Category::ARRANGER, .keywords = "remove"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture TrackToAudio{{.hold = pad::AUDITION, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CONVERT_TRACK_TO_AUDIO, .category = Category::ARRANGER}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SongFx{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SONG_FX_MENU, .category = Category::SOUND, .applies = applies_notimeselection, .keywords = "master global"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture TrackType{{.hold = pad::AUDITION, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_TRACK_TYPE, .category = Category::SOUND, .keywords = "kit midi cv"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture TrackPreset{{.hold = pad::AUDITION, .hold2 = gbtn::LOAD, .input = gbtn::SYNTH, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LOAD_PRESET_INTO_TRACK, .category = Category::SOUND, .keywords = "kit"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClearArrangement{{.hold = gbtn::X_ENC, .input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLEAR_ARRANGEMENT, .category = Category::ARRANGER, .applies = applies_notimeselection, .keywords = "delete", .run = run_clear_arrangement}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PerformanceView{{.input = gbtn::KEYBOARD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PERFORMANCE_VIEW, .category = Category::VIEWS, .keywords = "fx", .run = run_performance_view}};
PLACE_SDRAM_RODATA constexpr PadGesture RenameTrack{{.hold = pad::AUDITION, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RENAME_TRACK, .category = Category::ARRANGER, .keywords = "name", .padX = 11, .padY = 5}};
PLACE_SDRAM_RODATA constexpr PadGesture SoloTrack{{.hold = gbtn::X_ENC, .input = pad::MUTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SOLO_TRACK, .category = Category::ARRANGER}};
PLACE_SDRAM_RODATA constexpr PadGesture MuteTrack{{.input = pad::MUTE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MUTE_TRACK, .category = Category::ARRANGER}};
PLACE_SDRAM_RODATA constexpr PadGesture MakeUnique{{.hold = gbtn::SHIFT, .input = pad::CLIP, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MAKE_CLIP_UNIQUE, .category = Category::ARRANGER, .keywords = "white clone instance slice fill range"}};
PLACE_SDRAM_RODATA constexpr PadGesture MakeSection{{.hold = gbtn::SHIFT, .input = pad::CLIP, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MAKE_CLIP_SECTION, .category = Category::ARRANGER, .keywords = "white unique colour session"}};
PLACE_SDRAM_RODATA constexpr PadGesture InstanceLength{{.hold = pad::CLIP, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLIP_INSTANCE_LENGTH, .category = Category::ARRANGER, .keywords = "stretch shorten start trim"}};
PLACE_SDRAM_RODATA constexpr PadGesture CopyInstance{{.hold = pad::CLIP, .hold2 = gbtn::SHIFT, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_COPY_CLIP_INSTANCE, .category = Category::ARRANGER, .keywords = "duplicate clone"}};
PLACE_SDRAM_RODATA constexpr TurnGesture InstanceClip{{.hold = pad::CLIP, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_CHANGE_INSTANCE_CLIP, .category = Category::ARRANGER}};
PLACE_SDRAM_RODATA constexpr TurnGesture DragInstance{{.hold = pad::CLIP, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_DRAG_CLIP_INSTANCE, .category = Category::ARRANGER, .keywords = "move position time"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TrackPresetTurn{{.hold = pad::AUDITION, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_BROWSE_TRACK_PRESET, .category = Category::SOUND, .keywords = "sound"}};
PLACE_SDRAM_RODATA constexpr TurnGesture InsertTime{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_INSERT_DELETE_TIME, .category = Category::ARRANGER, .applies = applies_notimeselection, .keywords = "space"}};
PLACE_SDRAM_RODATA constexpr TurnGesture TransposeSong{{.hold = gbtn::Y_ENC, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_TRANSPOSE_SONG, .category = Category::SCALE, .keywords = "pitch key"}};
PLACE_SDRAM_RODATA constexpr TurnGesture MoveTrack{{.hold = pad::AUDITION, .input = gbtn::Y_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_MOVE_TRACK, .category = Category::ARRANGER, .keywords = "reorder"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture PlayFromPad{{.hold = pad::CLIP, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PLAY_FROM_PAD, .category = Category::PLAYBACK, .keywords = "selection position start here"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SwitchToArrangement{{.hold = gbtn::X_ENC, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SWITCH_TO_ARRANGEMENT, .category = Category::ARRANGER, .keywords = "session playing"}};
PLACE_SDRAM_RODATA constexpr PadGesture SelectTime{{.hold = gbtn::LEARN, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SELECT_TIME, .category = Category::ARRANGER, .keywords = "range bars region two pads cut"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture CutTime{{.hold = gbtn::SHIFT, .input = gbtn::SAVE, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CUT_OUT_SELECTED_TIME, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "delete remove bars close gap splice"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SelectionTime{{.hold = gbtn::SHIFT, .input = gbtn::X_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_INSERT_GAP_CUT_SELECTION, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "insert silence empty bars space delete"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ClearTime{{.hold = gbtn::X_ENC, .input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_CLEAR_SELECTED_TIME, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "delete erase hole"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture EndTimeSelection{{.input = gbtn::LEARN, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_END_SELECTION, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "deselect range"}};
PLACE_SDRAM_RODATA constexpr PadGesture MoveTime{{.hold = pad::CLIP, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_MOVE_SELECTED_TIME, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "selection drag rearrange reorder part section"}};
PLACE_SDRAM_RODATA constexpr PadGesture CopyTime{{.hold = pad::CLIP, .hold2 = gbtn::SHIFT, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_COPY_SELECTED_TIME, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "selection duplicate repeat part section"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture LoopTime{{.hold = pad::CLIP, .input = gbtn::PLAY, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LOOP_SELECTED_TIME, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "selection cycle repeat playback focus", .run = run_loop_time}};
PLACE_SDRAM_RODATA constexpr PadGesture OpenClipInLoop{{.input = pad::CLIP, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_OPEN_CLIP_IN_LOOP, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "enter edit focus selection loop"}};
PLACE_SDRAM_RODATA constexpr TurnGesture SelectPart{{.hold = gbtn::LEARN, .input = gbtn::SELECT_ENC, .action = Action::TURN, .name = l10n::String::STRING_FOR_GESTURE_SELECT_PART, .category = Category::ARRANGER, .keywords = "section verse chorus intro structure marker jump"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture NamePart{{.hold = gbtn::LEARN, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_NAME_PART, .category = Category::ARRANGER, .keywords = "section verse chorus marker label rename delete"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SwitchVersion{{.hold = gbtn::LEARN, .input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SWITCH_ARRANGEMENT_VERSION, .category = Category::ARRANGER, .keywords = "version alternative compare ab b copy try experiment", .run = run_switch_version}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeleteVersion{{.hold = gbtn::LEARN, .hold2 = gbtn::SHIFT, .input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DELETE_ARRANGEMENT_VERSION, .category = Category::ARRANGER, .keywords = "version alternative ab b forget remove", .run = run_delete_version}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SelectionActions{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SELECTION_ACTIONS, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "menu cut clear gap duplicate unique white loop name part deselect", .run = run_selection_actions}};
PLACE_SDRAM_RODATA constexpr ButtonGesture DeselectTime{{.input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_DESELECT_TIME, .category = Category::ARRANGER, .applies = applies_timeselection, .keywords = "end selection done exit", .run = run_deselect_time}};
PLACE_SDRAM_RODATA constexpr ButtonGesture EditPadAlone{{.hold = gbtn::SHIFT, .hold2 = pad::CLIP, .input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_EDIT_PAD_ALONE, .category = Category::ARRANGER, .keywords = "single one bar pad variation unique white slice open enter"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture OpenHeldClip{{.hold = pad::CLIP, .input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_OPEN_HELD_CLIP, .category = Category::ARRANGER, .keywords = "enter edit single pad zoom"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture InstanceActions{{.hold = pad::CLIP, .input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_INSTANCE_ACTIONS, .category = Category::ARRANGER, .keywords = "menu split open unique section session delete"}};
} // namespace arranger
namespace performance {
PLACE_SDRAM_RODATA constexpr ButtonGesture EnterClip{{.input = gbtn::CLIP_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_ENTER_CLIP, .category = Category::VIEWS, .keywords = "edit", .run = run_performance_enter_clip}};
PLACE_SDRAM_RODATA constexpr ButtonGesture RecordArrangement{{.hold = gbtn::RECORD, .input = gbtn::SESSION_VIEW, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RECORD_ARRANGEMENT, .category = Category::RECORD, .keywords = "arranger"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SongView{{.input = gbtn::SESSION_VIEW, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_SONG_VIEW, .category = Category::VIEWS, .keywords = "session arranger exit", .run = run_leave_performance}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ResetFx{{.hold = gbtn::X_ENC, .input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_RESET_PERFORMANCE_FX, .category = Category::SOUND, .keywords = "performance clear held", .run = run_reset_performance_fx}};
PLACE_SDRAM_RODATA constexpr ButtonGesture LeaveEditing{{.input = gbtn::BACK, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LEAVE_EDITING_MODE, .category = Category::SOUND, .keywords = "performance exit"}};
PLACE_SDRAM_RODATA constexpr ButtonGesture SaveLayout{{.hold = gbtn::SAVE, .input = gbtn::KEYBOARD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SAVE_FX_LAYOUT, .category = Category::FILES, .keywords = "performance defaults", .run = run_save_performance_layout}};
PLACE_SDRAM_RODATA constexpr ButtonGesture LoadLayout{{.hold = gbtn::LOAD, .input = gbtn::KEYBOARD, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_LOAD_FX_LAYOUT, .category = Category::FILES, .keywords = "performance defaults", .run = run_load_performance_layout}};
PLACE_SDRAM_RODATA constexpr ButtonGesture FxMenu{{.input = gbtn::SELECT_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PERFORM_FX_MENU, .category = Category::SOUND, .keywords = "performance settings", .run = run_performance_fx_menu}};
PLACE_SDRAM_RODATA constexpr ButtonGesture EditingMode{{.input = gbtn::CROSS_SCREEN_EDIT, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_PERFORMANCE_EDITING_MODE, .category = Category::SOUND, .keywords = "performance values params", .run = run_performance_editing_mode}};
PLACE_SDRAM_RODATA constexpr ButtonGesture Leave{{.input = gbtn::KEYBOARD, .action = Action::TAP, .name = l10n::String::STRING_FOR_GESTURE_LEAVE_PERFORMANCE_VIEW, .category = Category::VIEWS, .keywords = "exit song arranger", .run = run_leave_performance}};
PLACE_SDRAM_RODATA constexpr ButtonGesture ShowScale{{.input = gbtn::Y_ENC, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_SHOW_SCALE, .category = Category::SCALE, .keywords = "key root", .run = run_show_scale}};
PLACE_SDRAM_RODATA constexpr PadGesture FxParamMenu{{.hold = gbtn::SHIFT, .input = pad::GRID, .action = Action::PRESS, .name = l10n::String::STRING_FOR_GESTURE_FX_PARAM_MENU, .category = Category::SOUND, .keywords = "performance shortcut"}};
} // namespace performance
// clang-format on

// Every input has a command search name
constexpr Gesture const* kAll[] = {
    &performance::EnterClip,
    &performance::RecordArrangement,
    &performance::SongView,
    &performance::ResetFx,
    &performance::LeaveEditing,
    &performance::SaveLayout,
    &performance::LoadLayout,
    &performance::FxMenu,
    &performance::EditingMode,
    &performance::Leave,
    &performance::ShowScale,
    &performance::FxParamMenu,
    &global::Play,
    &global::RestartPlay,
    &global::RestartPlayCross,
    &global::PlayFromScreen,
    &global::PlayFromScreenCross,
    &global::PlayFromStart,
    &global::PlayFromStartCross,
    &global::PlayRecordOutput,
    &global::RecordOutput,
    &global::Record,
    &global::ClearTempoAutomation,
    &global::ShowSwing,
    &global::ShowTempo,
    &global::SwingInterval,
    &global::NudgeSync,
    &global::SwingAmount,
    &global::ClockOutScale,
    &global::Tempo,
    &global::FineTempo,
    &global::PadBrightness,
    &global::PadRefresh,
    &global::ThresholdRecording,
    &global::SaveSkipback,
    &global::SwapDisplay,
    &global::ExitMenus,
    &global::StickyShift,
    &view::TapTempo,
    &view::MidiLearn,
    &view::SaveSong,
    &view::LoadSong,
    &view::SyncScaling,
    &view::Undo,
    &view::KnobParam,
    &view::ParamLockNotes,
    &view::KnobButton,
    &view::LaunchNow,
    &view::SoloClip,
    &view::ArmClip,
    &timeline::ShowZoom,
    &timeline::Triplets,
    &timeline::Zoom,
    &timeline::Scroll,
    &clip::ClipLength,
    &clip::ShiftContents,
    &clip::ShortcutOverview,
    &instrumentClip::SongView,
    &instrumentClip::SessionMacros,
    &instrumentClip::RunMacro,
    &instrumentClip::AutomationView,
    &instrumentClip::KeyboardView,
    &instrumentClip::CrossScreen,
    &instrumentClip::RecordToRow,
    &instrumentClip::BrowseRowSample,
    &instrumentClip::BrowseOscSample,
    &instrumentClip::ToKit,
    &instrumentClip::ToSynth,
    &instrumentClip::ToMidi,
    &instrumentClip::ToCv,
    &instrumentClip::NewFmSynth,
    &instrumentClip::SynthRow,
    &instrumentClip::MidiRow,
    &instrumentClip::GateRow,
    &instrumentClip::SaveRow,
    &instrumentClip::DeleteRow,
    &instrumentClip::MoveKitRowHere,
    &instrumentClip::NoteEditor,
    &instrumentClip::RowEditor,
    &instrumentClip::ScaleMode,
    &instrumentClip::ShowScale,
    &instrumentClip::RootNote,
    &instrumentClip::RandomizeDrum,
    &instrumentClip::RandomizeAllDrums,
    &instrumentClip::RandomizeHeldDrums,
    &instrumentClip::VelocityEditor,
    &instrumentClip::DragKitRow,
    &instrumentClip::MuteRow,
    &instrumentClip::SilentAudition,
    &instrumentClip::ResampleRow,
    &instrumentClip::AddKitRow,
    &instrumentClip::NoteLength,
    &instrumentClip::RowPitch,
    &instrumentClip::RowProbability,
    &instrumentClip::NoteProbability,
    &instrumentClip::BrowsePresets,
    &instrumentClip::KnobMidiCc,
    &instrumentClip::MoveCcAutomation,
    &instrumentClip::TransposeScreen,
    &instrumentClip::TransposeInOctave,
    &instrumentClip::Euclidean,
    &instrumentClip::NoteRepeat,
    &instrumentClip::TransposeOctave,
    &instrumentClip::TransposeClip,
    &instrumentClip::NudgeSemitone,
    &instrumentClip::ClipColour,
    &instrumentClip::RowColour,
    &instrumentClip::MoveNotes,
    &instrumentClip::NoteVelocity,
    &instrumentClip::NudgeNotes,
    &instrumentClip::RowLength,
    &instrumentClip::RotateRow,
    &instrumentClip::Quantize,
    &instrumentClip::DrumParam,
    &instrumentClip::ClearClip,
    &instrumentClip::SoundMenu,
    &instrumentClip::AffectEntire,
    &instrumentClip::SelectNotes,
    &instrumentClip::SelectRows,
    &instrumentClip::MoveSelection,
    &instrumentClip::DuplicateSelection,
    &instrumentClip::TransposeSelection,
    &instrumentClip::SelectionSemitone,
    &instrumentClip::SelectionOctave,
    &instrumentClip::SelectionVelocity,
    &instrumentClip::DeleteSelection,
    &instrumentClip::DeselectNotes,
    &instrumentClip::EndSelection,
    &automation::Overview,
    &automation::SongView,
    &automation::KeyboardView,
    &automation::ClipView,
    &automation::LoopView,
    &automation::CopyAutomation,
    &automation::PasteAutomation,
    &automation::DoubleClip,
    &automation::ClearAutomation,
    &automation::SoundMenu,
    &automation::FoldVelocity,
    &automation::Interpolation,
    &automation::PadSelection,
    &automation::VelocityEditor,
    &automation::PickParam,
    &automation::SilentAudition,
    &automation::ShiftAutomation,
    &automation::RowLength,
    &automation::NoteVelocity,
    &automation::TransposeOctave,
    &automation::ClipColour,
    &automation::StepValue,
    &automation::ParamValue,
    &automation::CopyKnobAutomation,
    &automation::PasteKnobAutomation,
    &automation::DeleteKnobAutomation,
    &automation::FastParamSelect,
    &automation::SelectParam,
    &keyboard::SelectScale,
    &keyboard::ScaleMode,
    &keyboard::RootNote,
    &keyboard::CycleScales,
    &keyboard::RootNoteTurn,
    &keyboard::BackToClip,
    &keyboard::Layout,
    &keyboard::SongView,
    &keyboard::ToggleOverlay,
    &keyboard::ClipView,
    &keyboard::ToKit,
    &keyboard::ToSynth,
    &keyboard::ToMidi,
    &keyboard::ToCv,
    &keyboard::NewSynth,
    &keyboard::NewKit,
    &keyboard::BrowseDrumSample,
    &keyboard::Resample,
    &keyboard::Colours,
    &keyboard::RowInterval,
    &keyboard::ChordMode,
    &keyboard::DrumZoom,
    &keyboard::DrumZoomX,
    &keyboard::ChordVoicing,
    &keyboard::ColumnFunction,
    &keyboard::ColumnSetting,
    &keyboard::ChordMemory,
    &audioClip::SongView,
    &audioClip::RunMacro,
    &audioClip::AutomationView,
    &audioClip::LengthToSample,
    &audioClip::SoundMenu,
    &audioClip::ClearClip,
    &audioClip::GrabTempo,
    &audioClip::EndPoint,
    &audioClip::TrimStart,
    &audioClip::MoveToTrack,
    &audioClip::OutputMode,
    &audioClip::LengthNoStretch,
    &audioClip::ClipColour,
    &session::EnterClip,
    &session::RecordArrangement,
    &session::ClipToArranger,
    &session::ArrangerView,
    &session::AffectEntire,
    &session::RecordArming,
    &session::ExportStems,
    &session::DeleteClip,
    &session::SectionRepeats,
    &session::ClipSettings,
    &session::SongFx,
    &session::ClipType,
    &session::ClipPreset,
    &session::PerformanceView,
    &session::ShowScale,
    &session::Overdub,
    &session::GrabTempo,
    &session::NewClip,
    &session::CloneClip,
    &session::LaunchSectionNow,
    &session::ArmSection,
    &session::ChangeSection,
    &session::SectionRepeatsTurn,
    &session::ClipPresetTurn,
    &session::Layout,
    &session::ArmNextSection,
    &session::TransposeSong,
    &session::MoveSection,
    &session::ClipColour,
    &session::TrackColour,
    &session::DragClip,
    &session::InsertEmptyPad,
    &session::ReorderTrack,
    &session::SoloClip,
    &session::LaunchClipNow,
    &session::ArmClipGrid,
    &arranger::SongView,
    &arranger::ClipToSession,
    &arranger::ArrangerAutomation,
    &arranger::AffectEntire,
    &arranger::FollowPlayhead,
    &arranger::ExportMixdown,
    &arranger::RecordArming,
    &arranger::DeleteTrack,
    &arranger::TrackToAudio,
    &arranger::SongFx,
    &arranger::TrackType,
    &arranger::TrackPreset,
    &arranger::ClearArrangement,
    &arranger::PerformanceView,
    &arranger::RenameTrack,
    &arranger::SoloTrack,
    &arranger::MuteTrack,
    &arranger::MakeUnique,
    &arranger::MakeSection,
    &arranger::InstanceLength,
    &arranger::CopyInstance,
    &arranger::InstanceClip,
    &arranger::DragInstance,
    &arranger::TrackPresetTurn,
    &arranger::InsertTime,
    &arranger::TransposeSong,
    &arranger::MoveTrack,
    &arranger::PlayFromPad,
    &arranger::SwitchToArrangement,
    &arranger::SelectTime,
    &arranger::CutTime,
    &arranger::SelectionTime,
    &arranger::ClearTime,
    &arranger::EndTimeSelection,
    &arranger::MoveTime,
    &arranger::CopyTime,
    &arranger::LoopTime,
    &arranger::OpenClipInLoop,
    &arranger::SelectPart,
    &arranger::NamePart,
    &arranger::SwitchVersion,
    &arranger::DeleteVersion,
    &arranger::SelectionActions,
    &arranger::DeselectTime,
    &arranger::OpenHeldClip,
    &arranger::EditPadAlone,
    &arranger::InstanceActions,
};
static_assert(isValidGestureTable(kAll));

} // namespace deluge::gui::combos::gesture
