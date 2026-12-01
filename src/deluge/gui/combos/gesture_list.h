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

#include "definitions.h"
#include "gui/combos/input.h"

/// Every gesture command search can show, one namespace per view (gui/combos/tables.h lists them per view).
/// The code that handles one calls used() with it, e.g. used(gesture::instrumentClip::TransposeClip).
// clang-format off
namespace deluge::gui::combos::gesture {

namespace gbtn = deluge::hid::button;

// Where a gesture makes sense (gesture_list.cpp)
bool applies_kit();
bool applies_notkit();
bool applies_synth();
bool applies_midi();
bool applies_notsynth();
bool applies_notmidi();
bool applies_notcv();
bool applies_instrument();
bool applies_audio();
bool applies_dx7();
bool applies_quantize();
bool applies_randomizer();
bool applies_kitrandom();
bool applies_sticky();
bool applies_overlay();
bool applies_emudisplay();
bool applies_finetempo();
bool applies_trimstart();
bool applies_loopads();
bool applies_rows();
bool applies_grid();
bool applies_isolayout();
bool applies_chordkb();
bool applies_chordlib();
bool applies_drumkb();
bool applies_columns();
bool applies_restartx();
bool applies_restartcross();
bool applies_fromscreenx();
bool applies_fromstartx();
bool applies_fromscreencross();
bool applies_selection();
bool applies_noselection();
bool applies_fromstartcross();
bool applies_timeselection();
bool applies_notimeselection();

namespace global { // Mostly handled in hid/buttons.cpp
extern ButtonGesture const Play;
extern ButtonGesture const RestartPlay;
extern ButtonGesture const RestartPlayCross;
extern ButtonGesture const PlayFromScreen;
extern ButtonGesture const PlayFromScreenCross;
extern ButtonGesture const PlayFromStart;
extern ButtonGesture const PlayFromStartCross;
extern ButtonGesture const PlayRecordOutput;
extern ButtonGesture const RecordOutput;
extern ButtonGesture const Record;
extern ButtonGesture const ClearTempoAutomation;
extern ButtonGesture const ShowSwing;
extern ButtonGesture const ShowTempo;
extern TurnGesture const SwingInterval;
extern TurnGesture const NudgeSync;
extern TurnGesture const SwingAmount;
extern TurnGesture const ClockOutScale;
extern TurnGesture const Tempo;
extern TurnGesture const FineTempo;
extern TurnGesture const PadBrightness;
extern TurnGesture const PadRefresh;
extern TurnGesture const ThresholdRecording;
extern ButtonGesture const SaveSkipback;
extern ButtonGesture const SwapDisplay;
extern ButtonGesture const ExitMenus;
extern ButtonGesture const StickyShift;
} // namespace global

namespace view { // Mostly handled in gui/views/view.cpp
extern ButtonGesture const TapTempo;
extern ButtonGesture const MidiLearn;
extern ButtonGesture const SaveSong;
extern ButtonGesture const LoadSong;
extern ButtonGesture const SyncScaling;
extern ButtonGesture const Undo;
extern TurnGesture const KnobParam;
extern TurnGesture const ParamLockNotes;
extern ButtonGesture const KnobButton;
extern PadGesture const LaunchNow;
extern PadGesture const SoloClip;
extern PadGesture const ArmClip;
} // namespace view

namespace timeline { // Mostly handled in gui/views/timeline_view.cpp
extern ButtonGesture const ShowZoom;
extern ButtonGesture const Triplets;
extern TurnGesture const Zoom;
extern TurnGesture const Scroll;
} // namespace timeline

namespace clip { // Mostly handled in gui/views/clip_view.cpp
extern TurnGesture const ClipLength;
extern TurnGesture const ShiftContents;
extern ButtonGesture const ShortcutOverview;
} // namespace clip

namespace instrumentClip { // Mostly handled in gui/views/instrument_clip_view.cpp
extern ButtonGesture const SongView;
extern ButtonGesture const SessionMacros;
extern PadGesture const RunMacro;
extern ButtonGesture const AutomationView;
extern ButtonGesture const KeyboardView;
extern ButtonGesture const CrossScreen;
extern ButtonGesture const RecordToRow;
extern ButtonGesture const BrowseRowSample;
extern ButtonGesture const BrowseOscSample;
extern ButtonGesture const ToKit;
extern ButtonGesture const ToSynth;
extern ButtonGesture const ToMidi;
extern ButtonGesture const ToCv;
extern ButtonGesture const NewFmSynth;
extern ButtonGesture const SynthRow;
extern ButtonGesture const MidiRow;
extern ButtonGesture const GateRow;
extern ButtonGesture const SaveRow;
extern ButtonGesture const DeleteRow;
extern ButtonGesture const MoveKitRowHere;
extern ButtonGesture const NoteEditor;
extern ButtonGesture const RowEditor;
extern ButtonGesture const ScaleMode;
extern ButtonGesture const ShowScale;
extern ButtonGesture const RootNote;
extern PadGesture const RandomizeDrum;
extern PadGesture const RandomizeAllDrums;
extern PadGesture const RandomizeHeldDrums;
extern PadGesture const VelocityEditor;
extern TurnGesture const DragKitRow;
extern PadGesture const MuteRow;
extern PadGesture const SilentAudition;
extern PadGesture const ResampleRow;
extern PadGesture const AddKitRow;
extern PadGesture const NoteLength;
extern TurnGesture const RowPitch;
extern TurnGesture const RowProbability;
extern TurnGesture const NoteProbability;
extern TurnGesture const BrowsePresets;
extern TurnGesture const KnobMidiCc;
extern TurnGesture const MoveCcAutomation;
extern TurnGesture const TransposeScreen;
extern TurnGesture const TransposeInOctave;
extern TurnGesture const Euclidean;
extern TurnGesture const NoteRepeat;
extern TurnGesture const TransposeOctave;
extern TurnGesture const TransposeClip;
extern TurnGesture const NudgeSemitone;
extern TurnGesture const ClipColour;
extern TurnGesture const RowColour;
extern TurnGesture const MoveNotes;
extern TurnGesture const NoteVelocity;
extern TurnGesture const NudgeNotes;
extern TurnGesture const RowLength;
extern TurnGesture const RotateRow;
extern TurnGesture const Quantize;
extern TurnGesture const DrumParam;
extern ButtonGesture const ClearClip;
extern ButtonGesture const SoundMenu;
extern ButtonGesture const AffectEntire;
extern PadGesture const SelectNotes;
extern PadGesture const SelectRows;
extern TurnGesture const MoveSelection;
extern TurnGesture const DuplicateSelection;
extern TurnGesture const TransposeSelection;
extern TurnGesture const SelectionSemitone;
extern TurnGesture const SelectionOctave;
extern TurnGesture const SelectionVelocity;
extern ButtonGesture const DeleteSelection;
extern ButtonGesture const EndSelection;
} // namespace instrumentClip

namespace automation { // Mostly handled in gui/views/automation_view.cpp
extern ButtonGesture const Overview;
extern ButtonGesture const SongView;
extern ButtonGesture const KeyboardView;
extern ButtonGesture const ClipView;
extern ButtonGesture const LoopView;
extern ButtonGesture const CopyAutomation;
extern ButtonGesture const PasteAutomation;
extern ButtonGesture const DoubleClip;
extern ButtonGesture const ClearAutomation;
extern ButtonGesture const SoundMenu;
extern ButtonGesture const FoldVelocity;
extern PadGesture const Interpolation;
extern PadGesture const PadSelection;
extern PadGesture const VelocityEditor;
extern PadGesture const PickParam;
extern PadGesture const SilentAudition;
extern TurnGesture const ShiftAutomation;
extern TurnGesture const RowLength;
extern TurnGesture const NoteVelocity;
extern TurnGesture const TransposeOctave;
extern TurnGesture const ClipColour;
extern TurnGesture const StepValue;
extern TurnGesture const ParamValue;
extern ButtonGesture const CopyKnobAutomation;
extern ButtonGesture const PasteKnobAutomation;
extern ButtonGesture const DeleteKnobAutomation;
extern TurnGesture const FastParamSelect;
extern TurnGesture const SelectParam;
} // namespace automation

namespace keyboard { // Mostly handled in gui/ui/keyboard/keyboard_screen.cpp
extern ButtonGesture const SelectScale;
extern ButtonGesture const ScaleMode;
extern ButtonGesture const RootNote;
extern ButtonGesture const CycleScales;
extern TurnGesture const RootNoteTurn;
extern ButtonGesture const BackToClip;
extern TurnGesture const Layout;
extern ButtonGesture const SongView;
extern ButtonGesture const ToggleOverlay;
extern ButtonGesture const ReturnTarget;
extern ButtonGesture const ToKit;
extern ButtonGesture const ToSynth;
extern ButtonGesture const ToMidi;
extern ButtonGesture const ToCv;
extern ButtonGesture const NewSynth;
extern ButtonGesture const NewKit;
extern ButtonGesture const BrowseDrumSample;
extern PadGesture const Resample;
extern TurnGesture const Colours;
extern TurnGesture const RowInterval;
extern TurnGesture const ChordMode;
extern TurnGesture const DrumZoom;
extern TurnGesture const DrumZoomX;
extern TurnGesture const ChordVoicing;
extern TurnGesture const ColumnFunction;
extern TurnGesture const ColumnSetting;
extern PadGesture const ChordMemory;
} // namespace keyboard

namespace audioClip { // Mostly handled in gui/views/audio_clip_view.cpp
extern ButtonGesture const SongView;
extern PadGesture const RunMacro;
extern ButtonGesture const AutomationView;
extern ButtonGesture const LengthToSample;
extern ButtonGesture const SoundMenu;
extern ButtonGesture const ClearClip;
extern PadGesture const GrabTempo;
extern PadGesture const EndPoint;
extern PadGesture const TrimStart;
extern TurnGesture const MoveToTrack;
extern TurnGesture const OutputMode;
extern TurnGesture const LengthNoStretch;
extern TurnGesture const ClipColour;
} // namespace audioClip

namespace session { // Mostly handled in gui/views/session_view.cpp
extern ButtonGesture const EnterClip;
extern ButtonGesture const RecordArrangement;
extern ButtonGesture const ClipToArranger;
extern ButtonGesture const ArrangerView;
extern ButtonGesture const AffectEntire;
extern ButtonGesture const RecordArming;
extern ButtonGesture const ExportStems;
extern ButtonGesture const DeleteClip;
extern ButtonGesture const SectionRepeats;
extern ButtonGesture const ClipSettings;
extern ButtonGesture const ClipSettingsRow;
extern ButtonGesture const ClipToAudio;
extern ButtonGesture const SongFx;
extern ButtonGesture const ClipType;
extern ButtonGesture const ClipPreset;
extern ButtonGesture const PerformanceView;
extern ButtonGesture const ShowScale;
extern PadGesture const Overdub;
extern PadGesture const GrabTempo;
extern PadGesture const NewClip;
extern PadGesture const CloneClip;
extern PadGesture const LaunchSectionNow;
extern PadGesture const ArmSection;
extern PadGesture const ChangeSection;
extern TurnGesture const SectionRepeatsTurn;
extern TurnGesture const ClipPresetTurn;
extern TurnGesture const Layout;
extern TurnGesture const ArmNextSection;
extern TurnGesture const TransposeSong;
extern TurnGesture const MoveSection;
extern TurnGesture const ClipColour;
extern TurnGesture const TrackColour;
extern TurnGesture const DragClip;
extern TurnGesture const InsertEmptyPad;
extern TurnGesture const ReorderTrack;
extern PadGesture const SoloClip;
extern PadGesture const LaunchClipNow;
extern PadGesture const ArmClipGrid;
} // namespace session

namespace arranger { // Mostly handled in gui/views/arranger_view.cpp
extern ButtonGesture const SongView;
extern ButtonGesture const ClipToSession;
extern ButtonGesture const ArrangerAutomation;
extern ButtonGesture const AffectEntire;
extern ButtonGesture const FollowPlayhead;
extern ButtonGesture const ExportMixdown;
extern ButtonGesture const RecordArming;
extern ButtonGesture const DeleteTrack;
extern ButtonGesture const TrackToAudio;
extern ButtonGesture const SongFx;
extern ButtonGesture const TrackType;
extern ButtonGesture const TrackPreset;
extern ButtonGesture const ClearArrangement;
extern ButtonGesture const PerformanceView;
extern PadGesture const RenameTrack;
extern PadGesture const SoloTrack;
extern PadGesture const MuteTrack;
extern PadGesture const MakeUnique;
extern PadGesture const MakeSection;
extern PadGesture const InstanceLength;
extern PadGesture const CopyInstance;
extern TurnGesture const InstanceClip;
extern TurnGesture const DragInstance;
extern TurnGesture const TrackPresetTurn;
extern TurnGesture const InsertTime;
extern TurnGesture const TransposeSong;
extern TurnGesture const MoveTrack;
extern ButtonGesture const PlayFromPad;
extern ButtonGesture const SwitchToArrangement;
extern PadGesture const SelectTime;
extern ButtonGesture const CutTime;
extern TurnGesture const SelectionTime;
extern ButtonGesture const ClearTime;
extern ButtonGesture const EndTimeSelection;
extern PadGesture const MoveTime;
extern PadGesture const CopyTime;
extern ButtonGesture const LoopTime;
extern PadGesture const OpenClipInLoop;
extern TurnGesture const SelectPart;
extern ButtonGesture const NamePart;
extern ButtonGesture const SwitchVersion;
extern ButtonGesture const DeleteVersion;
extern ButtonGesture const SelectionActions;
extern ButtonGesture const DeselectTime;
extern ButtonGesture const OpenHeldClip;
extern ButtonGesture const EditPadAlone;
extern ButtonGesture const InstanceActions;
} // namespace arranger

namespace performance { // Handled in gui/views/performance_view.cpp
extern ButtonGesture const EnterClip;
extern ButtonGesture const RecordArrangement;
extern ButtonGesture const ResetFx;
extern ButtonGesture const LeaveEditing;
extern ButtonGesture const SaveLayout;
extern ButtonGesture const LoadLayout;
extern ButtonGesture const FxMenu;
extern ButtonGesture const EditingMode;
extern ButtonGesture const Leave;
extern ButtonGesture const ShowScale;
extern PadGesture const FxParamMenu;
} // namespace performance

} // namespace deluge::gui::combos::gesture
// clang-format on
