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

#pragma once

#include "gui/combos/input.h"

/// Button tests that aren't actions (gui/combos/input.h: Route): passing a press on, a held button that stops an
/// action, what's shown while a button is held. Everything a view does on a button that isn't here is a gesture in
/// gesture_list.h, so command search lists it. Keep this list short: a route that makes something happen is a gesture
/// that command search is missing.
// clang-format off
namespace deluge::gui::combos::route {

namespace rbtn = deluge::hid::button;

// Modifiers, for held(): a held button that stops an action or picks its variant
inline constexpr Route Shift{rbtn::SHIFT};               // Counts sticky shift
inline constexpr Route Learn{rbtn::LEARN};
inline constexpr Route TypeSynth{rbtn::SYNTH};           // SAVE / LOAD + a type button are their own combos
inline constexpr Route TypeKit{rbtn::KIT};
inline constexpr Route TypeMidi{rbtn::MIDI};
inline constexpr Route TypeCv{rbtn::CV};
inline constexpr Route TypeKeyboard{rbtn::KEYBOARD};     // Performance view's SAVE / LOAD + KEYBOARD
inline constexpr Route FmModifier{rbtn::MOD7};           // MOD 8 + SYNTH makes an FM synth (NewFmSynth); stops Shift + SYNTH
inline constexpr Route SongButtonHeld{rbtn::SESSION_VIEW}; // Clip view: the macro sidebar shows once SONG is held long
inline constexpr Route SilentWithY{rbtn::Y_ENC};          // Clip view: an audition with ^v pushed doesn't sound
inline constexpr Route RenameMidiCc{rbtn::SHIFT};        // Automation, MIDI clip: Shift + the NAME pad renames the CC
inline constexpr Route FastParamSelectShift{.button = rbtn::SHIFT, .physical = true}; // Automation: Shift + select turns 5x
inline constexpr Route DxColumnMenu{rbtn::SHIFT};          // Keyboard DX column: Shift + pad opens the operator's menu
inline constexpr Route MacroOpensClip{rbtn::AFFECT_ENTIRE}; // A clip-launch session macro opens the clip instead
inline constexpr Route SelectPushed{rbtn::SELECT_ENC};   // Gold knob + turn select: CC number; also pushed: move
inline constexpr Route YPushed{rbtn::Y_ENC};
inline constexpr Route XPushed{rbtn::X_ENC};             // Arranger: no auto-scroll back while <> is pushed
inline constexpr Route RecordArmingPending{rbtn::RECORD};  // Record held before its arming mode started: arm the pad
inline constexpr Route TrackTypePreset{rbtn::LOAD};      // Arranger: audition + LOAD + kit / MIDI / CV, like TrackPreset
inline constexpr Route ClipTypePreset{rbtn::LOAD};       // Song view: clip + LOAD + kit / MIDI / CV, like ClipPreset
inline constexpr Route NoNewClipWhileRecord{rbtn::RECORD}; // Song view: an empty pad with Record held makes no clip
inline constexpr Route ShiftMarker{rbtn::SHIFT};          // Arranger: Shift held lights the column where <> adds / removes time
inline constexpr Route BackUndoesWithShift{rbtn::SHIFT};  // Arranger: Back with Shift or <> pushed undoes, never deselects
inline constexpr Route BackUndoesWithX{rbtn::X_ENC};
inline constexpr Route ShiftContentsWithClip{rbtn::CLIP_VIEW}; // Push <> + CLIP + turn <>: shift contents, like push ^v

// Presses that aren't actions of their own
inline constexpr Route LearnPlayButton{rbtn::PLAY};      // In MIDI learn: learning PLAY's MIDI command
inline constexpr Route LearnRecordButton{rbtn::RECORD};  // In MIDI learn: learning RECORD's MIDI command
inline constexpr Route ShiftSelect{rbtn::SELECT_ENC, rbtn::SHIFT}; // Shift + select (settings menu): its release, ends pad selection
inline constexpr Route MarkerStaysPlay{rbtn::PLAY};       // Audio clip view: these keep the end marker up
inline constexpr Route MarkerStaysRecord{rbtn::RECORD};
inline constexpr Route MarkerStaysShift{rbtn::SHIFT};
inline constexpr Route MarkerStaysX{rbtn::X_ENC};
inline constexpr Route CancelStemExport{rbtn::BACK};      // The only button while stems export
inline constexpr Route TrackTypeKit{rbtn::KIT};           // Arranger: audition + type button, like TrackType (synth)
inline constexpr Route TrackTypeMidi{rbtn::MIDI};
inline constexpr Route TrackTypeCv{rbtn::CV};
inline constexpr Route ClipTypeKit{rbtn::KIT};            // Song view: clip + type button, like ClipType (synth)
inline constexpr Route ClipTypeMidi{rbtn::MIDI};
inline constexpr Route ClipTypeCv{rbtn::CV};
inline constexpr Route CreateSynthClip{rbtn::SYNTH};      // Song view, making a clip: the button picks its type
inline constexpr Route CreateMidiClip{rbtn::MIDI};
inline constexpr Route CreateKitClip{rbtn::KIT};
inline constexpr Route CreateCvClip{rbtn::CV};
inline constexpr Route CreateAudioClip{rbtn::SELECT_ENC};
inline constexpr Route CancelClipCreation{rbtn::BACK};
inline constexpr Route CancelUniqueSlice{rbtn::BACK};      // Arranger: Back cancels a pending Shift-unique slice anchor
inline constexpr Route EditUniqueSlice{rbtn::CLIP_VIEW};   // Arranger: CLIP slices a pending anchor unique and opens it
inline constexpr Route ShowScaleButton{rbtn::Y_ENC};      // Song / arranger: push ^v shows the scale
inline constexpr Route SelectionUndoStep{rbtn::BACK};     // Clip view: undo closes the note selection's step
inline constexpr Route RecordWithSaveHeld{rbtn::RECORD};  // Clip view, SAVE held: RECORD only exports (kits)
inline constexpr Route CancelNewKitRow{rbtn::BACK};       // Clip view, adding a kit row: cancel it
inline constexpr Route BrowseRowSampleKit{rbtn::KIT};     // Clip view, adding / auditioning a kit row: like LOAD
inline constexpr Route QuantizeHint{rbtn::TEMPO_ENC};     // Clip view, auditioning: pushing tempo says how to quantize
// Note editor and note row editor (the sound editor hands them presses)
inline constexpr Route EditorMenuSynth{rbtn::SYNTH};      // To the horizontal menu
inline constexpr Route EditorMenuKit{rbtn::KIT};
inline constexpr Route EditorMenuMidi{rbtn::MIDI};
inline constexpr Route EditorMenuCv{rbtn::CV};
inline constexpr Route EditorMenuCross{rbtn::CROSS_SCREEN_EDIT}; // Pages of the note editor
inline constexpr Route EditorMenuScale{rbtn::SCALE_MODE};
inline constexpr Route EditorViewX{rbtn::X_ENC};          // To the clip view: zoom
inline constexpr Route EditorViewSync{rbtn::SYNC_SCALING}; // To the clip view: fill
inline constexpr Route EditorPassPlay{rbtn::PLAY};        // To everything else
inline constexpr Route EditorPassShift{rbtn::SHIFT};
inline constexpr Route EditorPassKnob{rbtn::MOD_ENCODER_0}; // Either gold knob
inline constexpr Route NoClipHereScale{rbtn::SCALE_MODE}; // Automation over the arranger or an audio clip: nothing
inline constexpr Route NoClipHereKit{rbtn::KIT};
inline constexpr Route NoClipHereSynth{rbtn::SYNTH};
inline constexpr Route NoClipHereMidi{rbtn::MIDI};
inline constexpr Route NoClipHereCv{rbtn::CV};
inline constexpr Route NoClipHereKeyboard{rbtn::KEYBOARD};
inline constexpr Route AutomationYButton{rbtn::Y_ENC};    // Automation, note editor: pushing ^v shows repeats / events
inline constexpr Route AutomationPlayRelease{rbtn::PLAY}; // Automation, 7-segment: redraw when playback stops
inline constexpr Route KeyboardXPushed{rbtn::X_ENC};        // Keyboard view: layouts read whether <> is pushed
inline constexpr Route KeyboardPressedHere{rbtn::KEYBOARD}; // Performance view: a new press isn't the peek from song view
inline constexpr Route PerformanceSongButton{rbtn::SESSION_VIEW}; // Performance view: SONG only ends arrangement recording
inline constexpr Route PerformanceXPushed{rbtn::X_ENC};    // Performance view: <> held, for Reset FX values
inline constexpr Route PerformancePlayAfter{rbtn::PLAY};   // Performance view, after the usual handling: stutter stops
inline constexpr Route PerformanceUndoAfter{rbtn::BACK};   // Performance view, after undo: redraw
inline constexpr Route ZoomButtonWhenNotZoomable{rbtn::X_ENC}; // Pushing <> where the clip can't zoom: nothing
inline constexpr Route ShiftSynth{rbtn::SYNTH, rbtn::SHIFT}; // Shift + a type button: keeps the shortcut overview up
inline constexpr Route ShiftKit{rbtn::KIT, rbtn::SHIFT};
inline constexpr Route ShiftMidi{rbtn::MIDI, rbtn::SHIFT};
inline constexpr Route ShiftCv{rbtn::CV, rbtn::SHIFT};

} // namespace deluge::gui::combos::route
// clang-format on
