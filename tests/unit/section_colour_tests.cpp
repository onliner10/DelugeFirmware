#include "gui/colour/section_colour.h"
#include <algorithm>
#include <cstdlib>
#include <set>

#include "CppUTest/TestHarness.h"

using namespace deluge::gui::colours;

namespace {
int32_t circularHueDistance(int32_t a, int32_t b) {
	int32_t d = std::abs(wrapHue(a) - wrapHue(b));
	return std::min(d, kHueCircle - d);
}
} // namespace

TEST_GROUP(SectionColourTests){};

TEST(SectionColourTests, firstEightSectionsAreWellSeparated) {
	for (size_t i = 0; i < 8; ++i) {
		for (size_t j = i + 1; j < 8; ++j) {
			int32_t dist = circularHueDistance(kSectionHues[i], kSectionHues[j]);
			CHECK_TRUE(dist >= 14);
		}
	}
}

TEST(SectionColourTests, adjacentFirstEightSectionsHaveStrongContrast) {
	for (size_t i = 0; i + 1 < 8; ++i) {
		int32_t dist = circularHueDistance(kSectionHues[i], kSectionHues[i + 1]);
		CHECK_TRUE(dist >= 30);
	}
}

TEST(SectionColourTests, rootNoteMatchesExactSectionHueAcrossOctaves) {
	for (int32_t sec = 0; sec < 8; ++sec) {
		int32_t secHue = kSectionHues[sec];
		for (int32_t root = 0; root < 12; ++root) {
			for (int32_t oct = -2; oct <= 8; ++oct) {
				int32_t yNote = oct * 12 + root;
				LONGS_EQUAL(secHue, sectionNoteHue(secHue, yNote, root, 0));
			}
		}
	}
}

TEST(SectionColourTests, noteBandStaysWithinSixHueUnitsAndDistinguishesAllTwelveSemitones) {
	int32_t secHue = kSectionHues[0];
	std::set<int32_t> seenHues;
	for (int32_t semi = 0; semi < 12; ++semi) {
		int32_t h = sectionNoteHue(secHue, 60 + semi, 0, 0);
		CHECK_TRUE(circularHueDistance(h, secHue) <= 6);
		seenHues.insert(h);
	}
	LONGS_EQUAL(12, static_cast<long>(seenHues.size()));
}

TEST(SectionColourTests, shiftOffsetMovesSectionNoteAndAudioHueTogether) {
	int32_t secHue = kSectionHues[1];
	int32_t shiftedRoot = sectionNoteHue(secHue, 60, 0, 6);
	int32_t shiftedAudio = sectionClipHue(secHue, 6);
	LONGS_EQUAL(shiftedAudio, shiftedRoot);
	CHECK_TRUE(shiftedRoot != secHue);
}

TEST(SectionColourTests, arrangerBodyRetainsPureSaturation) {
	RGB red(255, 0, 0);
	RGB body = arrangerClipBodyColour(red);
	CHECK_TRUE(body.r > 0);
	LONGS_EQUAL(0, body.g);
	LONGS_EQUAL(0, body.b);
	CHECK_TRUE(body.r < red.dim(3).r);
}

TEST(SectionColourTests, kitRowStepSeparatesFirstSevenRows) {
	for (int32_t i = 0; i < 7; ++i) {
		for (int32_t j = i + 1; j < 7; ++j) {
			int32_t a = kitNoteRowColourOffset(i);
			int32_t b = kitNoteRowColourOffset(j);
			int32_t d = std::abs(a - b);
			int32_t circ = std::min(d, 72 - d);
			CHECK_TRUE(circ >= 10);
		}
	}
}
