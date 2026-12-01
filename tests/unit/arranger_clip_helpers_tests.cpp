#include "CppUTest/TestHarness.h"
#include "model/clip/arranger_clip_helpers.h"
#include <vector>

using namespace deluge::arranger;

namespace {

struct ChangeRecord {
	int32_t posBefore;
	int32_t posAfter;
	int32_t lenBefore;
	int32_t lenAfter;
};

void assertStrictlySortedAndNonOverlapping(std::vector<InstanceSpan> const& spans) {
	for (size_t i = 0; i < spans.size(); i++) {
		CHECK_TRUE(spans[i].pos >= 0);
		CHECK_TRUE(spans[i].length > 0);
		if (i > 0) {
			CHECK_TRUE(spans[i - 1].pos < spans[i].pos);
		}
	}
}

void assertNoOverlaps(std::vector<InstanceSpan> const& spans) {
	assertStrictlySortedAndNonOverlapping(spans);
	for (size_t i = 1; i < spans.size(); i++) {
		CHECK_TRUE(spans[i - 1].pos + spans[i - 1].length <= spans[i].pos);
	}
}

// Simulates ConsequenceClipInstanceChange::revert(time): binary-searches by current key and updates pos/length
void replayChanges(std::vector<InstanceSpan>& spans, std::vector<ChangeRecord> const& log, bool undo) {
	auto applyOne = [&](ChangeRecord const& rec) {
		int32_t searchKey = undo ? rec.posAfter : rec.posBefore;
		int32_t newPos = undo ? rec.posBefore : rec.posAfter;
		int32_t newLen = undo ? rec.lenBefore : rec.lenAfter;

		// Binary search assumes spans is strictly sorted by pos
		size_t lo = 0;
		size_t hi = spans.size();
		while (lo < hi) {
			size_t mid = lo + ((hi - lo) >> 1);
			if (spans[mid].pos < searchKey) {
				lo = mid + 1;
			}
			else {
				hi = mid;
			}
		}
		CHECK_TRUE(lo < spans.size());
		CHECK_EQUAL(searchKey, spans[lo].pos);
		spans[lo].pos = newPos;
		spans[lo].length = newLen;
		assertStrictlySortedAndNonOverlapping(spans);
	};

	if (undo) {
		for (auto it = log.rbegin(); it != log.rend(); ++it) {
			applyOne(*it);
		}
	}
	else {
		for (auto const& rec : log) {
			applyOne(rec);
		}
	}
}

} // namespace

TEST_GROUP(ArrangerClipHelpersTests){};

TEST(ArrangerClipHelpersTests, PushRightTouchingClipShiftsB) {
	std::vector<InstanceSpan> spans = {
	    {0, 4, false},
	    {4, 4, false},
	};
	auto plan = planPushRight(0, static_cast<int32_t>(spans.size()), 6, 1000, [&](int32_t k) { return spans[k]; });
	CHECK_FALSE(plan.clamped);
	CHECK_EQUAL(6, plan.newEnd);
	CHECK_EQUAL(1, plan.lastPushed);
	CHECK_EQUAL(10, plan.endCursor);
}

TEST(ArrangerClipHelpersTests, PushRightAbsorbsGapsAndCascadesOnlyAsNeeded) {
	// A=[0,4), B=[6,10), C=[10,14), D=[20,24). Extend A to 12 -> B=[12,16), C=[16,20), D untouched at [20,24)
	std::vector<InstanceSpan> spans = {
	    {0, 4, false},
	    {6, 4, false},
	    {10, 4, false},
	    {20, 4, false},
	};
	auto plan = planPushRight(0, static_cast<int32_t>(spans.size()), 12, 1000, [&](int32_t k) { return spans[k]; });
	CHECK_FALSE(plan.clamped);
	CHECK_EQUAL(12, plan.newEnd);
	CHECK_EQUAL(2, plan.lastPushed);
	CHECK_EQUAL(20, plan.endCursor);
}

TEST(ArrangerClipHelpersTests, PushRightClampsAtMaxSequenceLengthAndImmovableBarrier) {
	// A=[0,4), B=[4,8), C=[10,14), D=[19,20), max=20 -> sum(B,C,D)=9, maxEnd=11
	std::vector<InstanceSpan> spans = {
	    {0, 4, false},
	    {4, 4, false},
	    {10, 4, false},
	    {19, 1, false},
	};
	auto plan = planPushRight(0, static_cast<int32_t>(spans.size()), 15, 20, [&](int32_t k) { return spans[k]; });
	CHECK_TRUE(plan.clamped);
	CHECK_EQUAL(11, plan.newEnd);
	CHECK_EQUAL(2, plan.lastPushed); // B->[11,15), C->[15,19), D stays at [19,20)
	CHECK_EQUAL(19, plan.endCursor);

	// Immovable (linearly recording) clip at pos=16 blocks before maxSequenceLength=1000
	std::vector<InstanceSpan> spansWithRec = {
	    {0, 4, false},
	    {4, 4, false},
	    {16, 4, true},
	};
	auto planRec = planPushRight(0, static_cast<int32_t>(spansWithRec.size()), 20, 1000,
	                             [&](int32_t k) { return spansWithRec[k]; });
	CHECK_TRUE(planRec.clamped);
	CHECK_EQUAL(12, planRec.newEnd); // barrier 16 - len(B)=4 => 12
	CHECK_EQUAL(1, planRec.lastPushed);
	CHECK_EQUAL(16, planRec.endCursor);
}

TEST(ArrangerClipHelpersTests, PushRightForwardUndoRedoStaysStrictlySortedEvenAcrossOriginalPositions) {
	// Extend A from [0,4) to [0,14), pushing B past C's old position!
	std::vector<InstanceSpan> initial = {
	    {0, 4, false},
	    {4, 4, false},
	    {8, 4, false},
	    {20, 2, false},
	};
	std::vector<InstanceSpan> spans = initial;
	auto plan = planPushRight(0, static_cast<int32_t>(spans.size()), 14, 1000, [&](int32_t k) { return spans[k]; });
	CHECK_FALSE(plan.clamped);
	CHECK_EQUAL(14, plan.newEnd);
	CHECK_EQUAL(3, plan.lastPushed); // B=[14,18), C=[18,22) collides with D=[20,22) -> D=[22,24)
	CHECK_EQUAL(24, plan.endCursor);

	std::vector<ChangeRecord> log;
	int32_t cursor = plan.endCursor;
	for (int32_t k = plan.lastPushed; k >= 1; k--) {
		cursor -= spans[k].length;
		log.push_back({spans[k].pos, cursor, spans[k].length, spans[k].length});
		spans[k].pos = cursor;
		assertStrictlySortedAndNonOverlapping(spans);
	}
	int32_t newLen = plan.newEnd - spans[0].pos;
	log.push_back({spans[0].pos, spans[0].pos, spans[0].length, newLen});
	spans[0].length = newLen;
	assertNoOverlaps(spans);

	CHECK_EQUAL(14, spans[0].length);
	CHECK_EQUAL(14, spans[1].pos);
	CHECK_EQUAL(18, spans[2].pos);
	CHECK_EQUAL(22, spans[3].pos);

	// Undo restores exact initial state while staying sorted at every single step
	replayChanges(spans, log, true);
	assertNoOverlaps(spans);
	for (size_t i = 0; i < initial.size(); i++) {
		CHECK_EQUAL(initial[i].pos, spans[i].pos);
		CHECK_EQUAL(initial[i].length, spans[i].length);
	}

	// Redo restores exact pushed state while staying sorted at every single step
	replayChanges(spans, log, false);
	assertNoOverlaps(spans);
	CHECK_EQUAL(14, spans[0].length);
	CHECK_EQUAL(14, spans[1].pos);
	CHECK_EQUAL(18, spans[2].pos);
	CHECK_EQUAL(22, spans[3].pos);
}

TEST(ArrangerClipHelpersTests, PushLeftShiftsPrecedingClipsClampsAtZeroAndRevertsCleanly) {
	// C=[2,6), B=[8,12), A=[12,16). Extend A left to 6 -> B=[2,6) pushes C=[0,4)? Wait: minPos=0+4+4=8!
	// So desired=6 clamps to 8: B->[4,8), C stays at [2,6)? Wait: C=[2,6) ends at 6 > 4 -> C->[0,4)!
	std::vector<InstanceSpan> initial = {
	    {2, 4, false},
	    {8, 4, false},
	    {12, 4, false},
	};
	std::vector<InstanceSpan> spans = initial;
	auto plan = planPushLeft(2, 6, 0, [&](int32_t k) { return spans[k]; });
	CHECK_TRUE(plan.clamped);
	CHECK_EQUAL(8, plan.newPos);
	CHECK_EQUAL(0, plan.firstPushed);
	CHECK_EQUAL(0, plan.startCursor);

	std::vector<ChangeRecord> log;
	int32_t cursor = plan.startCursor;
	for (int32_t k = plan.firstPushed; k <= 1; k++) {
		log.push_back({spans[k].pos, cursor, spans[k].length, spans[k].length});
		spans[k].pos = cursor;
		cursor += spans[k].length;
		assertStrictlySortedAndNonOverlapping(spans);
	}
	int32_t oldEnd = spans[2].pos + spans[2].length;
	log.push_back({spans[2].pos, plan.newPos, spans[2].length, oldEnd - plan.newPos});
	spans[2].pos = plan.newPos;
	spans[2].length = oldEnd - plan.newPos;
	assertNoOverlaps(spans);

	CHECK_EQUAL(0, spans[0].pos);
	CHECK_EQUAL(4, spans[1].pos);
	CHECK_EQUAL(8, spans[2].pos);
	CHECK_EQUAL(8, spans[2].length);

	replayChanges(spans, log, true);
	assertNoOverlaps(spans);
	for (size_t i = 0; i < initial.size(); i++) {
		CHECK_EQUAL(initial[i].pos, spans[i].pos);
		CHECK_EQUAL(initial[i].length, spans[i].length);
	}

	replayChanges(spans, log, false);
	assertNoOverlaps(spans);
	CHECK_EQUAL(0, spans[0].pos);
	CHECK_EQUAL(4, spans[1].pos);
	CHECK_EQUAL(8, spans[2].pos);
	CHECK_EQUAL(8, spans[2].length);
}

TEST(ArrangerClipHelpersTests, StepSessionClipBySectionSortsAscendingAndWrapsThroughEmpty) {
	struct MockClip {
		int32_t track;
		uint8_t section;
	};
	// Track 1 clips are deliberately scrambled in session order, mixed with track 2 clips,
	// and track 1 has two clips sharing section 1 to test deterministic tie-breaking.
	std::vector<MockClip> clips = {
	    {1, 4}, // idx 0 -> Sec 5
	    {2, 0}, // idx 1 (other track)
	    {1, 1}, // idx 2 -> Sec 2 (first)
	    {1, 0}, // idx 3 -> Sec 1
	    {2, 3}, // idx 4 (other track)
	    {1, 1}, // idx 5 -> Sec 2 (second)
	    {1, 2}, // idx 6 -> Sec 3
	};
	auto step = [&](int32_t cur, int32_t offset) {
		return stepSessionClipBySection(
		    static_cast<int32_t>(clips.size()), cur, offset, [&](int32_t i) { return clips[i].track == 1; },
		    [&](int32_t i) { return clips[i].section; });
	};

	// Expected forward order: 3(s0) -> 2(s1) -> 5(s1) -> 6(s2) -> 0(s4) -> -1(empty) -> 3(s0)
	CHECK_EQUAL(3, step(-1, 1));
	CHECK_EQUAL(2, step(3, 1));
	CHECK_EQUAL(5, step(2, 1));
	CHECK_EQUAL(6, step(5, 1));
	CHECK_EQUAL(0, step(6, 1));
	CHECK_EQUAL(-1, step(0, 1));
	CHECK_EQUAL(3, step(-1, 1));

	// Expected backward order: -1 -> 0(s4) -> 6(s2) -> 5(s1) -> 2(s1) -> 3(s0) -> -1
	CHECK_EQUAL(0, step(-1, -1));
	CHECK_EQUAL(6, step(0, -1));
	CHECK_EQUAL(5, step(6, -1));
	CHECK_EQUAL(2, step(5, -1));
	CHECK_EQUAL(3, step(2, -1));
	CHECK_EQUAL(-1, step(3, -1));

	// Multi-step offsets
	CHECK_EQUAL(5, step(3, 2));
	CHECK_EQUAL(2, step(6, -2));

	// Track with no session clips always returns -1
	CHECK_EQUAL(-1, stepSessionClipBySection(
	                    static_cast<int32_t>(clips.size()), -1, 1, [&](int32_t i) { return clips[i].track == 99; },
	                    [&](int32_t i) { return clips[i].section; }));
}

TEST(ArrangerClipHelpersTests, FindPrecedingSectionClipInstanceRespectsPositionAndSkipsWhiteAndEmpty) {
	struct MockInst {
		int32_t pos;
		bool isSection;
	};
	std::vector<MockInst> insts = {
	    {0, true},   // idx 0: Sec 1
	    {4, false},  // idx 1: white clip
	    {8, true},   // idx 2: Sec 3
	    {12, false}, // idx 3: empty
	    {16, true},  // idx 4: Sec 2
	};
	auto findBefore = [&](int32_t pos) {
		return findPrecedingSectionClipInstance(
		    static_cast<int32_t>(insts.size()), pos, [&](int32_t i) { return insts[i].pos; },
		    [&](int32_t i) { return insts[i].isSection; });
	};

	CHECK_EQUAL(-1, findBefore(0)); // Nothing before 0
	CHECK_EQUAL(0, findBefore(4));  // Sec 1 at pos 0
	CHECK_EQUAL(0, findBefore(6));  // Skips white clip at pos 4, finds Sec 1 at pos 0
	CHECK_EQUAL(0, findBefore(8));  // Strictly before pos 8 -> skips white at 4, finds idx 0
	CHECK_EQUAL(2, findBefore(12)); // Finds Sec 3 at pos 8
	CHECK_EQUAL(2, findBefore(15)); // Skips empty at pos 12, finds Sec 3 at pos 8
	CHECK_EQUAL(4, findBefore(20)); // Finds Sec 2 at pos 16
}

TEST(ArrangerClipHelpersTests, PlanUniqueSliceTailFillOnEightBarClip) {
	// 8-bar clip instance [0, 800) backed by an 8-bar loop (800 ticks); slice last 2 bars [600, 800) for a fill
	auto plan = planUniqueSlice(0, 800, 800, false, 600, 800);
	CHECK_TRUE(plan.valid);
	CHECK_EQUAL(600, plan.sliceStart);
	CHECK_EQUAL(200, plan.sliceLength);
	CHECK_EQUAL(600, plan.sliceTurn); // Rotated 6 bars into the 8-bar loop
	CHECK_TRUE(plan.hasPrefix);
	CHECK_EQUAL(600, plan.prefixLength);
	CHECK_FALSE(plan.hasSuffix);
	CHECK_FALSE(plan.suffixNeedsCopy);
	CHECK_EQUAL(1, plan.extraInstances);

	// 8-bar clip instance [0, 800) backed by a 1-bar loop (100 ticks); slice last 1 bar [700, 800)
	auto aligned = planUniqueSlice(0, 800, 100, false, 700, 800);
	CHECK_TRUE(aligned.valid);
	CHECK_EQUAL(700, aligned.sliceStart);
	CHECK_EQUAL(100, aligned.sliceLength);
	CHECK_EQUAL(0, aligned.sliceTurn); // Loop-aligned
	CHECK_TRUE(aligned.hasPrefix);
	CHECK_EQUAL(700, aligned.prefixLength);
	CHECK_FALSE(aligned.hasSuffix);
	CHECK_EQUAL(1, aligned.extraInstances);
}

TEST(ArrangerClipHelpersTests, PlanUniqueSliceMiddleDistinguishesLoopAlignedVsMidLoopSuffix) {
	// 8-bar instance [100, 900) backed by a 2-bar loop (200 ticks); slice bars 3-4 -> [300, 500)
	// Prefix [100, 300) = 200 (aligned), Slice [300, 500) = 200 (turn 0), Suffix [500, 900) = 400 (offset 400 % 200 ==
	// 0)
	auto aligned = planUniqueSlice(100, 800, 200, false, 300, 500);
	CHECK_TRUE(aligned.valid);
	CHECK_TRUE(aligned.hasPrefix);
	CHECK_EQUAL(200, aligned.prefixLength);
	CHECK_EQUAL(300, aligned.sliceStart);
	CHECK_EQUAL(200, aligned.sliceLength);
	CHECK_EQUAL(0, aligned.sliceTurn);
	CHECK_TRUE(aligned.hasSuffix);
	CHECK_EQUAL(500, aligned.suffixPos);
	CHECK_EQUAL(400, aligned.suffixLength);
	CHECK_FALSE(aligned.suffixNeedsCopy); // Suffix stays the original section clip!
	CHECK_EQUAL(2, aligned.extraInstances);

	// Same 8-bar instance [100, 900), now backed by an 8-bar loop (800 ticks); slice [300, 500)
	auto midLoop = planUniqueSlice(100, 800, 800, false, 300, 500);
	CHECK_TRUE(midLoop.valid);
	CHECK_TRUE(midLoop.hasPrefix);
	CHECK_EQUAL(200, midLoop.prefixLength);
	CHECK_EQUAL(200, midLoop.sliceTurn);
	CHECK_TRUE(midLoop.hasSuffix);
	CHECK_EQUAL(500, midLoop.suffixPos);
	CHECK_EQUAL(400, midLoop.suffixLength);
	CHECK_TRUE(midLoop.suffixNeedsCopy); // Suffix starts 4 bars into an 8-bar loop -> needs turned copy
	CHECK_EQUAL(400, midLoop.suffixTurn);
	CHECK_EQUAL(2, midLoop.extraInstances);
}

TEST(ArrangerClipHelpersTests, PlanUniqueSliceHeadWholeClampedAndEmptyRanges) {
	// Head slice [0, 100) of [0, 800) with 4-bar loop (400 ticks): no prefix, suffix starts mid-loop at 100
	auto head = planUniqueSlice(0, 800, 400, false, 0, 100);
	CHECK_TRUE(head.valid);
	CHECK_FALSE(head.hasPrefix);
	CHECK_EQUAL(0, head.sliceStart);
	CHECK_EQUAL(100, head.sliceLength);
	CHECK_EQUAL(0, head.sliceTurn);
	CHECK_TRUE(head.hasSuffix);
	CHECK_EQUAL(100, head.suffixPos);
	CHECK_EQUAL(700, head.suffixLength);
	CHECK_TRUE(head.suffixNeedsCopy);
	CHECK_EQUAL(100, head.suffixTurn);
	CHECK_EQUAL(1, head.extraInstances);

	// Range wider than the clip clamps to the whole clip: 0 extra instances, no prefix or suffix
	auto whole = planUniqueSlice(200, 400, 400, false, 0, 1000);
	CHECK_TRUE(whole.valid);
	CHECK_FALSE(whole.hasPrefix);
	CHECK_FALSE(whole.hasSuffix);
	CHECK_EQUAL(200, whole.sliceStart);
	CHECK_EQUAL(400, whole.sliceLength);
	CHECK_EQUAL(0, whole.sliceTurn);
	CHECK_EQUAL(0, whole.extraInstances);

	// Non-overlapping range returns invalid
	auto missBefore = planUniqueSlice(200, 400, 400, false, 0, 200);
	CHECK_FALSE(missBefore.valid);
	auto missAfter = planUniqueSlice(200, 400, 400, false, 600, 800);
	CHECK_FALSE(missAfter.valid);
}
