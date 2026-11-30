#include "CppUTest/TestHarness.h"

#include "gui/views/arranger_viewport.h"

using namespace deluge::gui::arranger_viewport;

namespace {
constexpr int32_t kBar = 192;
constexpr int32_t kWidth = 16;
constexpr int32_t kMaxLen = 1000000;
} // namespace

TEST_GROUP(ArrangerViewportTest){};

// When stranded past a shortened song end (e.g. after deleting the final clip), turning right must not teleport
// backwards, and turning left must step smoothly by one column instead of leaping back to song end.
TEST(ArrangerViewportTest, ManualScrollPastSongEndNeverTeleportsBackwards) {
	int32_t songEnd = 8 * kBar;
	int32_t stranded = 20 * kBar;

	// Turning right while stranded stays put instead of jumping back to bar 9.
	CHECK_EQUAL(stranded, computeManualScroll(stranded, 1, kBar, songEnd, false, kMaxLen, kWidth));
	// Turning left steps back by exactly one column instead of leaping 12 bars.
	CHECK_EQUAL(19 * kBar, computeManualScroll(stranded, -1, kBar, songEnd, false, kMaxLen, kWidth));
}

// Normal manual scrolling still clamps at 0 on the left and at songEnd on the right.
TEST(ArrangerViewportTest, ManualScrollNormalBoundsStillHold) {
	int32_t songEnd = 8 * kBar;
	CHECK_EQUAL(0, computeManualScroll(0, -1, kBar, songEnd, false, kMaxLen, kWidth));
	CHECK_EQUAL(1 * kBar, computeManualScroll(0, 1, kBar, songEnd, false, kMaxLen, kWidth));
	CHECK_EQUAL(8 * kBar, computeManualScroll(7 * kBar, 5, kBar, songEnd, false, kMaxLen, kWidth));
	// Empty song cannot scroll right from 0.
	CHECK_EQUAL(0, computeManualScroll(0, 1, kBar, 0, false, kMaxLen, kWidth));
}

// Dragging a clip instance allows temporary negative scroll on the left and moves back right cleanly.
TEST(ArrangerViewportTest, ManualScrollDraggingAllowsNegativeScroll) {
	CHECK_EQUAL(-kBar, computeManualScroll(0, -1, kBar, 8 * kBar, true, kMaxLen, kWidth));
	CHECK_EQUAL(-kBar, computeManualScroll(-2 * kBar, 1, kBar, 8 * kBar, true, kMaxLen, kWidth));
}

// Cutting time completely before the viewport shifts xScroll instantaneously so on-screen music stays glued in place.
TEST(ArrangerViewportTest, CutBeforeViewportAnchorsOnScreenMusicWithoutAnimation) {
	auto res = computeScrollAfterTimeEdit(TimeEditKind::CUT, 0, 8 * kBar, 16 * kBar, kBar, 24 * kBar, kMaxLen, kWidth);
	CHECK_TRUE(res.changed);
	CHECK_FALSE(res.animate);
	CHECK_EQUAL(8 * kBar, res.scroll);
}

// Cutting time straddling the left edge smoothly slides to reveal the splice point.
TEST(ArrangerViewportTest, CutStraddlingLeftEdgeRevealsSpliceSmoothly) {
	auto res = computeScrollAfterTimeEdit(TimeEditKind::CUT, 12 * kBar, 20 * kBar, 16 * kBar, kBar, 24 * kBar, kMaxLen,
	                                      kWidth);
	CHECK_TRUE(res.changed);
	CHECK_TRUE(res.animate);
	CHECK_EQUAL(12 * kBar, res.scroll);
}

// Cutting time on screen keeps the viewport steady when music remains visible.
TEST(ArrangerViewportTest, CutOnScreenKeepsViewportSteadyWhenMusicRemains) {
	auto res = computeScrollAfterTimeEdit(TimeEditKind::CUT, 4 * kBar, 8 * kBar, 0, kBar, 20 * kBar, kMaxLen, kWidth);
	CHECK_FALSE(res.changed);
	CHECK_EQUAL(0, res.scroll);
}

// Cutting everything from the left edge to the end of the song pulls back smoothly so the user sees the new song end
// rather than an empty pitch-black screen.
TEST(ArrangerViewportTest, CutAtSongEndPullsBackToAvoidEmptyVoid) {
	// Song was 24 bars, user was scrolled to bar 17 (16*kBar) and cut bars 17-24 -> newSongEnd = 16*kBar.
	auto res = computeScrollAfterTimeEdit(TimeEditKind::CUT, 16 * kBar, 24 * kBar, 16 * kBar, kBar, 16 * kBar, kMaxLen,
	                                      kWidth);
	CHECK_TRUE(res.changed);
	CHECK_TRUE(res.animate);
	CHECK_EQUAL(8 * kBar, res.scroll);
}

// Cutting time completely after the viewport leaves the viewport untouched.
TEST(ArrangerViewportTest, CutAfterViewportDoesNothing) {
	auto res = computeScrollAfterTimeEdit(TimeEditKind::CUT, 20 * kBar, 24 * kBar, 0, kBar, 24 * kBar, kMaxLen, kWidth);
	CHECK_FALSE(res.changed);
	CHECK_EQUAL(0, res.scroll);
}

// Inserting a gap completely before the viewport shifts xScroll instantaneously right so visible clips don't jump.
TEST(ArrangerViewportTest, InsertBeforeViewportAnchorsOnScreenMusic) {
	auto res =
	    computeScrollAfterTimeEdit(TimeEditKind::INSERT, 0, 4 * kBar, 16 * kBar, kBar, 36 * kBar, kMaxLen, kWidth);
	CHECK_TRUE(res.changed);
	CHECK_FALSE(res.animate);
	CHECK_EQUAL(20 * kBar, res.scroll);
}

// Inserting a gap on screen keeps the viewport steady so the user watches the gap open.
TEST(ArrangerViewportTest, InsertOnScreenStaysSteady) {
	auto res =
	    computeScrollAfterTimeEdit(TimeEditKind::INSERT, 4 * kBar, 8 * kBar, 0, kBar, 28 * kBar, kMaxLen, kWidth);
	CHECK_FALSE(res.changed);
	CHECK_EQUAL(0, res.scroll);
}

// Nudging a selection right past the right edge steps the viewport forward by one column to follow it.
TEST(ArrangerViewportTest, NudgeRightPastEdgeFollowsSelection) {
	auto res = computeScrollAfterTimeEdit(TimeEditKind::INSERT, 15 * kBar, 16 * kBar, 0, kBar, 32 * kBar, kMaxLen,
	                                      kWidth, true);
	CHECK_TRUE(res.changed);
	CHECK_FALSE(res.animate);
	CHECK_EQUAL(1 * kBar, res.scroll);
}

// Clear never moves the viewport because no clips shift.
TEST(ArrangerViewportTest, ClearNeverMovesViewport) {
	auto res =
	    computeScrollAfterTimeEdit(TimeEditKind::CLEAR, 0, 8 * kBar, 16 * kBar, kBar, 24 * kBar, kMaxLen, kWidth);
	CHECK_FALSE(res.changed);
	CHECK_EQUAL(16 * kBar, res.scroll);
}

// "Move here" moving an earlier selection forward lands [newStart, newEnd) immediately left of oldScroll;
// the viewport must smoothly slide left so the moved section AND what follows it are visible.
TEST(ArrangerViewportTest, MoveHereForwardSmoothlyRevealsMovedSelection) {
	// Selected bars 1-8 (0..8), scrolled to bar 25 (24), Move here -> lands at bars 17-24 (16..24).
	auto res = computeScrollAfterBlockMove(0, 8 * kBar, 16 * kBar, 24 * kBar, false, 24 * kBar, kBar, kMaxLen, kWidth);
	CHECK_TRUE(res.changed);
	CHECK_TRUE(res.animate);
	CHECK_EQUAL(16 * kBar, res.scroll);
}

// Duplicating a selection at the right edge of the screen slides minimally right so original and copy appear side by
// side.
TEST(ArrangerViewportTest, DuplicateOffRightEdgeRevealsCopyWithContext) {
	// Viewing bars 1-16 (0..16), selected bars 9-16 (8..16), Duplicate -> copy at bars 17-24 (16..24).
	auto res = computeScrollAfterBlockMove(8 * kBar, 16 * kBar, 16 * kBar, 24 * kBar, true, 0, kBar, kMaxLen, kWidth);
	CHECK_TRUE(res.changed);
	CHECK_TRUE(res.animate);
	CHECK_EQUAL(8 * kBar, res.scroll);
}

// Moving or duplicating within the visible screen keeps the viewport completely still.
TEST(ArrangerViewportTest, MoveOrDuplicateVisibleOnScreenDoesNotJump) {
	auto dup = computeScrollAfterBlockMove(0, 4 * kBar, 4 * kBar, 8 * kBar, true, 0, kBar, kMaxLen, kWidth);
	CHECK_FALSE(dup.changed);
	CHECK_EQUAL(0, dup.scroll);

	auto mov = computeScrollAfterBlockMove(0, 4 * kBar, 8 * kBar, 12 * kBar, false, 0, kBar, kMaxLen, kWidth);
	CHECK_FALSE(mov.changed);
	CHECK_EQUAL(0, mov.scroll);
}

// Minimap projection handles full span, narrow viewport min-width, and boundary clamping without overflow.
TEST(ArrangerViewportTest, MinimapRangeProjectionClampsAndRespectsMinWidth) {
	auto full = mapRangeToPixels(0, 32 * kBar, 32 * kBar, 1, 100, 1);
	CHECK_EQUAL(1, full.x0);
	CHECK_EQUAL(100, full.x1);

	// Very zoomed-in viewport (1/64 of song) at the far right still gets its minimum 4px box inside [1, 100].
	auto tinyRight = mapRangeToPixels(31 * kBar + kBar / 2, 32 * kBar, 32 * kBar, 1, 100, 4);
	CHECK_EQUAL(97, tinyRight.x0);
	CHECK_EQUAL(100, tinyRight.x1);

	// Very zoomed-in viewport at 0 gets its minimum 4px box inside [1, 100].
	auto tinyLeft = mapRangeToPixels(0, 1, 32 * kBar, 1, 100, 4);
	CHECK_EQUAL(1, tinyLeft.x0);
	CHECK_EQUAL(4, tinyLeft.x1);
}
