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
#include "gui/colour/colour.h"
#include "gui/views/timeline_view.h"
#include "model/action/action_ref.h"
#include <optional>

class ClipInstance;
class InstrumentClip;
class Instrument;
class ParamManagerForTimeline;
class Instrument;
class ArpeggiatorSettings;
class NoteRow;
class Kit;
class Action;
class Drum;
class ModelStack;
class ModelStackWithNoteRow;
class ParamNode;
class Song;

class ArrangerView final : public TimelineView {
public:
	// For a ClipInstance inserted at index into output->clipInstances by something other than the arranger itself
	void clipInstanceInsertedElsewhere(Output* output, int32_t index);
	ArrangerView();
	bool opened() override;
	void focusRegained() override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	ActionResult handleEditPadAction(int32_t x, int32_t y, int32_t velocity);
	ActionResult handleStatusPadAction(int32_t y, int32_t velocity, UI* ui);
	ActionResult handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui);
	ActionResult handleButton(deluge::gui::combos::ButtonInput const& in) override;
	ActionResult verticalEncoderAction(int32_t offset, bool inCardRoutine) override;
	void selectEncoderAction(int8_t offset) override;
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;

	void repopulateOutputsOnScreen(bool doRender = true);
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void drawMuteSquare(int32_t yDisplay, RGB thisImage[]);
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true) override;
	bool renderRow(ModelStack* modelStack, int32_t yDisplay, int32_t xScroll, uint32_t xZoom, RGB* thisImage,
	               uint8_t thisOccupancyMask[], int32_t renderWidth);
	void editPadAction(int32_t x, int32_t y, bool on);
	ActionResult horizontalEncoderAction(int32_t offset) override;
	void shiftAutomationHorizontally(int32_t offset, int32_t scroll_amount, ActionRef action);
	void shiftAutomationHorizontally(int32_t pos, int32_t offset, int32_t scroll_amount, ActionRef action);
	void shiftClipsHorizontally(int32_t offset, int32_t scroll_amount, ActionRef action);
	uint32_t getMaxLength() override;
	uint32_t getMaxZoom() override;
	void graphicsRoutine() override;
	[[nodiscard]] int32_t getNavSysId() const override { return NAVIGATION_ARRANGEMENT; }
	void navigateThroughPresets(int32_t offset);
	void notifyActiveClipChangedOnOutput(Output* output);
	ActionResult timerCallback() override;
	void reassessWhetherDoingAutoScroll(int32_t pos = -1);
	void autoScrollOnPlaybackEnd();
	bool initiateXScroll(int32_t newScrollPos);
	[[nodiscard]] bool supportsTriplets() const override { return false; }
	bool putDraggedClipInstanceInNewPosition(Output* output);
	void tellMatrixDriverWhichRowsContainSomethingZoomable() override;
	void scrollFinished() override;
	void notifyPlaybackBegun() override;
	uint32_t getGreyedOutRowsNotRepresentingOutput(Output* output) override;
	void playbackEnded() override;
	void clipNeedsReRendering(Clip* clip) override;
	void exitSubModeWithoutAction(UI* ui = nullptr);
	bool transitionToArrangementEditor();
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override;
	void setLedStates();
	ActionResult verticalScrollOneSquare(int32_t direction);
	ActionResult horizontalScrollOneSquare(int32_t direction);

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;

	Output* outputsOnScreen[kDisplayHeight]{};
	int8_t yPressedEffective{};
	int8_t yPressedActual{};
	int8_t xPressed{};
	bool actionOnDepress{};
	uint32_t pressTime{};
	int32_t desiredLength{};
	int32_t originallyPressedClipActualLength{};
	bool pressedHead{};

	int32_t pressedClipInstanceIndex{};
	Output* pressedClipInstanceOutput{};
	int32_t pressedClipInstanceXScrollWhenLastInValidPosition{};
	bool pressedClipInstanceIsInValidPosition{};
	bool pressedInstanceWasEmptyOnPress{};

	bool blinkOn{};

	bool doingAutoScrollNow;
	bool mustRedrawTickSquares{};

	int32_t autoScrollNumSquaresBehind{};

	int32_t lastInteractedOutputIndex;
	/// The row last auditioned, which keeps all its samples loaded while in the arranger (see getSampleNeed()). Only
	/// compared, never followed: it may have been deleted since.
	Output* lastAuditionedOutput = nullptr;
	int32_t lastInteractedPos;
	uint8_t lastInteractedSection;
	ClipInstance* lastInteractedClipInstance;

	int32_t lastInteractedArrangementPos;

	int32_t lastTickSquare{};

	int32_t xScrollWhenPlaybackStarted{};

	// ui
	UIType getUIType() override { return UIType::ARRANGER; }
	UIModControllableContext getUIModControllableContext() override { return UIModControllableContext::SONG; }

	Clip* getClipForSelection();

	void requestRendering(UI* ui, uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);

	// Time selection (arranger_time_selection.cpp): Learn + pads select a range of time on every track, which
	// Shift + Save cuts out, Shift + <> inserts as a gap (right) or cuts (left) and <> + Back clears
	[[nodiscard]] bool hasTimeSelection() const { return timeSelectionActive; }
	[[nodiscard]] int32_t getTimeSelectionStart() const { return timeSelectionStart; }
	[[nodiscard]] int32_t getTimeSelectionEnd() const { return timeSelectionEnd; }
	[[nodiscard]] int32_t selectionOffScreenDirection() const;
	[[nodiscard]] bool canMoveSelectionHere() const;
	[[nodiscard]] bool canCopySelectionHere() const;
	[[nodiscard]] bool arrangementHasContent() const;
	void clearTimeSelection();

	// Moving or copying the selected time. The song after the edit is described as pieces of the song before it, in
	// the order they end up in; the first one starts at 0 and is what stays put.
	struct TimePiece {
		int32_t srcStart;
		int32_t srcEnd; // INT32_MAX for "to the end of the song"
		int32_t destStart;
		bool duplicate; // A copy: instances in it never keep a white clip, which belongs to the original
	};
	static constexpr int32_t kMaxTimePieces = 4;
	struct InstancePiece {
		int32_t pos;
		int32_t length;
		Clip* clip;
	};

	// The selection as undo restores it
	struct SelectionState {
		bool active;
		int32_t start;
		int32_t end;
	};
	[[nodiscard]] SelectionState selectionState() const {
		return {timeSelectionActive, timeSelectionStart, timeSelectionEnd};
	}
	void applySelectionState(SelectionState state);

	// The actions the Select menu offers in the arranger (gui/context_menu/arranger_time_menu.cpp)
	enum class SelectionAction {
		PLAY_FROM_HERE,
		CUT,
		CLEAR,
		INSERT_GAP,
		DUPLICATE,
		MAKE_UNIQUE,
		LOOP,
		MOVE_HERE,
		COPY_HERE,
		JUMP_TO_SELECTION,
		NAME_PART,
		SELECT_SCREEN,
		PARTS_LIST,
		JUMP_TO_START,
		DESELECT,
		SWITCH_VERSION,
		DELETE_VERSION,
		CLEAR_ARRANGEMENT
	};
	void doSelectionAction(SelectionAction selectionAction);
	[[nodiscard]] bool canMakeSelectionUnique() const;
	[[nodiscard]] bool selectionIsLooping() const;
	void formatSelectionTitle(char* buffer, int32_t bufferSize);
	[[nodiscard]] bool selectionIsPart() { return selectedPartName() != nullptr; }
	void selectPart(int32_t i);
	[[nodiscard]] int32_t selectedPartIndex() const;
	void confirmDeleteOtherVersion();
	void confirmDeleteOutput(Output* output);
	void clearArrangementConfirmed();
	void requestClearArrangement();
	void formatTimeRange(int32_t start, int32_t end, char* buffer, int32_t bufferSize);
	void formatTimeLength(int32_t length, char* buffer, int32_t bufferSize);
	void formatPosPoint(int32_t pos, char* buffer, int32_t bufferSize);
	void formatVisibleRange(char* buffer, int32_t bufferSize);
	void renderDisplay();

	// Actions offered when holding a clip instance and pressing Select
	enum class InstanceAction { OPEN_CLIP, SPLIT_HERE, TOGGLE_UNIQUE, MOVE_TO_SESSION, DELETE_INSTANCE };
	[[nodiscard]] bool canDoInstanceAction(Output* output, int32_t instancePos, int32_t splitPos,
	                                       InstanceAction action) const;
	[[nodiscard]] bool isInstanceClipUnique(Output* output, int32_t instancePos) const;
	void doInstanceAction(Output* output, int32_t instancePos, int32_t splitPos, int8_t yDisplay,
	                      InstanceAction action);

	// Song position (arranger_position.cpp): seconds from the start of the song to a position, following tempo
	// automation, and the bar + time readout + timeline minimap on the OLED
	double secondsAtArrangementPos(int32_t pos);

	/// The song is being deleted: a selection kept for it mustn't come back for a later song at the same address
	void forgetSong(Song const* song) {
		if (timeSelectionSong == song) {
			timeSelectionSong = nullptr;
		}
		uniqueSliceAnchor.active = false;
		uniqueSliceAnchor.padHeld = false;
		uniqueSliceAnchor.output = nullptr;
	}
	void goToSongView();
	/// Cleans up arranger-only selection state whenever the user leaves the arranger for Session View.
	void onLeaveArrangerToSession() {
		clearTimeSelection();
		timeSelectionSong = nullptr;
	}

private:
	void renderNormalOLED(deluge::hid::display::oled_canvas::Canvas& canvas);
	void drawTimelineMinimap(deluge::hid::display::oled_canvas::Canvas& canvas, int32_t xScroll, int32_t xZoom,
	                         int32_t songEnd, bool playing, int32_t playPos);
	void updatePositionReadout(bool force);
	void displayArrangerScrollPos();
	int32_t accelerateScroll(int32_t offset);
	void scrollToPos(int32_t newScroll, bool animate = true);
	void jumpToPlayhead();
	static void formatSongTime(int32_t seconds, char* buffer, int32_t bufferSize);

	uint32_t positionScreenGeneration = 0xFFFFFFFF; // OLED main image the readout may draw on (the normal screen)
	bool positionShown = false;
	int32_t positionLastPos = -1;
	int32_t positionDrawnBar = -1;
	int32_t positionDrawnSecond = -1;
	int32_t positionDrawnPart = -2;
	int32_t positionDrawnVersion = -1;
	int32_t positionDrawnScroll = -1;
	int32_t positionDrawnZoom = -1;
	int32_t positionDrawnSongEnd = -1;
	int32_t positionDrawnPlayPixel = -2;

	enum class TimeEdit { CUT, INSERT, CLEAR };
	enum class FlashKind : uint8_t { NORMAL, CUT };
	bool editTime(TimeEdit edit, int32_t start, int32_t end, SelectionState after, bool isNudge = false,
	              bool* outViewportChanged = nullptr);
	void nudgeTimeAtSelection(int32_t direction);
	void popupTimeEdit(char const* verb, int32_t start, int32_t end, char const* detail = nullptr);
	void popupInstanceLength(ClipInstance const* clipInstance);
	void flashTime(int32_t start, int32_t end, FlashKind kind = FlashKind::NORMAL);
	[[nodiscard]] bool selectionIsNewest() const;
	void markSelectionNewest();
	[[nodiscard]] int32_t shiftMarkerPos() const;
	void renderShiftMarkerOLED(deluge::hid::display::oled_canvas::Canvas& canvas);
	void renderLearnHintOLED(deluge::hid::display::oled_canvas::Canvas& canvas);
	void renderHeldInstanceOLED(deluge::hid::display::oled_canvas::Canvas& canvas);
	void renderAuditionOverlayOLED(deluge::hid::display::oled_canvas::Canvas& canvas, Output* output);
	void timeSelectionGraphicsRoutine();
	bool timeSelectionBackButton();
	bool timeSelectionSelectButton();
	void playFromSelection();
	void jumpToTimeSelection();
	void jumpToArrangementStart();
	void selectCurrentScreen();

	std::optional<ActionResult> timeSelectionPadAction(int32_t x, int32_t y, int32_t velocity);
	bool timeSelectionPlayButton();
	bool openClipInLoop(int32_t x, int32_t y);

	// Parts (arranger_parts_view.cpp): named stretches of the arrangement
	bool partsSelectEncoder(int8_t offset);
	bool partsSelectButton();
	void openPartNameEditor();
	void renderParts(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth]);
	char const* selectedPartName();
	bool remapParts(TimePiece const* pieces, int32_t numPieces, bool apply, ActionRef action);
	bool versionSongButton(deluge::gui::combos::ButtonInput const& in);
	void stepPart(int32_t offset);
	void switchVersion();
	void deleteOtherVersion();
	bool pendingPartName = false; // Learn + Select pressed: open the name editor when Learn is let go
	void toggleSelectionLoop();
	bool moveSelectedTime(int32_t padPos, bool copy);
	int32_t makeTimePieces(bool copy, int32_t dest, TimePiece* pieces);
	bool planBlockEdit(TimePiece const* pieces, int32_t numPieces, int32_t* maxPieces);
	void applyBlockEdit(Output* output, TimePiece const* pieces, int32_t numPieces, InstancePiece* scratch,
	                    ActionRef action);
	bool remapSongAutomation(TimePiece const* pieces, int32_t numPieces, ActionRef action, bool apply,
	                         ParamNode* scratch, int32_t* maxNodes);
	Clip* takeBlockCopy(Output* output, int32_t instanceIndex, int32_t pieceIndex, ActionRef action);
	bool makeTurnedCopy(Output* output, Clip* clip, int32_t turn, int32_t pieceLength, int32_t instanceIndex,
	                    int32_t pieceIndex, bool exactLength = false);
	void timeSelectionLearnButton(bool on);
	void timeSelectionPadPress(int32_t x);
	bool editSelectedTime(TimeEdit edit);
	bool planTimeEdit(TimeEdit edit);
	void discardTimeEditCopies();
	Clip* takeTimeEditCopy(Output* output, ActionRef action);
	void applyTimeEdit(TimeEdit edit, Output* output, ActionRef action);
	void insertClipInstancePiece(Output* output, int32_t pos, int32_t length, Clip* clip, ActionRef action);
	void renderTimeSelection(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth]);
	void renderTimeSelectionOLED(deluge::hid::display::oled_canvas::Canvas& canvas);
	void renderUniqueSliceAnchorOLED(deluge::hid::display::oled_canvas::Canvas& canvas);
	void popupTimeSelection();

	// Single-instance menu / actions & partial unique slicing
	void openHeldClipInstance();
	void deleteHeldClipInstance();
	void openInstanceMenu();
	bool splitClipInstanceAt(Output* output, int32_t instancePos, int32_t splitPos);
	bool planInstanceSliceUnique(Output* output, int32_t instanceIndex, int32_t rangeStart, int32_t rangeEnd,
	                             int32_t* outExtraInstances);
	void applyInstanceSliceUnique(Output* output, int32_t instanceIndex, int32_t rangeStart, int32_t rangeEnd,
	                              ActionRef action);
	bool makeClipInstanceRangeUnique(Output* output, int32_t instancePos, int32_t rangeStart, int32_t rangeEnd,
	                                 int8_t yDisplay);
	bool makeSelectionUnique();
	void commitPendingUniqueAnchor();
	void editPendingUniqueAnchor();
	bool uniqueSliceAnchorOutputValid();
	void cancelPendingUniqueAnchor(bool showPopup);
	void toggleClipInstanceUnique(Output* output, int32_t instancePos, int8_t yDisplay);
	void moveClipInstanceToSession(Output* output, int32_t instancePos, int8_t yDisplay);
	void deleteClipInstanceAt(Output* output, int32_t instancePos);

	bool timeSelectionActive = false;
	ActionId timeSelectionMark = 0; // The newest undo step when the selection was made: Back ends it until another
	bool shiftMarkerShown = false;  // Shift held: the column where <> adds or removes time lights up
	int32_t flashStart = 0;         // A stretch just edited lights up for a moment
	int32_t flashEnd = 0;
	uint32_t flashUntil = 0;
	FlashKind flashKind = FlashKind::NORMAL;
	Song* timeSelectionSong = nullptr; // The selection lasts while the arranger is left and come back to, in this song
	int32_t timeSelectionStart = 0;    // Ticks, end exclusive
	int32_t timeSelectionEnd = 0;
	struct {
		bool used = false;      // Learn did something since it was pressed, so its release doesn't end the selection
		bool hasAnchor = false; // A pad pressed during this hold of Learn: the next one spans from it
		int32_t anchorStart = 0;
		int32_t anchorEnd = 0;
	} timeSelectionGesture;
	uint16_t timeSelectionPadsHeld[kDisplayHeight]{}; // Presses the selection took, so their releases are swallowed
	// A pad inside the selection held down: another pad moves the selected time there (Shift: copies it), Play loops
	// it. Let go without doing anything, it ends the selection as before.
	struct {
		bool held = false;
		bool used = false;
		int8_t x = 0;
		int8_t y = 0;
	} timeSelectionGrab;

	// Shift + pad on a multi-pad section clip arms this anchor: a second pad on the same clip (or the same pad again
	// for a 1-pad slice) turns just [pad1..pad2] into a white clip; releasing Shift or tapping another clip turns the
	// whole clip white as before. Back cancels.
	struct {
		bool active = false;
		Output* output = nullptr;
		int32_t instancePos = 0;
		int32_t anchorStart = 0;
		int32_t anchorEnd = 0;
		int8_t yDisplay = 0;
		bool padHeld = false;
		int8_t heldX = 0;
		int8_t heldY = 0;
	} uniqueSliceAnchor;

	// White copies of clips, their content turned to start where a piece of an instance starts mid-loop. Made before
	// an edit changes anything (at most one per track for cut / gap / clear; one per moved piece for move / copy),
	// then put in the song as the edit uses them.
	static constexpr int32_t kMaxTimeEditCopies = 64;
	struct TimeEditCopy {
		Output* output;
		Clip* clip;
		int32_t instanceIndex = -1; // Move / copy only: which instance and piece the copy is for
		int32_t pieceIndex = -1;
	};
	TimeEditCopy timeEditCopies[kMaxTimeEditCopies]{};
	int32_t numTimeEditCopies = 0;

	void changeOutputType(OutputType newOutputType);
	void moveClipToSession();
	static bool makeClipIntoSectionClip(Output* output, Clip* clip);
	static Error moveArrangementOnlyClipToSession(Clip* clip, int32_t session_index, uint8_t section);
	void auditionPadAction(bool on, int32_t y, UI* ui);
	void beginAudition(Output* output);
	void endAudition(Output* output, bool evenIfPlaying = false);
	ClipInstance* getClipInstanceToPreview(Output* output);
	bool startClipPreview(Output* output);
	void stopClipPreview();
	void clipPreviewRoutine();
	bool startingClipPreview = false;
	ModelStackWithNoteRow* getNoteRowForAudition(ModelStack* modelStack, Kit* kit);
	Drum* getDrumForAudition(Kit* kit);
	void drawAuditionSquare(int32_t yDisplay, RGB thisImage[]);
	void setNoSubMode();
	void outputActivated(Output* output);
	void outputDeactivated(Output* output);
	/// focusPos: an arrangement position (the pad tapped or held) to scroll the clip to, or -1 for the arranger's
	/// scroll
	void transitionToClipView(ClipInstance* clipInstance, int32_t focusPos = -1);
	void deleteClipInstance(Output* output, int32_t clipInstanceIndex, ClipInstance* clipInstance, ActionRef action,
	                        bool clearingWholeArrangement = false);
	void clearArrangement();
	void interactWithClipInstance(Output* output, int32_t yDisplay, ClipInstance* clipInstance);
	void rememberInteractionWithClipInstance(int32_t yDisplay, ClipInstance* clipInstance);
	void deleteOutput();
	void auditionEnded();
	void changeOutputToAudio();
	bool renderRowForOutput(ModelStack* modelStack, Output* output, int32_t xScroll, uint32_t xZoom, RGB* image,
	                        uint8_t occupancyMask[], int32_t renderWidth, int32_t ignoreI);
	Instrument* createNewInstrument(OutputType newOutputType, bool* instrumentAlreadyInSong);
	uint32_t doActualRender(int32_t xScroll, uint32_t xZoom, uint32_t whichRows, RGB* image,
	                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t renderWidth,
	                        int32_t imageWidth);

	// edit pad actions
	void cloneClipInstanceToWhite(Output* output, int32_t x, int32_t y, int32_t xScroll);
	void createNewClipInstance(Output* output, int32_t x, int32_t y, int32_t squareStart, int32_t squareEnd,
	                           int32_t xScroll);
	ClipInstance* createClipInstance(Output* output, int32_t y, int32_t squareStart);
	Clip* getLastUsedSectionClipForOutput(Output* output, int32_t pos);
	Clip* getClipForNewClipInstance(Output* output, int32_t pos, Output* lastOutputInteractedWith,
	                                ClipInstance* lastClipInstance);
	Clip* getClipFromSection(Output* output);
	void adjustClipInstanceLength(Output* output, int32_t x, int32_t y, int32_t squareStart, int32_t squareEnd);
	void moveClipInstanceEdgeToSquare(Output* output, int32_t y, int32_t squareStart, int32_t squareEnd);
	void copyClipInstanceToSquare(Output* output, int32_t y, int32_t squareStart);
	void deleteClipInstance(Output* output, ClipInstance* clipInstance);
	void createNewClipForClipInstance(Output* output, ClipInstance* clipInstance);
	void recordEditPadPress(Output* output, ClipInstance* clipInstance, int32_t x, int32_t y, int32_t xScroll);
};

extern ArrangerView arrangerView;
