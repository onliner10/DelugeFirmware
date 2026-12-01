#include "model/consequence/consequence_section_reorder.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include <array>
#include <cstdlib>
#include <iostream>

Session session{};

namespace {
void check(bool passed) {
	if (!passed) {
		std::cerr << "Section reorder regression failed\n";
		std::exit(1);
	}
}

uint8_t moved(uint8_t value, uint8_t first, uint8_t second) {
	if (value == first) {
		return second;
	}
	if (first < second && value > first && value <= second) {
		return static_cast<uint8_t>(value - 1);
	}
	if (first > second && value >= second && value < first) {
		return static_cast<uint8_t>(value + 1);
	}
	return value;
}

void roundTrip(uint8_t first, uint8_t second, uint8_t armed) {
	Song song{};
	std::array<Clip, 50> clips{};
	for (auto sec : SectionId::all()) {
		size_t index = sec.index();
		song.sections[sec] = {.repeats = static_cast<int16_t>(static_cast<int>(index) - 1),
		                      .midi_command = static_cast<int32_t>(100 + index),
		                      .colour = static_cast<uint8_t>(23 - index)};
		clips.at(index * 2).section = sec.raw();
		clips.at((index * 2) + 1).section = sec.raw();
		song.sessionClips.clips.push_back(&clips.at(index * 2));
		song.sessionClips.clips.push_back(&clips.at((index * 2) + 1));
	}
	clips.at(48).section = 254;
	clips.at(49).section = 255;
	song.sessionClips.clips.push_back(&clips.at(48));
	song.sessionClips.clips.push_back(&clips.at(49));
	Output dummyOutput{};
	auto firstSec = *SectionId::tryFrom(first);
	auto secondSec = *SectionId::tryFrom(second);
	song.sessionMacros[SessionMacroId::literal<0>()] = SessionMacro::sectionLaunch(firstSec);
	song.sessionMacros[SessionMacroId::literal<1>()] = SessionMacro::sectionLaunch(secondSec);
	song.sessionMacros[SessionMacroId::literal<2>()] = SessionMacro::clipLaunch(clips.at(0));
	song.sessionMacros[SessionMacroId::literal<3>()] = SessionMacro::outputCycle(dummyOutput);
	song.sessionMacros[SessionMacroId::literal<4>()] = SessionMacro::none();
	song.sessionMacros[SessionMacroId::literal<5>()] = SessionMacro::none();
	song.sessionMacros[SessionMacroId::literal<6>()] = SessionMacro::none();
	song.sessionMacros[SessionMacroId::literal<7>()] = SessionMacro::sectionLaunch(firstSec);
	const auto original_sections = song.sections;
	const auto original_macros = song.sessionMacros;
	const auto original_clips = clips;
	session.lastSectionArmed = armed;
	ModelStack stack{.song = &song};
	ConsequenceSectionReorder change(first, second);
	ConsequenceSectionReorder::moveSection(song, first, second);
	for (auto sec : SectionId::all()) {
		auto movedSec = SectionId::tryFrom(moved(sec.raw(), first, second));
		check(movedSec.has_value() && song.sections[*movedSec] == original_sections[sec]);
	}
	for (size_t index = 0; index < clips.size(); ++index) {
		const auto before = original_clips.at(index).section;
		check(clips.at(index).section == moved(before, first, second));
	}
	check(song.sessionMacros[SessionMacroId::literal<0>()].section() == secondSec);
	check(song.sessionMacros[SessionMacroId::literal<1>()].section()
	      == SectionId::tryFrom(moved(second, first, second)));
	check(song.sessionMacros[SessionMacroId::literal<7>()].section() == secondSec);
	for (auto macroId : SessionMacroId::all()) {
		if (macroId.index() >= 2 && macroId.index() < 7) {
			check(song.sessionMacros[macroId] == original_macros[macroId]);
		}
	}
	check(session.lastSectionArmed == moved(armed, first, second));
	const auto moved_sections = song.sections;
	const auto moved_macros = song.sessionMacros;
	const auto moved_clips = clips;
	const auto moved_armed = session.lastSectionArmed;
	for (int cycle = 0; cycle < 3; ++cycle) {
		check(change.revert(BEFORE, &stack) == Error::NONE);
		check(song.sections == original_sections && song.sessionMacros == original_macros);
		check(session.lastSectionArmed == armed);
		for (size_t index = 0; index < clips.size(); ++index) {
			check(clips.at(index).section == original_clips.at(index).section);
		}
		check(change.revert(AFTER, &stack) == Error::NONE);
		check(song.sections == moved_sections && song.sessionMacros == moved_macros);
		check(session.lastSectionArmed == moved_armed);
		for (size_t index = 0; index < clips.size(); ++index) {
			check(clips.at(index).section == moved_clips.at(index).section);
		}
	}
}

void successiveMoves() {
	Song song{};
	for (auto sec : SectionId::all()) {
		song.sections[sec].colour = sec.raw();
	}
	const auto original = song.sections;
	ModelStack stack{.song = &song};
	ConsequenceSectionReorder first(0, 1);
	ConsequenceSectionReorder second(1, 2);
	ConsequenceSectionReorder::swapSections(song, 0, 1);
	ConsequenceSectionReorder::swapSections(song, 1, 2);
	const auto moved = song.sections;
	check(second.revert(BEFORE, &stack) == Error::NONE);
	check(first.revert(BEFORE, &stack) == Error::NONE);
	check(song.sections == original);
	check(first.revert(AFTER, &stack) == Error::NONE);
	check(second.revert(AFTER, &stack) == Error::NONE);
	check(song.sections == moved);
}
void reversedPreview() {
	Song song{};
	for (auto sec : SectionId::all()) {
		song.sections[sec].colour = sec.raw();
	}
	const auto original = song.sections;
	// Preview 3 -> 7 -> 1 -> 5, then confirm just the final placement.
	ConsequenceSectionReorder::moveSection(song, 3, 7);
	ConsequenceSectionReorder::moveSection(song, 7, 1);
	ConsequenceSectionReorder::moveSection(song, 1, 5);
	const auto final_placement = song.sections;
	ModelStack stack{.song = &song};
	ConsequenceSectionReorder confirmed(3, 5);
	check(confirmed.revert(BEFORE, &stack) == Error::NONE);
	check(song.sections == original);
	check(confirmed.revert(AFTER, &stack) == Error::NONE);
	check(song.sections == final_placement);
	// Cancelling a preview, or returning to its start, restores all rows.
	ConsequenceSectionReorder::moveSection(song, 5, 3);
	check(song.sections == original);
	ConsequenceSectionReorder no_move(3, 3);
	check(no_move.revert(BEFORE, &stack) == Error::NONE);
	check(no_move.revert(AFTER, &stack) == Error::NONE);
	check(song.sections == original);
}
void refocusViewport() {
	for (uint8_t first = 0; first < kMaxNumSections; ++first) {
		for (uint8_t second = 0; second < kMaxNumSections; ++second) {
			Song song{};
			ModelStack stack{.song = &song};
			ConsequenceSectionReorder change(first, second);
			for (int32_t scroll = -kDisplayHeight; scroll <= kMaxNumSections; ++scroll) {
				for (auto time : {BEFORE, AFTER}) {
					song.songGridScrollY = scroll; // Scroll away independently before undo and redo.
					check(change.revert(time, &stack) == Error::NONE);
					int32_t destination = time == BEFORE ? first : second;
					check(song.songGridScrollY >= 0);
					check(song.songGridScrollY <= kMaxNumSections - kDisplayHeight);
					check(destination >= song.songGridScrollY);
					check(destination < song.songGridScrollY + kDisplayHeight);
					if (scroll >= 0 && scroll <= kMaxNumSections - kDisplayHeight && destination >= scroll
					    && destination < scroll + kDisplayHeight) {
						check(song.songGridScrollY == scroll);
					}
				}
			}
		}
	}
}
} // namespace

int main() try {
	for (uint8_t first = 0; first < 24; ++first) {
		for (uint8_t second = 0; second < 24; ++second) {
			if (first == second) {
				continue;
			}
			for (uint8_t armed = 0; armed < 24; ++armed) {
				roundTrip(first, second, armed);
			}
			roundTrip(first, second, 254);
			roundTrip(first, second, 255);
		}
	}
	successiveMoves();
	reversedPreview();
	refocusViewport();
	std::cout << "Passed 14352 confirmed-placement scenarios, repeated undo/redo and successive moves\n";
} catch (...) {
	std::cerr << "Unexpected exception during section reorder test\n";
	return 1;
}
