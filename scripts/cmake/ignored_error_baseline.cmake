# Source files that already ignored a returned Error when Error became [[nodiscard]] (2026-11-28).
# In them an ignored Error stays a warning; everywhere else it fails the build (-Werror=unused-result).
#
# Only ever remove lines: once a file no longer ignores any Error, delete it here so the build guards it.
# Never add a file to silence a new error. Handle the Error, or write (void)call() where ignoring it is right.
set(DELUGE_IGNORED_ERROR_BASELINE
    deluge.cpp
    gui/menu_item/dx/cartridge.cpp
    gui/ui/browser/browser.cpp
    gui/ui/browser/dx_browser.cpp
    gui/ui/browser/sample_browser.cpp
    gui/ui/load/load_instrument_preset_ui.cpp
    gui/ui/load/load_midi_device_definition_ui.cpp
    gui/ui/load/load_pattern_ui.cpp
    gui/ui/load/load_song_ui.cpp
    gui/ui/qwerty_ui.cpp
    gui/ui/rename/rename_clip_ui.cpp
    gui/ui/rename/rename_ui.cpp
    gui/ui/save/save_instrument_preset_ui.cpp
    gui/ui/save/save_kit_row_ui.cpp
    gui/ui/save/save_midi_device_definition_ui.cpp
    gui/ui/save/save_pattern_ui.cpp
    gui/views/arranger_view.cpp
    gui/views/automation/editor_layout/note/velocity_fold.cpp
    gui/views/instrument_clip_view.cpp
    gui/views/session_view.cpp
    hid/display/oled.cpp
    io/midi/midi_device_manager.cpp
    memory/memory_region.cpp
    model/action/action.cpp
    model/clip/audio_clip.cpp
    model/clip/clip.cpp
    model/clip/instrument_clip.cpp
    model/consequence/consequence_clip_existence.cpp
    model/drum/drum.cpp
    model/drum/drum_name.cpp
    model/instrument/kit.cpp
    model/instrument/midi_instrument.cpp
    model/note/note_row.cpp
    model/output.cpp
    model/sample/sample_cluster.cpp
    model/settings/runtime_feature_settings.cpp
    model/song/song.cpp
    model/voice/voice_sample.cpp
    playback/mode/arrangement.cpp
    processing/engines/audio_engine.cpp
    processing/sound/sound_drum.cpp
    processing/sound/sound_instrument.cpp
    processing/source.cpp
    storage/audio/audio_file_manager.cpp
    storage/smsysex.cpp
)
list(TRANSFORM DELUGE_IGNORED_ERROR_BASELINE PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/) # included from src/deluge/CMakeLists.txt
set_property(SOURCE ${DELUGE_IGNORED_ERROR_BASELINE} TARGET_DIRECTORY deluge
    APPEND PROPERTY COMPILE_OPTIONS -Wno-error=unused-result)
