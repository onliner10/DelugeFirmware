/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "model/action/action_ref.h"
#include "playback/mode/playback_mode.h"

class Action;
class ClipInstance;
class Output;
class Song;

class Arrangement final : public PlaybackMode {
public:
	Arrangement();

	// PlaybackMode implementation
	void setupPlayback() override;
	bool endPlayback() override; // Returns whether to do an instant song swap
	void doTickForward(int32_t posIncrement) override;
	void resetPlayPos(int32_t newPos, bool doingComplete = true, int32_t buttonPressLatency = 0) override;
	void resyncToSongTicks(Song* song) override;
	void reversionDone() override;
	bool isOutputAvailable(Output* output) override;
	void stopOutputRecordingAtLoopEnd() override;
	int32_t getPosAtWhichClipWillCut(ModelStackWithTimelineCounter const* modelStack) override;
	bool willClipContinuePlayingAtEnd(ModelStackWithTimelineCounter const* modelStack) override;
	bool willClipLoopAtSomePoint(ModelStackWithTimelineCounter const* modelStack) override;
	void reSyncClip(ModelStackWithTimelineCounter* modelStack, bool mustSetPosToSomething, bool mayResumeClip) override;

	// Clips remain "active" even after playback has stopped, or after they've finished playing but the next Clip for
	// the Instrument / row hasn't started yet. It'll also become active if the user starts editing one
	void resumeClipInstancePlayback(ClipInstance* clipInstance, bool doingComplete = true,
	                                bool mayActuallyResumeClip = true);
	void rowEdited(Output* output, int32_t startPos, int32_t endPos, Clip* clipRemoved,
	               ClipInstance* clipInstanceAdded);
	Error doUniqueCloneOnClipInstance(ClipInstance* clipInstance, int32_t newLength = -1,
	                                  bool shouldCloneRepeats = false, ActionRef action = nullptr);
	int32_t getLivePos(uint32_t* timeRemainder = nullptr);
	void endAnyLinearRecording();

	int32_t lastProcessedPos;
	int32_t playbackStartedAtPos;

	// Audition-pad clip preview in arranger: while previewOutput is set, only that Output plays, and playback ends
	// when it reaches previewEndPos (previewReachedEnd then tells the arranger to loop it).
	[[nodiscard]] bool isPreviewing() const { return previewOutput != nullptr; }
	Output* previewOutput = nullptr;
	int32_t previewStartPos = 0;
	int32_t previewEndPos = 0;
	bool previewReachedEnd = false;

	// Loop over the arranger's time selection: on reaching loopEnd, playback carries on from loopStart. Only while
	// playing the arrangement on the internal clock and not recording; set by the arranger, for loopSong only.
	[[nodiscard]] bool isLooping() const;
	void setLoop(int32_t start, int32_t end);
	void clearLoop() { loopSong = nullptr; }
	/// The song is being deleted: its loop mustn't come back for a later song at the same address
	void forgetSong(Song const* song) {
		if (loopSong == song) {
			clearLoop();
		}
	}
	[[nodiscard]] bool hasLoop() const;
	/// Where playback starting from pos should start instead: the loop's start, if pos is outside the loop
	[[nodiscard]] int32_t clampToLoop(int32_t pos) const;
	int32_t loopStart = 0;
	int32_t loopEnd = 0;

private:
	void wrapLoop();
	Song* loopSong = nullptr;
};

extern Arrangement arrangement;
