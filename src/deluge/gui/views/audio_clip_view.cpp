/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "gui/views/audio_clip_view.h"
#include "definitions_cxx.hpp"
#include "deluge/model/settings/runtime_feature_settings.h"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/combos/gesture_list.h"
#include "gui/combos/tables.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_minder.h"
#include "model/consequence/consequence_clip_length.h"
#include "model/model_stack.h"
#include "model/sample/sample.h"
#include "model/sample/sample_playback_guide.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include <cstdio>

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

// Gestures handled in this view, for command search (gui/combos/gesture_list.h)
namespace {
PLACE_SDRAM_RODATA constexpr deluge::gui::combos::Gesture const* kGestures[] = {
    &deluge::gui::combos::gesture::audioClip::SongView,       &deluge::gui::combos::gesture::audioClip::RunMacro,
    &deluge::gui::combos::gesture::audioClip::AutomationView, &deluge::gui::combos::gesture::audioClip::LengthToSample,
    &deluge::gui::combos::gesture::audioClip::SoundMenu,      &deluge::gui::combos::gesture::audioClip::ClearClip,
    &deluge::gui::combos::gesture::audioClip::GrabTempo,      &deluge::gui::combos::gesture::audioClip::EndPoint,
    &deluge::gui::combos::gesture::audioClip::TrimStart,      &deluge::gui::combos::gesture::audioClip::MoveToTrack,
    &deluge::gui::combos::gesture::audioClip::OutputMode,     &deluge::gui::combos::gesture::audioClip::LengthNoStretch,
    &deluge::gui::combos::gesture::audioClip::ClipColour,
};
} // namespace

deluge::gui::combos::Gestures deluge::gui::combos::audioClipGestures() {
	return kGestures;
}

extern "C" {
extern uint8_t currentlyAccessingCard;
}

using namespace deluge::gui;

PLACE_SDRAM_BSS AudioClipView audioClipView{};

inline Sample* getSample() {
	AudioClip& clip = AudioClipView::clip();
	if (clip.getCurrentlyRecordingLinearly()) {
		return clip.recorder->sample;
	}
	return static_cast<Sample*>(clip.sampleHolder.audioFile);
}

AudioClip& AudioClipView::clip() {
	return currentSong->requireAudioClip();
}

bool AudioClipView::opened() {
	mustRedrawTickSquares = true;
	uiNeedsRendering(this);

	clip().onAutomationClipView = false;

	focusRegained();
	return true;
}

void AudioClipView::focusRegained() {
	ClipView::focusRegained();
	endMarkerVisible = false;
	startMarkerVisible = false;
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	view.focusRegained();
	view.setActiveModControllableTimelineCounter(&clip());

	if (display->have7SEG()) {
		view.displayOutputName(&currentSong->requireOutput(), false);
	}
#ifdef currentClipStatusButtonX
	view.drawCurrentClipPad(&clip());
#endif
}

void AudioClipView::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	AudioClip& curClip = clip();
	Output* output = curClip.output;
	deluge::hid::display::OLED::clearMainImage();

	// Top row: track/AUDIO label left + Section / clip length right
	int32_t topY = OLED_MAIN_TOPMOST_PIXEL + 1;
	int32_t barLength = std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
	char rightTop[20];
	// A white (arrangement-only) clip has no section: its section number is just a marker
	char sectionText[8];
	if (curClip.isArrangementOnlyClip()) {
		snprintf(sectionText, sizeof(sectionText), "White");
	}
	else {
		snprintf(sectionText, sizeof(sectionText), "S%d", static_cast<int>(curClip.section + 1));
	}
	int32_t bars = curClip.loopLength / barLength;
	int32_t rem = curClip.loopLength % barLength;
	if (bars > 0 && rem == 0) {
		snprintf(rightTop, sizeof(rightTop), "%s %db", sectionText, static_cast<int>(bars));
	}
	else {
		int32_t beats = curClip.loopLength / std::max<int32_t>(barLength / 4, 1);
		snprintf(rightTop, sizeof(rightTop), "%s %dbt", sectionText, static_cast<int>(std::max<int32_t>(beats, 1)));
	}
	canvas.drawStringAlignRight(rightTop, topY, kTextSpacingX, kTextSpacingY, OLED_MAIN_WIDTH_PIXELS - 2);

	char nameBuffer[12];
	char const* name = (output != nullptr) ? view.getOutputDisplayName(output, nameBuffer, "Audio") : "Audio";
	Sample* sample = getSample();

	if (sample != nullptr && sample->lengthInSamples > 0) {
		// Loaded audio clip: output name in top header + cached monochrome waveform in middle + filename at bottom
		int32_t rightW = canvas.getStringWidthInPixels(rightTop, kTextSpacingY);
		int32_t maxNameX = std::max<int32_t>(OLED_MAIN_WIDTH_PIXELS - rightW - 6, 2);
		canvas.drawString(name, 2, topY, kTextSpacingX, kTextSpacingY, 0, maxNameX);
		canvas.drawDottedHorizontalLine(OLED_MAIN_TOPMOST_PIXEL + 11, 1, OLED_MAIN_WIDTH_PIXELS - 2);

		int64_t xScrollSamples = 0;
		int64_t xZoomSamples = 1;
		curClip.getScrollAndZoomInSamples(currentSong->xScroll[NAVIGATION_CLIP], currentSong->xZoom[NAVIGATION_CLIP],
		                                  &xScrollSamples, &xZoomSamples);
		uint64_t totalWindow = static_cast<uint64_t>(std::max<int64_t>(xZoomSamples, 1)) * kDisplayWidth;

		int32_t waveTop = OLED_MAIN_TOPMOST_PIXEL + 14;
		int32_t waveBot = OLED_MAIN_HEIGHT_PIXELS - 9;
		waveformRenderer.renderOLED(canvas, sample, xScrollSamples, totalWindow, 2, waveTop, OLED_MAIN_WIDTH_PIXELS - 3,
		                            waveBot, curClip.sampleControls.isCurrentlyReversed());
	}
	else {
		canvas.drawString("AUDIO", 2, topY, kTextSpacingX, kTextSpacingY);

		// Middle: Output name
		int32_t nameY =
		    (OLED_MAIN_HEIGHT_PIXELS == 64) ? (OLED_MAIN_TOPMOST_PIXEL + 17) : (OLED_MAIN_TOPMOST_PIXEL + 13);
		if (canvas.getStringWidthInPixels(name, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
			canvas.drawStringCentred(name, nameY, kTextTitleSpacingX, kTextTitleSizeY);
		}
		else {
			canvas.drawString(name, 0, nameY, kTextTitleSpacingX, kTextTitleSizeY);
			deluge::hid::display::OLED::setupSideScroller(0, name, 0, OLED_MAIN_WIDTH_PIXELS, nameY,
			                                              nameY + kTextTitleSizeY, kTextTitleSpacingX, kTextTitleSizeY,
			                                              false);
		}

		int32_t dividerY = OLED_MAIN_HEIGHT_PIXELS - 10;
		canvas.drawDottedHorizontalLine(dividerY, 0, OLED_MAIN_WIDTH_PIXELS - 1);
	}

	// Bottom status bar: sample filename or empty prompt
	int32_t botY = OLED_MAIN_HEIGHT_PIXELS - 6;
	char const* sampleLabel = "Empty - Rec / Menu";
	if (sample != nullptr && !sample->filePath.isEmpty()) {
		char const* path = sample->filePath.get();
		char const* slash = strrchr(path, '/');
		sampleLabel = slash ? (slash + 1) : path;
	}
	canvas.drawString(sampleLabel, 2, botY, kTextSmallSpacingX, kTextSmallSizeY, 0, OLED_MAIN_WIDTH_PIXELS - 2);
	deluge::hid::display::OLED::markChanged();
}

bool AudioClipView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}
	if (maybeRenderShortcutsOverview(whichRows, image, occupancyMask, drawUndefinedArea)) {
		return true;
	}

	// If no Sample, just clear display
	if (!getSample()) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			memset(image[y], 0, kDisplayWidth * 3);
		}
		return true;
	}

	// If no audio clip, clear display
	AudioClip* clipPtr = currentAudioClip().orNull();
	if (!clipPtr) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			memset(image[y], 0, kDisplayWidth * 3);
		}
		return true;
	}

	AudioClip& clip = *clipPtr;
	SampleRecorder* recorder = clip.recorder;

	// end marker column
	int32_t endSquareDisplay = divide_round_negative(clip.loopLength - currentSong->xScroll[NAVIGATION_CLIP] - 1,
	                                                 currentSong->xZoom[NAVIGATION_CLIP]);

	// start marker column
	int32_t startSquareDisplay =
	    divide_round_negative(0 - currentSong->xScroll[NAVIGATION_CLIP], currentSong->xZoom[NAVIGATION_CLIP]);

	int64_t xScrollSamples;
	int64_t xZoomSamples;
	clip.getScrollAndZoomInSamples(currentSong->xScroll[NAVIGATION_CLIP], currentSong->xZoom[NAVIGATION_CLIP],
	                               &xScrollSamples, &xZoomSamples);

	RGB rgb = clip.getColour();

	// Adjust xEnd if end marker is blinking
	int32_t visibleWaveformXEnd = endSquareDisplay + 1;
	if (endMarkerVisible && blinkOn) {
		visibleWaveformXEnd--;
	}
	int32_t xEnd = std::min(kDisplayWidth, visibleWaveformXEnd);

	bool success = waveformRenderer.renderFullScreen(getSample(), xScrollSamples, xZoomSamples, image, &clip.renderData,
	                                                 recorder, rgb, clip.sampleControls.isCurrentlyReversed(), xEnd);

	// If card being accessed and waveform would have to be re-examined, come back later
	if (!success && image == PadLEDs::image) {
		uiNeedsRendering(this, whichRows, 0);
		return true;
	}

	// If asked, draw grey regions + flashing columns
	if (drawUndefinedArea) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {

			// -------- END marker ----------
			if (endSquareDisplay < kDisplayWidth) {
				if (endSquareDisplay >= 0) {
					// If endMarkerVisible, show red (bright vs. dim).
					if (endMarkerVisible) {
						if (blinkOn) {
							image[y][endSquareDisplay] = colours::red;
						}
						else {
							image[y][endSquareDisplay] = colours::red_dull;
						}
					}
				}
				int32_t xDisplay = endSquareDisplay + 1;
				if (xDisplay < kDisplayWidth) {
					if (xDisplay < 0) {
						xDisplay = 0;
					}
					RGB greyCol = colours::grey;
					std::fill(&image[y][xDisplay], &image[y][kDisplayWidth], greyCol);
				}
			}

			// -------- START marker ----------

			if (startSquareDisplay >= 0) {
				if (startSquareDisplay < kDisplayWidth) {
					// Fill grey area first
					// int32_t fillEnd = startSquareDisplay;
					// if (fillEnd > kDisplayWidth) {
					//     fillEnd = kDisplayWidth;
					// }
					// for (int32_t xPos = 0; xPos < fillEnd; ++xPos) {
					//     image[y][xPos][0] = colours::grey;
					// }

					// Then overlay the green start marker if visible
					if (startMarkerVisible) {
						if (blinkOn) {
							// bright green
							image[y][startSquareDisplay] = colours::green;
						}
						else {
							// dim green - using a darker version of green
							image[y][startSquareDisplay] = colours::green.dim();
						}
					}
					// else {
					//     // If not visible, ensure this column is grey
					//     image[y][startSquareDisplay] = colours::grey;
					// }
				}
				else {
					RGB greyCol = colours::grey;
					std::fill(&image[y][0], &image[y][kDisplayWidth], greyCol);
				}
			}
		}
	}

	return true;
}

ActionResult AudioClipView::timerCallback() {
	blinkOn = !blinkOn;
	uiNeedsRendering(this, 0xFFFFFFFF, 0); // Very inefficient!

	uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kSampleMarkerBlinkTime);
	return ActionResult::DEALT_WITH;
}

bool AudioClipView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	int32_t macroColumn = kDisplayWidth;
	bool armed = false;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		RGB* const start = &image[y][kDisplayWidth];
		std::fill(start, start + kSideBarWidth, colours::black);

		if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
			armed |= view.renderMacros(macroColumn, y, -1, image, occupancyMask);
		}

		if (occupancyMask) {
			PadLEDs::refreshSidebarOccupancy(image[y], occupancyMask[y]);
		}
	}
	if (armed) {
		view.flashPlayEnable();
	}

	return true;
}

void AudioClipView::graphicsRoutine() {
	if (isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING)) {
		return;
	}

	int32_t newTickSquare;

	if (!playbackHandler.isPlaying() || !currentSong->isClipActive(&clip())
	    || currentUIMode == UI_MODE_EXPLODE_ANIMATION || currentUIMode == UI_MODE_IMPLODE_ANIMATION
	    || playbackHandler.ticksLeftInCountIn) {
		newTickSquare = 255;
	}
	// Tempoless or arranger recording
	else if (!playbackHandler.isEitherClockActive()
	         || (currentPlaybackMode == &arrangement && clip().getCurrentlyRecordingLinearly())) {
		newTickSquare = kDisplayWidth - 1;

		// Linearly recording
		if (clip().getCurrentlyRecordingLinearly()) { // This would have to be true if we got here, I think?
			clip().renderData.xScroll = -1;           // Make sure values are recalculated
			needsRenderingDependingOnSubMode();
		}
	}
	else {
		newTickSquare = getTickSquare();

		if (clip().getCurrentlyRecordingLinearly()) {
			needsRenderingDependingOnSubMode();
		}
		if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
			newTickSquare = 255;
		}
	}

	if (PadLEDs::flashCursor != FLASH_CURSOR_OFF && (newTickSquare != lastTickSquare || mustRedrawTickSquares)) {
		uint8_t tickSquares[kDisplayHeight];
		memset(tickSquares, newTickSquare, kDisplayHeight);

		std::array<uint8_t, 8> coloursArray = {0};
		if (clip().getCurrentlyRecordingLinearly()) {
			coloursArray.fill(2);
		}

		PadLEDs::setTickSquares(tickSquares, coloursArray.data());

		lastTickSquare = newTickSquare;
		mustRedrawTickSquares = false;
	}
}

void AudioClipView::needsRenderingDependingOnSubMode() {
	switch (currentUIMode) {
	case UI_MODE_HORIZONTAL_SCROLL:
	case UI_MODE_HORIZONTAL_ZOOM:
		break;
	default:
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
}

// If you want your specialized button logic (session view, clip view, etc.),
// put that here. Otherwise call the parent:
ActionResult AudioClipView::handleButton(deluge::gui::combos::ButtonInput const& in) {
	using namespace deluge::gui::combos;
	bool on = in.on();
	bool inCardRoutine = in.inCardRoutine();

	maybeStartShortcutOverview(in);
	ActionResult result;

	// Song view button
	if (in.is(gesture::audioClip::SongView)) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				currentUIMode = UI_MODE_HOLDING_SONG_BUTTON;
				timeSongButtonPressed = AudioEngine::audioSampleTimer;
				indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, true);
				uiNeedsRendering(this, 0, 0xFFFFFFFF);
			}
		}
		else {
			if (!isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
				return ActionResult::DEALT_WITH;
			}
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			exitUIMode(UI_MODE_HOLDING_SONG_BUTTON);
			if ((int32_t)(AudioEngine::audioSampleTimer - timeSongButtonPressed) > kShortPressTime) {
				uiNeedsRendering(this, 0, 0xFFFFFFFF);
				indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
				return ActionResult::DEALT_WITH;
			}

			uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);

			ClipMinder::transitionToArrangerOrSession();
		}
	}

	// Clip view button
	else if (in.is(gesture::audioClip::AutomationView)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			changeRootUI(&automationView);
		}
	}

	else if (in.is(route::MarkerStaysPlay)) {
dontDeactivateMarker:
		return ClipView::handleButton(in);
	}

	else if (in.is(route::MarkerStaysRecord)) {
		goto dontDeactivateMarker;
	}

	else if (in.is(route::MarkerStaysShift)) {
		goto dontDeactivateMarker;
	}

	// removing time stretching by re-calculating clip length based on length of audio sample
	else if (in.is(gesture::audioClip::LengthToSample)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			setClipLengthEqualToSampleLength();
		}
	}
	else if (in.is(route::MarkerStaysX)) {
		// if shift is pressed then we're resizing the clip without time stretching
		if (!held(route::Shift)) {
			goto dontDeactivateMarker;
		}
	}

	// Select button, without shift
	else if (in.is(gesture::audioClip::SoundMenu) && !held(route::Shift)) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			if (!soundEditor.setup(&clip())) {
				return ActionResult::DEALT_WITH;
			}
			openUI(&soundEditor);

			result = ActionResult::DEALT_WITH;
			goto deactivateMarkerIfNecessary;
		}
	}

	// Back button to clear Clip
	else if (in.is(gesture::audioClip::ClearClip) && currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			// Clear Clip
			ActionScope actionScope(ActionType::CLIP_CLEAR, ActionAddition::NOT_ALLOWED);
			ActionRef action = actionScope.ref();

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack =
			    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, &clip());

			clip().clear(action, modelStack, !FlashStorage::automationClear, true);

			// New default as part of Automation Clip View Implementation
			// If this is enabled, then when you are in Audio Clip View, clearing
			// a clip will only clear the Audio Sample (automations remain intact). If this is enabled, if you want to
			// clear automations, you will enter Automation Clip View and clear the clip there. If this is enabled, the
			// message displayed on the OLED screen is adjusted to reflect the nature of what is being cleared
			if (FlashStorage::automationClear) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_SAMPLE_CLEARED));
			}
			else {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_CLEARED));
			}
			endMarkerVisible = false;
			startMarkerVisible = false;
			uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
			if (display->haveOLED() && getCurrentUI() == this) {
				renderUIsForOled();
			}
		}
	}
	else {

		result = ClipMinder::handleButton(in);
		if (result == ActionResult::NOT_DEALT_WITH) {
			result = ClipView::handleButton(in);
		}

		if (result != ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE) {
deactivateMarkerIfNecessary:
			if (endMarkerVisible || startMarkerVisible) {
				endMarkerVisible = false;
				startMarkerVisible = false;
				if (getCurrentUI() == this) {
					uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
				}
				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}
		}

		return result;
	}

	return ActionResult::DEALT_WITH;
}

ActionResult AudioClipView::padAction(int32_t x, int32_t y, int32_t on) {
	if (x < kDisplayWidth) {
		if (deluge::gui::combos::kPad.is(deluge::gui::combos::gesture::audioClip::GrabTempo)) {
			if (on) {
				playbackHandler.grabTempoFromClip(&clip());
			}
		}
		else {
			if (sdRoutineLock) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			// Maybe go to SoundEditor
			ActionResult soundEditorResult = soundEditor.potentialShortcutPadAction(x, y, on);
			if (soundEditorResult != ActionResult::NOT_DEALT_WITH) {
				if (soundEditorResult == ActionResult::DEALT_WITH) {
					endMarkerVisible = false;
					startMarkerVisible = false;
					uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
					uiNeedsRendering(this, 0xFFFFFFFF, 0);
				}
				return soundEditorResult;
			}
			else if (on && !currentUIMode) {
				AudioClip* clip = &AudioClipView::clip();
				if (!clip) {
					return ActionResult::DEALT_WITH;
				}
				AudioClip& clipRef = *clip;

				int32_t endSquareDisplay =
				    divide_round_negative(clipRef.loopLength - currentSong->xScroll[NAVIGATION_CLIP] - 1,
				                          currentSong->xZoom[NAVIGATION_CLIP]);

				int32_t startSquareDisplay = divide_round_negative(0 - currentSong->xScroll[NAVIGATION_CLIP],
				                                                   currentSong->xZoom[NAVIGATION_CLIP]);

				// =========== Handling END marker =============
				if (endMarkerVisible) {
					// If user taps the same or adjacent end marker column => toggle off
					if (x == endSquareDisplay || x == startSquareDisplay) {
						endMarkerVisible = false;
						uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
						uiNeedsRendering(this, 0xFFFFFFFF, 0);
					}
					else {
						Sample* sample = getSample();
						if (sample) {
							int32_t newLength =
							    (x + 1) * currentSong->xZoom[NAVIGATION_CLIP] + currentSong->xScroll[NAVIGATION_CLIP];
							int32_t oldLength = clipRef.loopLength;
							uint64_t oldLengthSamples = clipRef.sampleHolder.getDurationInSamples(true);
							deluge::gui::combos::used(deluge::gui::combos::gesture::audioClip::EndPoint);
							changeUnderlyingSampleLength(clipRef, sample, newLength, oldLength, oldLengthSamples);
							uiNeedsRendering(this, 0xFFFFFFFF, 0);
							if (display->haveOLED() && getCurrentUI() == this) {
								renderUIsForOled();
							}
						}
					}
				}
				// =========== Handling START marker =============
				else if (startMarkerVisible) {
					if (x == startSquareDisplay || x == endSquareDisplay) {
						startMarkerVisible = false; // Toggle start marker off
						uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
						uiNeedsRendering(this, 0xFFFFFFFF, 0);
					}
					else {
						Sample* sample = getSample();
						if (sample) {
							int32_t newStartTicks =
							    x * currentSong->xZoom[NAVIGATION_CLIP] + currentSong->xScroll[NAVIGATION_CLIP];
							int32_t oldLength = clipRef.loopLength;
							uint64_t oldLengthSamples = clipRef.sampleHolder.getDurationInSamples(true);
							deluge::gui::combos::used(deluge::gui::combos::gesture::audioClip::TrimStart);
							changeUnderlyingSampleStart(clipRef, sample, newStartTicks, oldLength, oldLengthSamples);
							uiNeedsRendering(this, 0xFFFFFFFF, 0);
							if (display->haveOLED() && getCurrentUI() == this) {
								renderUIsForOled();
							}
						}
					}
				}
				else {
					// No marker is visible. Are we near the end or start?
					if (x == endSquareDisplay || x == endSquareDisplay + 1) {
						endMarkerVisible = true;
						startMarkerVisible = false;
						blinkOn = true;
						uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kSampleMarkerBlinkTime);
						uiNeedsRendering(this, 0xFFFFFFFF, 0);
					}
					else if (x == startSquareDisplay) {

						// WIP: Allow the user to trim from the start of the audio clip
						if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::TrimFromStartOfAudioClip)) {
							startMarkerVisible = true;
							endMarkerVisible = false;
							blinkOn = true;
							uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kSampleMarkerBlinkTime);
							uiNeedsRendering(this, 0xFFFFFFFF, 0);
						}
					}
				}
			}
		}
	}
	else if (x == kDisplayWidth) {
		if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
			if (sdRoutineLock) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			// render that you're holding the macro
			if (on) {
				uiNeedsRendering(this, 0, 0xFFFFFFFF);
			}
			// activate macro on release
			else {
				deluge::gui::combos::used(deluge::gui::combos::gesture::audioClip::RunMacro);
				view.activateMacro(y);
			}
			return ActionResult::DEALT_WITH;
		}
	}
	return ActionResult::DEALT_WITH;
}

// ----------- "End" pointer logic -----------
void AudioClipView::changeUnderlyingSampleLength(AudioClip& clip, const Sample* sample, int32_t newLength,
                                                 int32_t oldLength, uint64_t oldLengthSamples,
                                                 ActionScope* existingScope) const {
	uint64_t* valueToChange;
	int64_t newEndPosSamples;

	uint64_t newLengthSamples =
	    (uint64_t)(oldLengthSamples * (uint64_t)newLength + (oldLength >> 1)) / (uint32_t)oldLength;

	// If end pos less than 0, not allowed
	if (clip.sampleControls.isCurrentlyReversed()) {
		newEndPosSamples = clip.sampleHolder.endPos - newLengthSamples;
		if (newEndPosSamples < 0) {
			newEndPosSamples = 0;
		}
		valueToChange = &clip.sampleHolder.startPos;
	}
	// AudioClip playing forward
	else {
		newEndPosSamples = clip.sampleHolder.startPos + newLengthSamples;
		if (newEndPosSamples > sample->lengthInSamples) {
			newEndPosSamples = sample->lengthInSamples;
		}
		valueToChange = &clip.sampleHolder.endPos;

		// If the end pos is very close to the end pos marked in the audio file...
		if (sample->fileLoopStartSamples) {
			int64_t distanceFromFileEndMarker = newEndPosSamples - (uint64_t)sample->fileLoopStartSamples;
			if (distanceFromFileEndMarker < 0) {
				distanceFromFileEndMarker = -distanceFromFileEndMarker;
			}
			if (distanceFromFileEndMarker < 10) {
				newEndPosSamples = sample->fileLoopStartSamples;
			}
		}
	}

	ActionType actionType =
	    (newLength < oldLength) ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;

	// Change sample end-pos value. Must do this before calling setClipLength(), which will end
	// up reading this value.
	uint64_t oldValue = *valueToChange;
	*valueToChange = newEndPosSamples;

	if (existingScope != nullptr) {
		// The loop length was set (and recorded) by changeClipLength() before the end pos moved: set it again, without
		// recording, so a playing clip resumes with playback bounds from the new end pos.
		currentSong->setClipLength(&clip, newLength, ActionRef::none());

		ActionRef action = existingScope->ref();
		if (action) {
			if (Consequence* newest = action.newestConsequence(); newest && newest->type == Consequence::CLIP_LENGTH) {
				auto* consequence = static_cast<ConsequenceClipLength*>(newest);
				consequence->pointerToMarkerValue = valueToChange;
				consequence->markerValueToRevertTo = oldValue;
			}
			actionLogger.closeAction(actionType);
		}
		return;
	}

	ActionScope actionScope(actionType, ActionAddition::NOT_ALLOWED);
	ActionRef action = actionScope.ref();
	currentSong->setClipLength(&clip, newLength, action);
	if (action) {
		if (Consequence* newest = action.newestConsequence(); newest && newest->type == Consequence::CLIP_LENGTH) {
			auto* consequence = static_cast<ConsequenceClipLength*>(newest);
			consequence->pointerToMarkerValue = valueToChange;
			consequence->markerValueToRevertTo = oldValue;
		}
		actionLogger.closeAction(actionType);
	}
}

// ----------- "Start" pointer logic -----------
void AudioClipView::changeUnderlyingSampleStart(AudioClip& clip, const Sample* sample, int32_t newStartTicks,
                                                int32_t oldLength, uint64_t oldLengthSamples) const {
	int32_t oldEndTick = oldLength;
	int32_t newLengthTicks = oldEndTick - newStartTicks;
	if (newLengthTicks < 1) {
		newLengthTicks = 1;
	}
	uint64_t newLengthSamples =
	    static_cast<uint64_t>(oldLengthSamples * newLengthTicks + (oldLength / 2)) / static_cast<uint32_t>(oldLength);

	if (clip.sampleControls.isCurrentlyReversed()) {
		uint64_t oldValue = clip.sampleHolder.endPos;
		uint64_t newEndPos = clip.sampleHolder.startPos + newLengthSamples;
		if (newEndPos > sample->lengthInSamples) {
			newEndPos = sample->lengthInSamples;
		}
		clip.sampleHolder.endPos = newEndPos;

		ActionType actionType =
		    (newLengthTicks < oldLength) ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;
		ActionScope actionScope(actionType, ActionAddition::NOT_ALLOWED);
		ActionRef action = actionScope.ref();
		currentSong->setClipLength(&clip, newLengthTicks, action);
		if (action) {
			if (Consequence* newest = action.newestConsequence(); newest && newest->type == Consequence::CLIP_LENGTH) {
				auto* consequence = static_cast<ConsequenceClipLength*>(newest);
				consequence->pointerToMarkerValue = &clip.sampleHolder.endPos;
				consequence->markerValueToRevertTo = oldValue;
			}
			actionLogger.closeAction(actionType);
		}
	}
	else {
		uint64_t oldValue = clip.sampleHolder.startPos;
		uint64_t newStartPos = clip.sampleHolder.endPos - newLengthSamples;
		if ((int64_t)newStartPos < 0) {
			newStartPos = 0;
		}
		clip.sampleHolder.startPos = newStartPos;

		ActionType actionType =
		    (newLengthTicks < oldLength) ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;
		ActionScope actionScope(actionType, ActionAddition::NOT_ALLOWED);
		ActionRef action = actionScope.ref();
		currentSong->setClipLength(&clip, newLengthTicks, action);
		if (action) {
			if (Consequence* newest = action.newestConsequence(); newest && newest->type == Consequence::CLIP_LENGTH) {
				auto* consequence = static_cast<ConsequenceClipLength*>(newest);
				consequence->pointerToMarkerValue = &clip.sampleHolder.startPos;
				consequence->markerValueToRevertTo = oldValue;
			}
			actionLogger.closeAction(actionType);
		}
	}
}

void AudioClipView::playbackEnded() {
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

void AudioClipView::clipNeedsReRendering(Clip* c) {
	if (currentAudioClip() == c) { // Called from anywhere a clip changes: may be no current audio clip
		// Scroll back left if we need to - it's possible that the length just reverted, if recording got aborted.
		// Ok, coming back to this, it seems it was a bit hacky that I put this in this function...
		if (currentSong->xScroll[NAVIGATION_CLIP] >= c->loopLength) {
			horizontalScrollForLinearRecording(0);
		}
		else {
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
		}
	}
}

void AudioClipView::sampleNeedsReRendering(Sample* s) {
	if (s == getSample()) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
}

void AudioClipView::selectEncoderAction(int8_t offset) {
	if (currentUIMode) {
		return;
	}
	// allows you to assign an audio clip to a different audio track
	if (deluge::gui::combos::kTurnSelect.is(deluge::gui::combos::gesture::audioClip::MoveToTrack)) {
		view.navigateThroughAudioOutputsForAudioClip(offset, &clip());
	}
	else if (deluge::gui::combos::kTurnSelect.is(deluge::gui::combos::gesture::audioClip::OutputMode)) {
		auto ao = (AudioOutput*)clip().output;
		ao->scrollAudioOutputMode(offset);
	}
}

void AudioClipView::setClipLengthEqualToSampleLength() {
	AudioClip& audioClip = clip();
	SamplePlaybackGuide guide = audioClip.guide;
	SampleHolder* sampleHolder = (SampleHolder*)guide.audioFileHolder;
	if (sampleHolder) {
		adjustLoopLength(sampleHolder->getLoopLengthAtSystemSampleRate(true));
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_LENGTH_ADJUSTED));
	}
	else {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_SAMPLE));
	}
}

void AudioClipView::adjustLoopLength(int32_t newLength) {
	int32_t oldLength = clip().loopLength;

	if (oldLength != newLength) {
		ActionScope actionScope = ActionScope::empty();

		if (newLength > oldLength) {
			// If we're still within limits
			if (newLength <= (uint32_t)kMaxSequenceLength) {
				actionScope = lengthenClip(newLength);
doReRender:
				// use getRootUI() in case this is called from audio clip automation view
				uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
			}
		}
		else if (newLength < oldLength) {
			if (newLength > 0) {
				actionScope = shortenClip(newLength);
				// Scroll / zoom as needed
				if (!scrollLeftIfTooFarRight(newLength)) {
					if (!zoomToMax(true)) {
						goto doReRender;
					}
				}
			}
		}

		displayNumberOfBarsAndBeats(newLength, currentSong->xZoom[NAVIGATION_CLIP], false, "LONG");
		if (display->haveOLED() && getCurrentUI() == this) {
			renderUIsForOled();
		}
		actionScope.ref().setClipScrollAfterFromSong();
	}
}

ActionResult AudioClipView::horizontalEncoderAction(int32_t offset) {
	stopShortcutOverview();
	// Shift and x pressed - edit length of clip without timestretching
	if (isNoUIModeActive()
	    && deluge::gui::combos::kTurnX.is(deluge::gui::combos::gesture::audioClip::LengthNoStretch)) {
		return editClipLengthWithoutTimestretching(offset);
	}
	else {
		// Otherwise, let parent do scrolling and zooming
		ActionResult result = ClipView::horizontalEncoderAction(offset);
		if (display->haveOLED() && getCurrentUI() == this) {
			renderUIsForOled();
		}
		return result;
	}
}

ActionResult AudioClipView::editClipLengthWithoutTimestretching(int32_t offset) {
	// If tempoless recording, don't allow
	if (!clip().currentlyScrollableAndZoomable()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EDIT_LENGTH));
		return ActionResult::DEALT_WITH;
	}

	// If we're not scrolled all the way to the right, go there now
	if (scrollRightToEndOfLengthIfNecessary(clip().loopLength)) {
		return ActionResult::DEALT_WITH;
	}

	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	int32_t oldLength = clip().loopLength;
	uint64_t oldLengthSamples = clip().sampleHolder.getDurationInSamples(true);

	ActionScope actionScope = ActionScope::empty();
	uint32_t newLength = changeClipLength(offset, oldLength, actionScope);

	AudioClip& audioClip = clip();
	SamplePlaybackGuide guide = audioClip.guide;
	SampleHolder* sampleHolder = (SampleHolder*)guide.audioFileHolder;
	if (sampleHolder) {
		Sample* sample = static_cast<Sample*>(sampleHolder->audioFile);
		if (sample) {
			changeUnderlyingSampleLength(audioClip, sample, newLength, oldLength, oldLengthSamples, &actionScope);
		}
	}

	displayNumberOfBarsAndBeats(newLength, currentSong->xZoom[NAVIGATION_CLIP], false, "LONG");
	if (display->haveOLED() && getCurrentUI() == this) {
		renderUIsForOled();
	}
	actionScope.ref().setClipScrollAfterFromSong();
	return ActionResult::DEALT_WITH;
}

ActionResult AudioClipView::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	stopShortcutOverview();
	if (!currentUIMode && deluge::gui::combos::kTurnY.is(deluge::gui::combos::gesture::audioClip::ClipColour)
	    && !held(deluge::gui::combos::route::YPushed)) {
		if (inCardRoutine && !allowSomeUserActionsEvenWhenInCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Allow sometimes.
		}

		// Shift colour spectrum
		clip().shiftColourOffset(offset);
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
	return ActionResult::DEALT_WITH;
}

bool AudioClipView::setupScroll(uint32_t oldScroll) {
	if (!clip().currentlyScrollableAndZoomable()) {
		return false;
	}
	return ClipView::setupScroll(oldScroll);
}

uint32_t AudioClipView::getMaxLength() {
	if (endMarkerVisible) {
		return clip().loopLength + 1;
	}
	return clip().loopLength;
}

uint32_t AudioClipView::getMaxZoom() {
	int32_t maxZoom = clip().getMaxZoom();
	if (endMarkerVisible && maxZoom < 1073741824) {
		maxZoom <<= 1;
	}
	return maxZoom;
}
