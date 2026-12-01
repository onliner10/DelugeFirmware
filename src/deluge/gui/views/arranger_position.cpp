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

// Where the song is: the visible bar range, time from the start of the song, and a bottom timeline minimap showing
// song content, part boundaries, current viewport window, and live playhead on the OLED.

#include "OSLikeStuff/scheduler_api.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/arranger_viewport.h"
#include "gui/views/session_view.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoder_acceleration.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip_instance.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_node.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

// Last: button reads go through gesture and route entries from here on
#include "gui/combos/input_only.h"

using deluge::hid::display::OLED;

namespace {

// Seconds taken by `ticks` ticks while the tempo goes linearly (in ticks) from bpm0 to bpm1. samplesPerTickTimesBPM
// is constant: samples per tick are inversely proportional to the tempo.
double secondsForSpan(double ticks, double bpm0, double bpm1, double samplesPerTickTimesBPM) {
	double samples;
	if (std::abs(bpm1 - bpm0) < 1e-6 * bpm0) {
		samples = ticks * samplesPerTickTimesBPM / bpm0;
	}
	else {
		samples = ticks * samplesPerTickTimesBPM * std::log(bpm1 / bpm0) / (bpm1 - bpm0);
	}
	return samples / kSampleRate;
}

constexpr int32_t kMinimapBandTop = OLED_MAIN_HEIGHT_PIXELS - 11;
constexpr int32_t kMinimapBoxTop = kMinimapBandTop + 1;
constexpr int32_t kMinimapBoxBottom = kMinimapBandTop + 8;
constexpr int32_t kMinimapBarY = kMinimapBandTop + 4;
constexpr int32_t kMinimapLeft = 1;

int32_t formatMinimapTotal(deluge::hid::display::oled_canvas::Canvas& canvas, int32_t songEnd, int32_t oneBar,
                           char* totalText, size_t totalTextSize) {
	int32_t totalBars = (songEnd > 0) ? ((songEnd + oneBar - 1) / oneBar) : 0;
	if (totalBars > 0) {
		snprintf(totalText, totalTextSize, "/%d", static_cast<int>(totalBars));
	}
	else {
		snprintf(totalText, totalTextSize, "Empty");
	}
	int32_t totalWidth = canvas.getStringWidthInPixels(totalText, kTextSpacingY);
	return OLED_MAIN_WIDTH_PIXELS - totalWidth - 4;
}

} // namespace

double ArrangerView::secondsAtArrangementPos(int32_t pos) {
	if (pos <= 0) {
		return 0;
	}
	float timePerTick = playbackHandler.getTimePerInternalTickFloat(); // Samples per tick at the current tempo
	double constantTempoSeconds = (double)pos * timePerTick / kSampleRate;

	// Following an external clock, the clock is the tempo: no automation to follow
	if (playbackHandler.isExternalClockActive()) {
		return constantTempoSeconds;
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStack = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
	ModelStackWithAutoParam* tempo =
	    currentSong->getModelStackWithParam(modelStack, deluge::modulation::params::UNPATCHED_TEMPO);
	if (!tempo || !tempo->autoParam || !tempo->autoParam->isAutomated()) {
		return constantTempoSeconds;
	}

	double bpmNow = playbackHandler.calculateBPM(timePerTick);
	if (!(bpmNow > 0)) {
		return constantTempoSeconds;
	}
	double samplesPerTickTimesBPM = timePerTick * bpmNow;
	AutoParam* param = tempo->autoParam;

	// The tempo, in BPM * 100, just after a position or (fromLeft) just before it
	auto bpmAt = [&](int32_t p, bool fromLeft) {
		int32_t value = param->getValueAtPos(p, tempo, fromLeft);
		return (value > 0) ? value / 100.0 : bpmNow;
	};

	// Between two nodes the tempo is either constant or linear, so the values at both ends of each span give it
	// exactly, whatever the automation does before its first node and after its last
	double seconds = 0;
	int32_t spanStart = 0;
	int32_t numNodes = param->nodes.getNumElements();
	for (int32_t i = 0; i <= numNodes && spanStart < pos; i++) {
		ParamNode* node = (i < numNodes) ? param->nodes.getElement(i) : nullptr;
		int32_t spanEnd = node ? std::min(node->pos, pos) : pos;
		if (spanEnd > spanStart) {
			seconds += secondsForSpan(spanEnd - spanStart, bpmAt(spanStart, false), bpmAt(spanEnd, true),
			                          samplesPerTickTimesBPM);
			spanStart = spanEnd;
		}
	}
	return seconds;
}

void ArrangerView::formatSongTime(int32_t seconds, char* buffer, int32_t bufferSize) {
	if (seconds >= 3600) {
		snprintf(buffer, bufferSize, "%d:%02d:%02d", (int)(seconds / 3600), (int)(seconds / 60 % 60),
		         (int)(seconds % 60));
	}
	else {
		snprintf(buffer, bufferSize, "%d:%02d", (int)(seconds / 60), (int)(seconds % 60));
	}
}

void ArrangerView::renderNormalOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	// Keep SessionView's playback banners (session-to-arrangement countdown / resampling stop) intact
	if (playbackHandler.isEitherClockActive()
	    && ((currentPlaybackMode == &session && session.launchEventAtSwungTickCount)
	        || (currentPlaybackMode != &session && playbackHandler.stopOutputRecordingAtLoopEnd))) {
		sessionView.renderOLED(canvas);
		positionScreenGeneration = 0xFFFFFFFF;
		positionShown = false;
		return;
	}

	OLED::clearMainImage();

	DEF_STACK_STRING_BUF(tempoBPM, 10);
	sessionView.lastDisplayedTempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
	playbackHandler.getTempoStringForOLED(sessionView.lastDisplayedTempo, tempoBPM);
	sessionView.displayTempoBPM(canvas, tempoBPM, false);

#if OLED_MAIN_HEIGHT_PIXELS == 64
	constexpr int32_t kSongNameY = OLED_MAIN_TOPMOST_PIXEL + 20;
#else
	constexpr int32_t kSongNameY = OLED_MAIN_TOPMOST_PIXEL + 15;
#endif
	char const* name = currentSong->name.isEmpty() ? "UNSAVED" : currentSong->name.get();
	int32_t stringLengthPixels = canvas.getStringWidthInPixels(name, kTextTitleSizeY);
	if (stringLengthPixels <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(name, kSongNameY, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawString(name, 0, kSongNameY, kTextTitleSpacingX, kTextTitleSizeY);
		OLED::setupSideScroller(0, name, 0, OLED_MAIN_WIDTH_PIXELS, kSongNameY, kSongNameY + kTextTitleSizeY,
		                        kTextTitleSpacingX, kTextTitleSizeY, false);
	}

	positionScreenGeneration = OLED::getMainImageGeneration();
	positionShown = false;
	updatePositionReadout(true);
}

void ArrangerView::drawTimelineMinimap(deluge::hid::display::oled_canvas::Canvas& canvas, int32_t xScroll,
                                       int32_t xZoom, int32_t songEnd, bool playing, int32_t playPos) {
	canvas.clearAreaExact(0, kMinimapBandTop, OLED_MAIN_WIDTH_PIXELS - 1, OLED_MAIN_HEIGHT_PIXELS);

	int32_t oneBar = std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
	char totalText[16];
	int32_t mapRight = formatMinimapTotal(canvas, songEnd, oneBar, totalText, sizeof(totalText));
	canvas.drawStringAlignRight(totalText, kMinimapBoxTop, kTextSpacingX, kTextSpacingY);
	if (mapRight <= kMinimapLeft + 6) {
		return;
	}

	int32_t screenWidth = xZoom * kDisplayWidth;
	int32_t screenEnd = xScroll + screenWidth;
	int32_t mapTotal = std::max({songEnd, screenEnd, playing ? playPos + 1 : 0, oneBar});

	// Subtle dotted baseline across the whole timeline extent so empty space past the song end is immediately clear
	for (int32_t x = kMinimapLeft; x <= mapRight; x += 4) {
		canvas.drawPixel(x, kMinimapBarY + 1);
	}

	// Song clip occupancy: solid 2px bar wherever any track has a clip instance
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		int32_t count = output->clipInstances.getNumElements();
		for (int32_t i = 0; i < count; i++) {
			ClipInstance* instance = output->clipInstances.getElement(i);
			if (instance == nullptr || instance->length <= 0) {
				continue;
			}
			auto span = deluge::gui::arranger_viewport::mapRangeToPixels(
			    instance->pos, instance->pos + instance->length, mapTotal, kMinimapLeft, mapRight, 1);
			canvas.drawHorizontalLine(kMinimapBarY, span.x0, span.x1);
			canvas.drawHorizontalLine(kMinimapBarY + 1, span.x0, span.x1);
		}
	}

	// Named part boundary ticks inside the minimap track
	ArrangerParts const& parts = currentSong->arrangerParts;
	for (int32_t i = 0; i < parts.size(); i++) {
		int32_t px = deluge::gui::arranger_viewport::mapRangeToPixels(parts[i].start, parts[i].start, mapTotal,
		                                                              kMinimapLeft, mapRight, 1)
		                 .x0;
		canvas.drawPixel(px, kMinimapBoxTop + 1);
		canvas.drawPixel(px, kMinimapBoxBottom - 1);
	}

	// Hollow frame showing where the 16-column pad viewport currently sits
	auto viewSpan =
	    deluge::gui::arranger_viewport::mapRangeToPixels(xScroll, screenEnd, mapTotal, kMinimapLeft, mapRight, 4);
	canvas.drawRectangle(viewSpan.x0, kMinimapBoxTop, viewSpan.x1, kMinimapBoxBottom);

	// Playhead marker extending 1px above and below the frame while playing
	if (playing) {
		int32_t playX =
		    deluge::gui::arranger_viewport::mapRangeToPixels(playPos, playPos, mapTotal, kMinimapLeft, mapRight, 1).x0;
		canvas.drawVerticalLine(playX, kMinimapBandTop, kMinimapBoxBottom + 1);
	}
}

// Draws, updates or removes the readout top left and timeline minimap at the bottom on the normal arranger screen.
// Polled from graphicsRoutine: only redraws when visible state changes, as every OLED transfer costs.
void ArrangerView::updatePositionReadout(bool force) {
	if (positionScreenGeneration != OLED::getMainImageGeneration() || OLED::isPermanentPopupPresent()) {
		return; // Something else is on the screen
	}

	constexpr int32_t kTop = OLED_MAIN_TOPMOST_PIXEL;
	constexpr int32_t kY = OLED_MAIN_TOPMOST_PIXEL + 3;
	// The tempo top right clears from here (six characters and the metronome); keep a gap before it
	constexpr int32_t kRightLimit = OLED_MAIN_WIDTH_PIXELS - (kTextSpacingX * 6) - (7 + 3) - 4;
	deluge::hid::display::oled_canvas::Canvas& canvas = OLED::main;

	bool playing = arrangement.hasPlaybackActive() && !playbackHandler.ticksLeftInCountIn;
	ArrangementVersion const& version = currentSong->arrangementVersion;
	int32_t verKey = version.exists() ? version.liveLetter() : 0;
	int32_t xScroll = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	int32_t xZoom = std::max<int32_t>(static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]), 1);
	int32_t songEnd = static_cast<int32_t>(getMaxLength());
	// Recording into the arrangement past its end moves the end with the play position on every tick. Redraw for that
	// once per bar, like the bar / second readout, rather than on every poll.
	int32_t songEndKey = songEnd;
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		songEndKey = songEnd / std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
	}

	if (!playing) {
		int32_t barLength = std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
		int32_t bar = xScroll / barLength + 1;
		int32_t part = currentSong->arrangerParts.indexAt(xScroll);
		int32_t drawn = -bar; // Negative distinguishes stopped from playing so transitions always redraw
		if (!force && positionShown && positionDrawnBar == drawn && positionDrawnPart == part
		    && positionDrawnVersion == verKey && positionDrawnScroll == xScroll && positionDrawnZoom == xZoom
		    && positionDrawnSongEnd == songEndKey) {
			return;
		}
		char range[24];
		formatVisibleRange(range, sizeof(range));
		char letter[4] = "";
		if (version.exists()) {
			snprintf(letter, sizeof(letter), "%c ", version.liveLetter());
		}

		char text[48];
		if (part >= 0) {
			char const* partName = currentSong->arrangerParts[part].name;
			snprintf(text, sizeof(text), "%s%s %d", letter, partName, static_cast<int>(bar));
			if (canvas.getStringWidthInPixels(text, kTextSpacingY) > kRightLimit) {
				snprintf(text, sizeof(text), "%s%s", letter, partName);
			}
		}
		else {
			snprintf(text, sizeof(text), "%s%s", letter, range);
			if (canvas.getStringWidthInPixels(text, kTextSpacingY) > kRightLimit) {
				// Drop the "Bars " prefix if needed so the numbers still fit alongside the version letter
				char const* compact = (range[0] == 'B' && range[1] == 'a' && range[2] == 'r')
				                          ? ((range[3] == 's' && range[4] == ' ') ? range + 5
				                             : (range[3] == ' ')                  ? range + 4
				                                                                  : range)
				                          : range;
				snprintf(text, sizeof(text), "%s%s", letter, compact);
			}
		}
		canvas.clearAreaExact(0, kTop, kRightLimit, kY + kTextSpacingY);
		canvas.drawString(text, 0, kY, kTextSpacingX, kTextSpacingY, 0, kRightLimit);
		drawTimelineMinimap(canvas, xScroll, xZoom, songEnd, false, 0);
		OLED::markChanged();
		positionShown = true;
		positionDrawnBar = drawn;
		positionDrawnPart = part;
		positionDrawnVersion = verKey;
		positionDrawnScroll = xScroll;
		positionDrawnZoom = xZoom;
		positionDrawnSongEnd = songEndKey;
		positionDrawnPlayPixel = -2;
		return;
	}

	int32_t pos = std::max<int32_t>(arrangement.getLivePos(), 0);
	int32_t oneBar = std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
	char totalText[16];
	int32_t mapRight = formatMinimapTotal(canvas, songEnd, oneBar, totalText, sizeof(totalText));
	int32_t mapTotal = std::max({songEnd, xScroll + xZoom * kDisplayWidth, pos + 1, oneBar});
	int32_t playPixel =
	    deluge::gui::arranger_viewport::mapRangeToPixels(pos, pos, mapTotal, kMinimapLeft, mapRight, 1).x0;
	if (!force && positionShown && pos == positionLastPos && positionDrawnBar >= 0 && positionDrawnVersion == verKey
	    && positionDrawnScroll == xScroll && positionDrawnZoom == xZoom && positionDrawnSongEnd == songEndKey
	    && positionDrawnPlayPixel == playPixel) {
		return;
	}
	positionLastPos = pos;

	int32_t bar = pos / oneBar + 1;
	int32_t second = (int32_t)secondsAtArrangementPos(pos);
	int32_t part = currentSong->arrangerParts.indexAt(pos);
	if (!force && positionShown && bar == positionDrawnBar && second == positionDrawnSecond && part == positionDrawnPart
	    && positionDrawnVersion == verKey && positionDrawnScroll == xScroll && positionDrawnZoom == xZoom
	    && positionDrawnSongEnd == songEndKey && positionDrawnPlayPixel == playPixel) {
		return;
	}

	char time[12];
	formatSongTime(second, time, sizeof(time));
	char text[48];
	char letter[4] = "";
	if (version.exists()) {
		snprintf(letter, sizeof(letter), "%c ", version.liveLetter());
	}
	// Inside a named part, its name instead of the bar (the scroll popup still gives the bar)
	if (part >= 0) {
		snprintf(text, sizeof(text), "%s%s  %s", letter, currentSong->arrangerParts[part].name, time);
		if (canvas.getStringWidthInPixels(text, kTextSpacingY) > kRightLimit) {
			snprintf(text, sizeof(text), "%s%s", letter, currentSong->arrangerParts[part].name);
		}
	}
	else {
		snprintf(text, sizeof(text), "%sBar %d  %s", letter, (int)bar, time);
		if (canvas.getStringWidthInPixels(text, kTextSpacingY) > kRightLimit) {
			snprintf(text, sizeof(text), "%s%d %s", letter, (int)bar, time);
		}
	}

	canvas.clearAreaExact(0, kTop, kRightLimit, kY + kTextSpacingY);
	canvas.drawString(text, 0, kY, kTextSpacingX, kTextSpacingY, 0, kRightLimit);
	drawTimelineMinimap(canvas, xScroll, xZoom, songEnd, true, pos);
	OLED::markChanged();
	positionShown = true;
	positionDrawnBar = bar;
	positionDrawnSecond = second;
	positionDrawnPart = part;
	positionDrawnVersion = verKey;
	positionDrawnScroll = xScroll;
	positionDrawnZoom = xZoom;
	positionDrawnSongEnd = songEndKey;
	positionDrawnPlayPixel = playPixel;
}

// The scroll popup: visible bar range and song length (or bar:beat:16th when sub-bar), time, and part name
void ArrangerView::displayArrangerScrollPos() {
	if (!display->haveOLED()) {
		displayScrollPos();
		return;
	}
	int32_t pos = std::max<int32_t>(currentSong->xScroll[NAVIGATION_ARRANGEMENT], 0);
	int32_t oneBar = std::max<int32_t>(static_cast<int32_t>(currentSong->getBarLength()), 1);
	int32_t screenWidth = static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]) * kDisplayWidth;
	int32_t songEnd = static_cast<int32_t>(getMaxLength());
	int32_t totalBars = (songEnd > 0) ? ((songEnd + oneBar - 1) / oneBar) : 0;

	char time[12];
	formatSongTime((int32_t)secondsAtArrangementPos(pos), time, sizeof(time));
	int32_t part = currentSong->arrangerParts.indexAt(pos);
	char text[72];

	if (pos % oneBar == 0 && screenWidth >= oneBar && (pos + screenWidth) % oneBar == 0) {
		char range[24];
		formatTimeRange(pos, pos + screenWidth, range, sizeof(range));
		if (part >= 0) {
			snprintf(text, sizeof(text), "%s  %s\n%s", range, time, currentSong->arrangerParts[part].name);
		}
		else if (totalBars > 0) {
			snprintf(text, sizeof(text), "%s / %d\n%s", range, static_cast<int>(totalBars), time);
		}
		else {
			snprintf(text, sizeof(text), "%s\n%s", range, time);
		}
	}
	else {
		uint32_t bar = static_cast<uint32_t>(pos) / static_cast<uint32_t>(oneBar);
		uint32_t withinBar = static_cast<uint32_t>(pos) - bar * static_cast<uint32_t>(oneBar);
		uint32_t oneBeat = std::max<uint32_t>(static_cast<uint32_t>(oneBar) >> 2, 1u);
		uint32_t oneSixteenth = std::max<uint32_t>(static_cast<uint32_t>(oneBar) >> 4, 1u);
		uint32_t beat = withinBar / oneBeat;
		uint32_t sixteenth = (withinBar - beat * oneBeat) / oneSixteenth;
		if (part >= 0) {
			snprintf(text, sizeof(text), "%d:%d:%d  %s\n%s", (int)bar + 1, (int)beat + 1, (int)sixteenth + 1, time,
			         currentSong->arrangerParts[part].name);
		}
		else if (totalBars > 0) {
			snprintf(text, sizeof(text), "%d:%d:%d / %d\n%s", (int)bar + 1, (int)beat + 1, (int)sixteenth + 1,
			         static_cast<int>(totalBars), time);
		}
		else {
			snprintf(text, sizeof(text), "%d : %d : %d\n%s", (int)bar + 1, (int)beat + 1, (int)sixteenth + 1, time);
		}
	}
	display->popupTextTemporary(text);
}

// Fast turns of the scroll encoder move several squares a detent; a slow turn is always exactly one square
int32_t ArrangerView::accelerateScroll(int32_t offset) {
	static deluge::hid::encoders::EncoderAcceleration acceleration;
	double multiplier = acceleration.advance(static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127)),
	                                         getSystemTime(), deluge::hid::encoders::kArrangerScrollAcceleration);
	return static_cast<int32_t>(std::lround(offset * multiplier));
}

// Clamps and aligns newScroll, then slides smoothly when possible (and always updates xScroll even for 1-square moves)
void ArrangerView::scrollToPos(int32_t newScroll, bool animate) {
	int32_t xZoom = static_cast<int32_t>(currentSong->xZoom[NAVIGATION_ARRANGEMENT]);
	int32_t aligned = deluge::gui::arranger_viewport::alignToZoom(newScroll, xZoom, kMaxSequenceLength, kDisplayWidth);
	if (aligned == currentSong->xScroll[NAVIGATION_ARRANGEMENT]) {
		return;
	}
	bool canAnimate =
	    animate && currentUIMode == UI_MODE_NONE && getCurrentUI() == this && !PadLEDs::RenderingLock::isLocked();
	if (!canAnimate || !initiateXScroll(aligned)) {
		currentSong->xScroll[NAVIGATION_ARRANGEMENT] = aligned;
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
}

// Following the playhead but scrolled away from it: scroll back so it's where it was on the screen, and follow again
void ArrangerView::jumpToPlayhead() {
	int32_t xZoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
	int32_t pos = std::max<int32_t>(arrangement.getLivePos(), 0);
	int32_t behind = std::clamp<int32_t>(autoScrollNumSquaresBehind, 0, kDisplayWidth - 1);
	int32_t newScroll = std::max<int32_t>((pos / xZoom - behind) * xZoom, 0);
	scrollToPos(newScroll, false);
	reassessWhetherDoingAutoScroll(pos);
}
