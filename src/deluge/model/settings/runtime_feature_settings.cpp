/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "runtime_feature_settings.h"
#include "gui/l10n/l10n.h"
#include "hid/display/display.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include <algorithm>
#include <cstring>
#include <string_view>

#define SETTINGS_FOLDER "SETTINGS"
#define RUNTIME_FEATURE_SETTINGS_FILE "SETTINGS/CommunityFeatures.XML"
#define TAG_RUNTIME_FEATURE_SETTINGS "runtimeFeatureSettings"
#define TAG_RUNTIME_FEATURE_SETTING "setting"
#define TAG_RUNTIME_FEATURE_SETTING_ATTR_NAME "name"
#define TAG_RUNTIME_FEATURE_SETTING_ATTR_VALUE "value"

/// Unknown Settings container
struct UnknownSetting {
	std::string name;
	uint32_t value;
};

RuntimeFeatureSettings runtimeFeatureSettings{};

RuntimeFeatureSettings::RuntimeFeatureSettings() : unknownSettings(sizeof(UnknownSetting)) {
}

static void SetupOnOffSetting(RuntimeFeatureSetting& setting, deluge::l10n::String displayName,
                              std::string_view xmlName, RuntimeFeatureStateToggle def) {
	setting.displayName = displayName;
	setting.xmlName = xmlName;
	setting.value = static_cast<uint32_t>(def);

	setting.options = {
	    {
	        .displayName = "Off",
	        .value = RuntimeFeatureStateToggle::Off,
	    },
	    {
	        .displayName = "On",
	        .value = RuntimeFeatureStateToggle::On,
	    },
	};
}

static void SetupSyncScalingActionSetting(RuntimeFeatureSetting& setting, deluge::l10n::String displayName,
                                          std::string_view xmlName, RuntimeFeatureStateSyncScalingAction def) {
	setting.displayName = displayName;
	setting.xmlName = xmlName;
	setting.value = static_cast<uint32_t>(def);

	setting.options = {
	    {
	        .displayName = display->haveOLED() ? "Sync Scaling" : "SCAL",
	        .value = RuntimeFeatureStateSyncScalingAction::SyncScaling,
	    },
	    {
	        .displayName = display->haveOLED() ? "Fill mode" : "FILL",
	        .value = RuntimeFeatureStateSyncScalingAction::Fill,
	    },
	};
}

static void SetupEmulatedDisplaySetting(RuntimeFeatureSetting& setting, deluge::l10n::String displayName,
                                        std::string_view xmlName, RuntimeFeatureStateEmulatedDisplay def) {
	setting.displayName = displayName;
	setting.xmlName = xmlName;
	setting.value = static_cast<uint32_t>(def);

	// what is displayed depends on the physical display type more the active mode
	bool have_oled = deluge::hid::display::have_oled_screen;
	setting.options = {
	    {
	        .displayName = have_oled ? "OLED" : "7SEG",
	        .value = RuntimeFeatureStateEmulatedDisplay::Hardware,
	    },
	    {
	        .displayName = display->haveOLED() ? "Toggle" : "TOGL",
	        .value = RuntimeFeatureStateEmulatedDisplay::Toggle,
	    },
	    {
	        .displayName = have_oled ? "7SEG" : "OLED",
	        .value = RuntimeFeatureStateEmulatedDisplay::OnBoot,
	    },
	};
}

void RuntimeFeatureSettings::init() {
	using enum deluge::l10n::String;
	// Drum randomizer
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::DrumRandomizer], STRING_FOR_COMMUNITY_FEATURE_DRUM_RANDOMIZER,
	                  "drumRandomizer", RuntimeFeatureStateToggle::On);
	// Quantize
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::Quantize], STRING_FOR_COMMUNITY_FEATURE_QUANTIZE, "quantize",
	                  RuntimeFeatureStateToggle::On);
	// FineTempoKnob
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::FineTempoKnob], STRING_FOR_COMMUNITY_FEATURE_FINE_TEMPO_KNOB,
	                  "fineTempoKnob", RuntimeFeatureStateToggle::On);
	// CatchNotes
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::CatchNotes], STRING_FOR_COMMUNITY_FEATURE_CATCH_NOTES,
	                  "catchNotes", RuntimeFeatureStateToggle::On);
	// DeleteUnusedKitRows
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::DeleteUnusedKitRows],
	                  STRING_FOR_COMMUNITY_FEATURE_DELETE_UNUSED_KIT_ROWS, "deleteUnusedKitRows",
	                  RuntimeFeatureStateToggle::On);
	// AltGoldenKnobDelayParams
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::AltGoldenKnobDelayParams],
	                  STRING_FOR_COMMUNITY_FEATURE_ALT_DELAY_PARAMS, "altGoldenKnobDelayParams",
	                  RuntimeFeatureStateToggle::Off);
	// devSysexAllowed
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::DevSysexAllowed], STRING_FOR_COMMUNITY_FEATURE_DEV_SYSEX,
	                  "devSysexAllowed", RuntimeFeatureStateToggle::Off);
	// SyncScalingAction
	SetupSyncScalingActionSetting(settings[RuntimeFeatureSettingType::SyncScalingAction],
	                              STRING_FOR_COMMUNITY_FEATURE_SYNC_SCALING_ACTION, "syncScalingAction",
	                              RuntimeFeatureStateSyncScalingAction::SyncScaling);
	// HighlightIncomingNotes
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::HighlightIncomingNotes],
	                  STRING_FOR_COMMUNITY_FEATURE_HIGHLIGHT_INCOMING_NOTES, "highlightIncomingNotes",
	                  RuntimeFeatureStateToggle::On);
	// DisplayNornsLayout
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::DisplayNornsLayout],
	                  STRING_FOR_COMMUNITY_FEATURE_NORNS_LAYOUT, "displayNornsLayout", RuntimeFeatureStateToggle::Off);

	// ShiftIsSticky
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::ShiftIsSticky], STRING_FOR_COMMUNITY_FEATURE_STICKY_SHIFT,
	                  "stickyShift", RuntimeFeatureStateToggle::Off);

	// LightShiftLed
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::LightShiftLed], STRING_FOR_COMMUNITY_FEATURE_LIGHT_SHIFT,
	                  "lightShift", RuntimeFeatureStateToggle::Off);

	// EnableDX7Engine
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::EnableDX7Engine], STRING_FOR_COMMUNITY_FEATURE_DX7_ENGINE,
	                  "EnableDX7Engine", RuntimeFeatureStateToggle::Off);

	// EmulatedDisplay
	SetupEmulatedDisplaySetting(settings[RuntimeFeatureSettingType::EmulatedDisplay],
	                            STRING_FOR_COMMUNITY_FEATURE_EMULATED_DISPLAY, "emulatedDisplay",
	                            RuntimeFeatureStateEmulatedDisplay::Hardware);

	// EnableKeyboardViewSidebarMenuExit
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::EnableKeyboardViewSidebarMenuExit],
	                  STRING_FOR_COMMUNITY_FEATURE_KEYBOARD_VIEW_SIDEBAR_MENU_EXIT, "enableKeyboardViewSidebarMenuExit",
	                  RuntimeFeatureStateToggle::Off);

	// EnableLaunchEventPlayhead
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::EnableLaunchEventPlayhead],
	                  STRING_FOR_COMMUNITY_FEATURE_LAUNCH_EVENT_PLAYHEAD, "enableLaunchEventPlayhead",
	                  RuntimeFeatureStateToggle::On);

	// DisplayChordKeyboard
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::DisplayChordKeyboard],
	                  STRING_FOR_COMMUNITY_FEATURE_CHORD_KEYBOARD, "displayChordKeyboard",
	                  RuntimeFeatureStateToggle::Off);

	// AlternativePlaybackStartBehaviour
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::AlternativePlaybackStartBehaviour],
	                  STRING_FOR_COMMUNITY_FEATURE_ALTERNATIVE_PLAYBACK_START_BEHAVIOUR,
	                  "alternativePlaybackStartBehaviour", RuntimeFeatureStateToggle::Off);

	// EnableGridViewLoopPads
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::EnableGridViewLoopPads],
	                  STRING_FOR_COMMUNITY_FEATURE_GRID_VIEW_LOOP_PADS, "enableGridViewLoopPads",
	                  RuntimeFeatureStateToggle::Off);

	// AlternativeTapTempoBehaviour
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::AlternativeTapTempoBehaviour],
	                  STRING_FOR_COMMUNITY_FEATURE_ALTERNATIVE_TAP_TEMPO_BEHAVIOUR, "alternativeTapTempoBehaviour",
	                  RuntimeFeatureStateToggle::Off);

	// Horizontal menus
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::HorizontalMenus],
	                  STRING_FOR_COMMUNITY_FEATURE_HORIZONTAL_MENUS, "enableHorizontalMenus",
	                  RuntimeFeatureStateToggle::On);

	// Trim from start of audio clip
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::TrimFromStartOfAudioClip],
	                  STRING_FOR_COMMUNITY_FEATURE_TRIM_FROM_START_OF_AUDIO_CLIP, "trimFromStartOfAudioClip",
	                  RuntimeFeatureStateToggle::On);

	// Show Battery Level
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::ShowBatteryLevel],
	                  STRING_FOR_COMMUNITY_FEATURE_SHOW_BATTERY_LEVEL, "showBatteryLevel",
	                  RuntimeFeatureStateToggle::On);

	// Rounded Corners
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::RoundedCorners], STRING_FOR_COMMUNITY_FEATURE_ROUNDED_CORNERS,
	                  "roundedCorners", RuntimeFeatureStateToggle::On);

	// Fast Preset Scrolling
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::FastPresetScrolling],
	                  STRING_FOR_COMMUNITY_FEATURE_FAST_PRESET_SCROLLING, "fastPresetScrolling",
	                  RuntimeFeatureStateToggle::On);

	// Bigger Output Queue. Only read at start-up - see AudioEngine::applyOutputQueueSetting()
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::BiggerOutputQueue],
	                  STRING_FOR_COMMUNITY_FEATURE_BIGGER_OUTPUT_QUEUE, "biggerOutputQueue",
	                  RuntimeFeatureStateToggle::Off);

	// Character FX: alternative bitcrush and sample-rate reduction curves (dsp/character_fx.h)
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::CharacterFx], STRING_FOR_COMMUNITY_FEATURE_CHARACTER_FX,
	                  "characterFx", RuntimeFeatureStateToggle::Off);

	// Skipback: how many seconds of output and live notes to keep for saving afterwards (processing/skipback)
	auto& skipback = settings[RuntimeFeatureSettingType::Skipback];
	skipback.displayName = STRING_FOR_COMMUNITY_FEATURE_SKIPBACK;
	skipback.xmlName = "skipback";
	skipback.value = 0;
	bool const oled = display->haveOLED();
	skipback.options = {
	    {l10n::getView(STRING_FOR_OFF), 0},   {oled ? "30 seconds" : "30S", 30},    {oled ? "60 seconds" : "60S", 60},
	    {oled ? "120 seconds" : "120S", 120}, {oled ? "240 seconds" : "240S", 240},
	};
	// Whose audio skipback keeps: the selected clip's track, or the master output. The line input's is kept anyway
	auto& skipbackSource = settings[RuntimeFeatureSettingType::SkipbackSource];
	skipbackSource.displayName = STRING_FOR_COMMUNITY_FEATURE_SKIPBACK_SOURCE;
	skipbackSource.xmlName = "skipbackSource";
	skipbackSource.value = 0;
	skipbackSource.options = {{oled ? "Selected clip" : "CLIP", 0}, {oled ? "Master" : "MAST", 1}};
	// When skipback keeps: always, or only while the transport plays
	auto& skipbackRecord = settings[RuntimeFeatureSettingType::SkipbackRecord];
	skipbackRecord.displayName = STRING_FOR_COMMUNITY_FEATURE_SKIPBACK_RECORD;
	skipbackRecord.xmlName = "skipbackRecord";
	skipbackRecord.value = 0;
	skipbackRecord.options = {{oled ? "Always" : "ALWA", 0}, {oled ? "While playing" : "PLAY", 1}};
	// Where skipback keeps its ring: RAM (the default, at most 60 s) or a file on the SD card (up to 240 s, ~1.8 MB of
	// RAM) - RAM until the SD ring's been proven on hardware
	auto& skipbackStorage = settings[RuntimeFeatureSettingType::SkipbackStorage];
	skipbackStorage.displayName = STRING_FOR_COMMUNITY_FEATURE_SKIPBACK_STORAGE;
	skipbackStorage.xmlName = "skipbackStorage";
	skipbackStorage.value = 1;
	skipbackStorage.options = {{oled ? "SD card" : "SD", 0}, {oled ? "RAM" : "RAM", 1}};

	// Shortcut Overlay
	auto& overlay = settings[RuntimeFeatureSettingType::ShortcutOverlay];
	overlay.displayName = STRING_FOR_COMMUNITY_FEATURE_SHORTCUT_OVERLAY;
	overlay.xmlName = "shortcutOverlay";
	overlay.value = static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuOnly);
	overlay.options = {
	    {l10n::getView(STRING_FOR_OFF), static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::Off)},
	    {l10n::getView(STRING_FOR_SHORTCUT_OVERLAY_MENU_ONLY),
	     static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuOnly)},
	    {l10n::getView(STRING_FOR_SHORTCUT_OVERLAY_MENU_AND_CLIP),
	     static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuAndClip)},
	};

	// Safe Delay Feedback
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::SafeDelayFeedback],
	                  STRING_FOR_COMMUNITY_FEATURE_SAFE_DELAY_FEEDBACK, "safeDelayFeedback",
	                  RuntimeFeatureStateToggle::On);

	// Saturation Treble: put back the treble the saturation's antialiasing takes away (off: as it always sounded)
	SetupOnOffSetting(settings[RuntimeFeatureSettingType::SaturationTreble],
	                  STRING_FOR_COMMUNITY_FEATURE_SATURATION_TREBLE, "saturationTreble",
	                  RuntimeFeatureStateToggle::Off);
}

void RuntimeFeatureSettings::factoryReset(bool showPopup) {
	if (showPopup) {
		display->displayPopup(display->haveOLED() ? l10n::get(l10n::String::STRING_FOR_RESET_COMMUNITY_FEATURES)
		                                          : l10n::get(l10n::String::STRING_FOR_FACTORY_RESET));
	}

	f_unlink(RUNTIME_FEATURE_SETTINGS_FILE);
	unknownSettings.empty();
	startupSong.clear();
	init();
	readSettingsFromFile();
}

void RuntimeFeatureSettings::readSettingsFromFile() {
	FilePointer fp;
	// CommunityFeatures.XML
	bool success = StorageManager::fileExists(RUNTIME_FEATURE_SETTINGS_FILE, &fp);
	if (!success) {
		// since we changed the file path for the CommunityFeatures.XML in c1.3, it's possible
		// that a CommunityFeatures file may exists in the root of the SD card
		// if so, let's move it to the new SETTINGS folder (but first make sure folder exists)
		FRESULT result = f_mkdir(SETTINGS_FOLDER);
		if (result == FR_OK || result == FR_EXIST) {
			result = f_rename("CommunityFeatures.XML", RUNTIME_FEATURE_SETTINGS_FILE);
			if (result == FR_OK) {
				// this means we moved it
				// now let's open it
				success = StorageManager::fileExists(RUNTIME_FEATURE_SETTINGS_FILE, &fp);
			}
		}
		if (!success) {
			return;
		}
	}

	Error error = StorageManager::openXMLFile(&fp, smDeserializer, TAG_RUNTIME_FEATURE_SETTINGS);
	if (error != Error::NONE) {
		return;
	}
	Deserializer& reader = *activeDeserializer;
	String currentName;
	int32_t currentValue = 0;
	char const* currentTag = nullptr;

	while (*(currentTag = reader.readNextTagOrAttributeName())) {

		if (strcmp(currentTag, "startupSong") == 0) {
			// A cut-short path could name a different song. Empty, no startup song is loaded
			if (reader.readTagOrAttributeValueString(&startupSong) != Error::NONE) {
				startupSong.clear();
			}
		}
		if (strcmp(currentTag, TAG_RUNTIME_FEATURE_SETTING) == 0) {
			// Read name
			currentTag = reader.readNextTagOrAttributeName();
			if (strcmp(currentTag, TAG_RUNTIME_FEATURE_SETTING_ATTR_NAME) != 0) {
				display->displayPopup("Community file err");
				break;
			}
			// A cut-short name would be kept as an unknown setting and written back, and the real one would reset
			Error nameError = reader.readTagOrAttributeValueString(&currentName);
			if (nameError != Error::NONE) {
				display->displayError(nameError);
				break;
			}
			reader.exitTag();

			// Read value
			currentTag = reader.readNextTagOrAttributeName();
			if (strcmp(currentTag, TAG_RUNTIME_FEATURE_SETTING_ATTR_VALUE) != 0) {
				display->displayPopup("Community file err");
				break;
			}

			currentValue = reader.readTagOrAttributeValueInt();
			reader.exitTag();

			bool found = false;
			for (auto& setting : settings) {
				if (strcmp(setting.xmlName.data(), currentName.get()) == 0) {
					found = true;
					setting.value = currentValue;
				}
			}

			// Remember unknown settings for writing them back
			if (!found) {
				// unknownSettings.insertSetting(&currentName, currentValue);
				int32_t idx = unknownSettings.getNumElements();
				if (unknownSettings.insertAtIndex(idx) != Error::NONE) {
					return;
				}
				void* address = unknownSettings.getElementAddress(idx);
				auto* unknownSetting = new (address) UnknownSetting();
				unknownSetting->name = currentName.get();
				unknownSetting->value = currentValue;
			}
		}
		reader.exitTag(currentTag);
	}
	smDeserializer.closeWriter();

	// Skipback lengths saved before they changed (10 or 20 seconds) aren't options any more: the menu would show Off
	// while it kept them. Up to the next length there is now
	auto& skipback = settings[RuntimeFeatureSettingType::Skipback];
	bool const isOption =
	    std::ranges::any_of(skipback.options, [&](auto const& o) { return o.value == skipback.value; });
	if (!isOption && skipback.value > 0) {
		uint32_t up = 0;
		for (auto const& o : skipback.options) {
			if (o.value >= skipback.value && (up == 0 || o.value < up)) {
				up = o.value;
			}
		}
		skipback.value = (up != 0) ? up : skipback.options.back().value;
	}
}

void RuntimeFeatureSettings::writeSettingsToFile() {
	auto file = StorageManager::openSafeXMLWrite(RUNTIME_FEATURE_SETTINGS_FILE, smSerializer, true);
	if (!file) {
		display->removeWorkingAnimation();
		display->displayError(file.error());
		return;
	}
	Serializer& writer = file->writer();
	writer.writeOpeningTagBeginning(TAG_RUNTIME_FEATURE_SETTINGS);
	writer.writeFirmwareVersion();
	writer.writeEarliestCompatibleFirmwareVersion("4.1.3");
	writer.writeAttribute("startupSong", currentSong->getSongFullPath().get());
	writer.writeOpeningTagEnd();

	for (auto& setting : settings) {
		writer.writeOpeningTagBeginning(TAG_RUNTIME_FEATURE_SETTING);
		writer.writeAttribute(TAG_RUNTIME_FEATURE_SETTING_ATTR_NAME, setting.xmlName.data(), false);
		writer.writeAttribute(TAG_RUNTIME_FEATURE_SETTING_ATTR_VALUE, setting.value, false);
		writer.writeOpeningTagEnd(false);
		writer.writeClosingTag(TAG_RUNTIME_FEATURE_SETTING, false);
	}

	// Write unknown elements
	for (uint32_t idxUnknownSetting = 0; idxUnknownSetting < unknownSettings.getNumElements(); idxUnknownSetting++) {
		UnknownSetting* unknownSetting = (UnknownSetting*)unknownSettings.getElementAddress(idxUnknownSetting);
		writer.writeOpeningTagBeginning(TAG_RUNTIME_FEATURE_SETTING);
		writer.writeAttribute(TAG_RUNTIME_FEATURE_SETTING_ATTR_NAME, unknownSetting->name.data(), false);
		writer.writeAttribute(TAG_RUNTIME_FEATURE_SETTING_ATTR_VALUE, unknownSetting->value, false);
		writer.writeOpeningTagEnd(false);
		writer.writeClosingTag(TAG_RUNTIME_FEATURE_SETTING, false);
	}

	writer.writeClosingTag(TAG_RUNTIME_FEATURE_SETTINGS);
	Error error = file->commit();
	if (error != Error::NONE) {
		display->displayError(error);
	}
}
