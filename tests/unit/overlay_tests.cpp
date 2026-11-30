#include "CppUTest/TestHarness.h"
#include "model/overlay.h"

using namespace deluge::overlay;

TEST_GROUP(OverlayTests){};

TEST(OverlayTests, PitchClassWrapsNegativesAndOctaves) {
	CHECK_EQUAL(0, pitchClass(0));
	CHECK_EQUAL(0, pitchClass(60)); // C4
	CHECK_EQUAL(4, pitchClass(64)); // E4
	CHECK_EQUAL(7, pitchClass(67)); // G4
	CHECK_EQUAL(11, pitchClass(-1));
	CHECK_EQUAL(0, pitchClass(-12));
	CHECK_EQUAL(10, pitchClass(-14));
}

TEST(OverlayTests, EligibleOutputTypes) {
	CHECK_TRUE(isEligibleOutputType(OutputType::SYNTH));
	CHECK_TRUE(isEligibleOutputType(OutputType::MIDI_OUT));
	CHECK_TRUE(isEligibleOutputType(OutputType::CV));
	CHECK_FALSE(isEligibleOutputType(OutputType::KIT));
	CHECK_FALSE(isEligibleOutputType(OutputType::AUDIO));
	CHECK_FALSE(isEligibleOutputType(OutputType::NONE));
}

TEST(OverlayTests, ChordStateOctavesModeHighlightsBassAcrossOctaves) {
	// Cmaj7 in first inversion: E3 (52), G3 (55), B3 (59), C4 (60)
	OverlayChordState state{};
	state.addNote(60);
	state.addNote(52);
	state.addNote(59);
	state.addNote(55);

	CHECK_TRUE(state.hasAny());
	CHECK_EQUAL(52, state.bassNote);
	CHECK_EQUAL(4, state.bassPitchClass); // E is the lowest note (bass)

	// Bass (E) recognized across all octaves in OCTAVES mode
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::BASS),
	            static_cast<int>(state.classifyNote(40, OverlayMode::OCTAVES))); // E2
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::BASS),
	            static_cast<int>(state.classifyNote(76, OverlayMode::OCTAVES))); // E5

	// Other chord tones recognized across all octaves
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::CHORD_TONE),
	            static_cast<int>(state.classifyNote(36, OverlayMode::OCTAVES))); // C2
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::CHORD_TONE),
	            static_cast<int>(state.classifyNote(67, OverlayMode::OCTAVES))); // G4
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::CHORD_TONE),
	            static_cast<int>(state.classifyNote(71, OverlayMode::OCTAVES))); // B4

	// Non-chord tones return NONE
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::NONE),
	            static_cast<int>(state.classifyNote(62, OverlayMode::OCTAVES))); // D4
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::NONE),
	            static_cast<int>(state.classifyNote(65, OverlayMode::OCTAVES))); // F4
}

TEST(OverlayTests, ChordStateExactModeMatchesOnlyExactMidiPitches) {
	OverlayChordState state{};
	state.addNote(48); // C3 (bass)
	state.addNote(67); // G4 (above 64 boundary)

	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::BASS), static_cast<int>(state.classifyNote(48, OverlayMode::EXACT)));
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::NONE), static_cast<int>(state.classifyNote(60, OverlayMode::EXACT)));
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::CHORD_TONE),
	            static_cast<int>(state.classifyNote(67, OverlayMode::EXACT)));
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::NONE), static_cast<int>(state.classifyNote(55, OverlayMode::EXACT)));
}

TEST(OverlayTests, ChordStateIgnoresOutOfRangeNotes) {
	OverlayChordState state{};
	state.addNote(-5);
	state.addNote(128);
	CHECK_FALSE(state.hasAny());
	CHECK_EQUAL(static_cast<int>(OverlayNoteKind::NONE),
	            static_cast<int>(state.classifyNote(60, OverlayMode::OCTAVES)));
}

TEST(OverlayTests, NoteIntervalCoversPosNormalAndWrapped) {
	// Loop of 16 ticks: normal note [4, 8)
	CHECK_FALSE(noteIntervalCoversPos(4, 4, 3, 16));
	CHECK_TRUE(noteIntervalCoversPos(4, 4, 4, 16));
	CHECK_TRUE(noteIntervalCoversPos(4, 4, 7, 16));
	CHECK_FALSE(noteIntervalCoversPos(4, 4, 8, 16));

	// Wrapped note starting at 14 with length 6 -> covers [14, 16) and [0, 4)
	CHECK_TRUE(noteIntervalCoversPos(14, 6, 14, 16));
	CHECK_TRUE(noteIntervalCoversPos(14, 6, 15, 16));
	CHECK_TRUE(noteIntervalCoversPos(14, 6, 0, 16));
	CHECK_TRUE(noteIntervalCoversPos(14, 6, 3, 16));
	CHECK_FALSE(noteIntervalCoversPos(14, 6, 4, 16));
	CHECK_FALSE(noteIntervalCoversPos(14, 6, 13, 16));

	// Invalid inputs
	CHECK_FALSE(noteIntervalCoversPos(0, 0, 0, 16));
	CHECK_FALSE(noteIntervalCoversPos(0, 4, 0, 0));
	CHECK_FALSE(noteIntervalCoversPos(0, 4, -1, 16));
	CHECK_FALSE(noteIntervalCoversPos(0, 4, 16, 16));
}
