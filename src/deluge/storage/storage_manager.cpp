/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "storage/storage_manager.h"
#include "definitions_cxx.hpp"
#include "drivers/pic/pic.h"
#include "fatfs/fatfs.hpp"
#include "gui/ui/sound_editor.h"
#include "gui/ui_timer_manager.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/favourite/favourite_manager.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/file_item.h"
#include "storage/scoped_file.h"

#include "util/firmware_version.h"
#include "util/functions.h"
#include "util/try.h"
#include "version.h"
#include <string.h>

extern "C" {
#include "RZA1/oled/oled_low_level.h"
#include "fatfs/diskio.h"
#include "fatfs/ff.h"
#include <scheduler_api.h>

FRESULT f_readdir_get_filepointer(DIR* dp,      /* Pointer to the open directory object */
                                  FILINFO* fno, /* Pointer to file information to return */
                                  FilePointer* filePointer);

void routineForSD(void);
}

FirmwareVersion song_firmware_version = FirmwareVersion::current();
FILINFO staticFNO;
FatFS::Directory staticDIR;
PLACE_SDRAM_BSS XMLSerializer smSerializer;
PLACE_SDRAM_BSS XMLDeserializer smDeserializer;
PLACE_SDRAM_BSS JsonSerializer smJsonSerializer;
PLACE_SDRAM_BSS JsonDeserializer smJsonDeserializer;
FileDeserializer* activeDeserializer = &smDeserializer;

const bool writeJsonFlag = false;

Serializer& GetSerializer() {
	if (writeJsonFlag) {
		return smJsonSerializer;
	}
	else {
		return smSerializer;
	}
}

extern void initialiseConditions();
extern void songLoaded(Song* song);

// Because FATFS and FIL objects store buffers for SD read data to be read to via DMA, we have to space them apart from
// any other data so that invalidation and stuff works
FatFS::Filesystem fileSystem;

Error StorageManager::checkSpaceOnCard() {
	D_PRINTLN("free clusters:  %ld", fileSystem.free_clst);
	return fileSystem.free_clst ? Error::NONE : Error::SD_CARD_FULL; // This doesn't seem to always be 100% accurate...
}

// Creates folders and subfolders as needed!
std::expected<FatFS::File, Error> StorageManager::createFile(char const* filePath, bool mayOverwrite) {

	Error error = initSD();
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	error = checkSpaceOnCard();
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	bool triedCreatingFolder = false;
	int32_t numFolderCreationPasses = 0;

	BYTE mode = FA_WRITE;
	if (mayOverwrite) {
		mode |= FA_CREATE_ALWAYS;
	}
	else {
		mode |= FA_CREATE_NEW;
	}

tryAgain:
	auto opened = FatFS::File::open(filePath, mode);
	if (!opened) {
		// If folder doesn't exist, try creating it - once only
		if (opened.error() == FatFS::Error::NO_PATH) {
			if (triedCreatingFolder) {
				return std::unexpected(Error::FOLDER_DOESNT_EXIST);
			}
			triedCreatingFolder = true;

			String folderPath;
			error = folderPath.set(filePath);
			if (error != Error::NONE) {
				return std::unexpected(error);
			}

			// Get just the folder path
cutFolderPathAndTryCreating:
			char const* folderPathChars = folderPath.get();
			char const* slashAddr = strrchr(folderPathChars, '/');
			if (!slashAddr) {
				return std::unexpected(Error::UNSPECIFIED); // Shouldn't happen
			}
			int32_t slashPos = (uint32_t)slashAddr - (uint32_t)folderPathChars;

			error = folderPath.shorten(slashPos);
			if (error != Error::NONE) {
				return std::unexpected(error);
			}

			// Try making the folder
			auto made_dir = FatFS::mkdir(folderPath.get());
			if (made_dir) {
				goto tryAgain;
			}
			// If that folder couldn't be created because its parent folder didn't exist...
			else if (made_dir.error() == FatFS::Error::NO_PATH) {
				// Each pass creates at least one more folder, so this ends - but bound it anyway, in case the card
				// keeps claiming success without the folder appearing
				if (++numFolderCreationPasses > 64) {
					return std::unexpected(Error::FOLDER_DOESNT_EXIST);
				}
				triedCreatingFolder = false;      // Let it do multiple tries again
				goto cutFolderPathAndTryCreating; // Go and try creating the parent folder
			}
			else {
				// Any other failure making the folder is final. (Going back to check the file's error would see the
				// file's NO_PATH again and, with triedCreatingFolder reset above, loop forever.)
				error = fatfsErrorToDelugeError(made_dir.error());
				if (error == Error::SD_CARD) {
					error = Error::WRITE_FAIL;
				}
				return std::unexpected(error);
			}
		}

		// Otherwise, just return the appropriate error.
		else {

			error = fatfsErrorToDelugeError(opened.error());
			if (error == Error::SD_CARD) {
				error = Error::WRITE_FAIL; // Get a bit more specific if we only got the most general error.
			}
			return std::unexpected(error);
		}
	}

	return opened.value();
}

Error StorageManager::createXMLFile(char const* filePath, XMLSerializer& writer, bool displayErrors) {
	auto created = createFile(filePath, false);
	writer.reset();
	if (!created) {
		if (displayErrors) {
			display->removeWorkingAnimation();
			display->displayError(created.error());
		}
		return created.error();
	}
	writer.writeFIL = created.value().inner();
	writer.reset();
	if (!writeJsonFlag) {
		writer.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
	}
	return Error::NONE;
}

Error StorageManager::createJsonFile(char const* filePath, JsonSerializer& writer, bool mayOverwrite,
                                     bool displayErrors) {
	auto created = createFile(filePath, mayOverwrite);
	writer.reset();
	if (!created) {
		if (displayErrors) {
			display->removeWorkingAnimation();
			display->displayError(created.error());
		}
		return created.error();
	}
	writer.writeFIL = created.value().inner();
	writer.reset();
	return Error::NONE;
}

StorageManager::SafeXMLWrite::SafeXMLWrite(XMLSerializer& writer, String&& pathDuringWrite,
                                           String&& targetPath) noexcept
    : writer_(&writer), pathDuringWrite_(std::move(pathDuringWrite)), targetPath_(std::move(targetPath)),
      active_(true) {
}

StorageManager::SafeXMLWrite::SafeXMLWrite(SafeXMLWrite&& other) noexcept
    : writer_(std::exchange(other.writer_, nullptr)), pathDuringWrite_(std::move(other.pathDuringWrite_)),
      targetPath_(std::move(other.targetPath_)), active_(std::exchange(other.active_, false)) {
}

StorageManager::SafeXMLWrite& StorageManager::SafeXMLWrite::operator=(SafeXMLWrite&& other) noexcept {
	if (this != &other) {
		abort();
		writer_ = std::exchange(other.writer_, nullptr);
		pathDuringWrite_ = std::move(other.pathDuringWrite_);
		targetPath_ = std::move(other.targetPath_);
		active_ = std::exchange(other.active_, false);
	}
	return *this;
}

StorageManager::SafeXMLWrite::~SafeXMLWrite() {
	abort();
}

void StorageManager::SafeXMLWrite::abort() noexcept {
	if (!active_) {
		return;
	}
	active_ = false;
	if (writer_ != nullptr) {
		writer_->closeWriter();
	}
	// Remove the partial temp/new file; if we were overwriting an existing file, the original stays untouched.
	if (!pathDuringWrite_.isEmpty()) {
		f_unlink(pathDuringWrite_.get());
	}
}

Error StorageManager::SafeXMLWrite::commit(char const* beginningString, char const* endString) {
	if (!active_ || writer_ == nullptr) {
		return Error::UNSPECIFIED;
	}
	active_ = false;
	Error writeError = writer_->closeFileAfterWriting(pathDuringWrite_.get(), beginningString, endString);
	bool wroteTempFile = strcmp(pathDuringWrite_.get(), targetPath_.get()) != 0;
	if (!wroteTempFile) {
		return writeError;
	}
	if (writeError != Error::NONE) {
		f_unlink(pathDuringWrite_.get()); // The old file is still there, untouched
		return writeError;
	}

	// The new file is complete, so swap it in
	FRESULT result = f_unlink(targetPath_.get());
	if (result == FR_OK) {
		result = f_rename(pathDuringWrite_.get(), targetPath_.get());
	}
	return (result == FR_OK) ? Error::NONE : fresultToDelugeErrorCode(result);
}

std::expected<StorageManager::SafeXMLWrite, Error>
StorageManager::openSafeXMLWrite(char const* pathName, XMLSerializer& writer, bool mayOverwrite) {
	String targetPath;
	Error error = targetPath.set(pathName);
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	String pathDuringWrite;
	error = pathDuringWrite.set(pathName);
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	// If overwriting an existing file, write to a temp file in the same folder first, as SaveSongUI does
	if (mayOverwrite && fileExists(pathName)) {
		char const* slash = strrchr(pathName, '/');
		int32_t folderLength = slash ? (slash - pathName + 1) : 0;
		char const* dot = strrchr(pathName + folderLength, '.');
		char const* extension = dot ? dot : "";

		for (int32_t tempFileNumber = 0;; tempFileNumber++) {
			if (tempFileNumber >= 10000) {
				return std::unexpected(Error::UNSPECIFIED);
			}
			error = pathDuringWrite.set(pathName, folderLength);
			if (error == Error::NONE) {
				error = pathDuringWrite.concatenate("TEMP");
			}
			if (error == Error::NONE) {
				error = pathDuringWrite.concatenateInt(tempFileNumber, 4);
			}
			if (error == Error::NONE) {
				error = pathDuringWrite.concatenate(extension);
			}
			if (error != Error::NONE) {
				return std::unexpected(error);
			}
			if (!fileExists(pathDuringWrite.get())) {
				break;
			}
		}
	}

	error = createXMLFile(pathDuringWrite.get(), writer, false);
	if (error != Error::NONE) {
		return std::unexpected(error);
	}
	return SafeXMLWrite(writer, std::move(pathDuringWrite), std::move(targetPath));
}

bool StorageManager::fileExists(char const* pathName) {
	Error error = initSD();
	if (error != Error::NONE) {
		return false;
	}

	FRESULT result = f_stat(pathName, &staticFNO);
	return (result == FR_OK);
}

// Lets you get the FilePointer for the file.
bool StorageManager::fileExists(char const* pathName, FilePointer* fp) {
	Error error = initSD();
	if (error != Error::NONE) {
		return false;
	}

	deluge::storage::ScopedFile fil;
	if (fil.open(pathName, FA_READ) != FR_OK) {
		return false;
	}

	fp->sclust = fil.fil().obj.sclust;
	fp->objsize = fil.fil().obj.objsize;
	return true;
}

// Gets ready to access SD card.
// You should call this before you're gonna do any accessing - otherwise any errors won't reflect if there's in fact
// just no card inserted.
Error StorageManager::initSD() {

	// If we know the SD card is still initialised, no need to actually initialise
	DSTATUS status = disk_status(SD_PORT);
	if ((status & STA_NOINIT) == 0) {
		auto _ = fileSystem.mount(0); // check that it's mounted but don't block if not
		return Error::NONE;
	}

	// But if there's no card present, we're in trouble
	if (status & STA_NODISK) {
		return Error::SD_CARD_NOT_PRESENT;
	}

	// Otherwise, we can mount the filesystem...
	bool success = D_TRY_CATCH(fileSystem.mount(1).transform_error(fatfsErrorToDelugeError), error, {
		return error; //<
	});
	if (success) {
		audioFileManager.firstCardRead(); // tell the audio file manager that we have a new card
		return Error::NONE;
	}
	return Error::SD_CARD;
}

bool StorageManager::checkSDPresent() {
	DSTATUS status = disk_status(SD_PORT);
	bool present = !(status & STA_NODISK);
	return present;
}

bool StorageManager::checkSDInitialized() {
	DSTATUS status = disk_status(SD_PORT);
	return !(status & STA_NOINIT);
}

// Function can't fail.
void StorageManager::openFilePointer(FilePointer* fp, FileReader& reader) {

	AudioEngine::logAction("openFilePointer");

	D_PRINTLN("openFilePointer");

	reader.readFIL.obj.sclust = fp->sclust;
	reader.readFIL.obj.objsize = fp->objsize;
	reader.readFIL.obj.fs = &fileSystem; /* Validate the file object */
	reader.readFIL.obj.id = fileSystem.id;

	reader.readFIL.flag = FA_READ; /* Set file access mode */
	reader.readFIL.err = 0;        /* Clear error flag */
	reader.readFIL.sect = 0;       /* Invalidate current data sector */
	reader.readFIL.fptr = 0;       /* Set file pointer top of the file */
}

Error StorageManager::openInstrumentFile(OutputType outputType, FilePointer* filePointer) {

	AudioEngine::logAction("openInstrumentFile");
	if (!filePointer->sclust) {
		return Error::FILE_NOT_FOUND;
	}
	char const* firstTagName;
	char const* altTagName = "";

	if (outputType == OutputType::SYNTH) {
		firstTagName = "sound";
		altTagName = "synth"; // Compatibility with old xml files
	}
	else if (outputType == OutputType::MIDI_OUT) {
		firstTagName = "midi";
	}
	else {
		firstTagName = "kit";
	}

	Error error = openXMLFile(filePointer, smDeserializer, firstTagName, altTagName);
	return error;
}

// Returns error status
// clip may be NULL
Error StorageManager::loadInstrumentFromFile(Song* song, InstrumentClip* clip, OutputType outputType,
                                             bool mayReadSamplesFromFiles, Instrument** getInstrument,
                                             FilePointer* filePointer, String* name, String* dirPath) {

	AudioEngine::logAction("loadInstrumentFromFile");
	D_PRINTLN("opening instrument file -  %s %s  from FP  %lu", dirPath->get(), name->get(),
	          (unsigned long)filePointer->sclust);

	Error error = openInstrumentFile(outputType, filePointer);
	if (error != Error::NONE) {
		D_PRINTLN("opening instrument file failed -  %s", name->get());
		return error;
	}

	AudioEngine::logAction("loadInstrumentFromFile");
	lifetime::Unattached<Instrument> ownedInstrument = createNewInstrument(outputType);
	Instrument* newInstrument = ownedInstrument.get();

	if (!newInstrument) {
		smDeserializer.closeWriter();
		D_PRINTLN("Allocating instrument file failed -  %s", name->get());
		return Error::INSUFFICIENT_RAM;
	}

	error = newInstrument->readFromFile(smDeserializer, song, clip, 0);
	if (error == Error::NONE) {
		error = activeDeserializer->takeStickyError(); // Automation cut short for lack of RAM
	}

	FRESULT fileSuccess = activeDeserializer->closeWriter();

	// If that somehow didn't work...
	if (error != Error::NONE || fileSuccess != FR_OK) {
		D_PRINTLN("reading instrument file failed -  %s", name->get());
		if (fileSuccess != FR_OK) {
			error = Error::SD_CARD;
		}

deleteInstrumentAndGetOut:
		D_PRINTLN("abandoning load -  %s", name->get());
		newInstrument->deleteBackedUpParamManagers(song);
		return error; // ownedInstrument deletes it
	}

	// Check that a ParamManager was actually loaded for the Instrument, cos if not, that'd spell havoc. MIDI
	// instruments create their ParamManager later and are not ModControllableAudio objects.
	if (outputType != OutputType::MIDI_OUT
	    && !song->getBackedUpParamManagerPreferablyWithClip(
	        static_cast<ModControllableAudio*>(newInstrument->toModControllable()), nullptr)) {

		// Prior to V2.0 (or was it only in V1.0 on the 40-pad?) Kits didn't have anything that would have caused the
		// paramManager to be created when we read the Kit just now. So, just make one.
		if (song_firmware_version < FirmwareVersion::official({2, 2, 0, "beta"}) && outputType == OutputType::KIT) {
			ParamManagerForTimeline paramManager;
			error = paramManager.setupUnpatched();
			if (error != Error::NONE) {
				goto deleteInstrumentAndGetOut;
			}

			GlobalEffectableForClip::initParams(&paramManager);
			((Kit*)newInstrument)->compensateInstrumentVolumeForResonance(&paramManager, song); // Necessary?
			song->backUpParamManager(((Kit*)newInstrument), clip, &paramManager, true);
		}
		else {
paramManagersMissing:
			D_PRINTLN("creating param manager failed -  %s", name->get());
			error = Error::FILE_CORRUPTED;
			goto deleteInstrumentAndGetOut;
		}
	}

	// For Kits, ensure that every audio Drum has a ParamManager somewhere
	if (newInstrument->type == OutputType::KIT) {
		Kit* kit = (Kit*)newInstrument;
		for (Drum* thisDrum = kit->firstDrum; thisDrum; thisDrum = thisDrum->next) {
			if (thisDrum->type == DrumType::SOUND) {
				SoundDrum* soundDrum = (SoundDrum*)thisDrum;

				// If no backedUpParamManager...
				if (!currentSong->getBackedUpParamManagerPreferablyWithClip(soundDrum, NULL)) {
					goto paramManagersMissing;
				}
			}
		}
	}

	newInstrument->name.set(name);
	newInstrument->dirPath.set(dirPath);
	newInstrument->mightExistOnCard = true;
	// Needs name, directory and slots set first, above. Can only fail when reading files (every caller passes false
	// today); samples that didn't load just stay silent, so the Instrument is still good
	display->displayError(newInstrument->loadAllAudioFiles(mayReadSamplesFromFiles));

	*getInstrument = ownedInstrument.release(); // The caller adds it to the song, or deletes it
	return Error::NONE;
}

Error StorageManager::openMidiDeviceDefinitionFile(FilePointer* filePointer) {

	AudioEngine::logAction("openMidiDeviceDefinitionFile");
	if (!filePointer->sclust) {
		return Error::FILE_NOT_FOUND;
	}
	char const* firstTagName = "midiDevice";
	char const* altTagName = "";

	Error error = openXMLFile(filePointer, smDeserializer, firstTagName, altTagName);
	return error;
}

// Returns error status
Error StorageManager::loadMidiDeviceDefinitionFile(MIDIInstrument* midiInstrument, FilePointer* filePointer,
                                                   String* fileName, bool updateFileName) {
	midiInstrument->loadDeviceDefinitionFile = false;

	AudioEngine::logAction("loadMidiDeviceDefinitionFile");
	D_PRINTLN("opening midi device definition file -  %s  from FP  %lu", fileName->get(),
	          (uint32_t)filePointer->sclust);

	Error error = openMidiDeviceDefinitionFile(filePointer);
	if (error != Error::NONE) {
		D_PRINTLN("opening midi device definition file failed -  %s", fileName->get());
		return error;
	}

	AudioEngine::logAction("readMidiDeviceDefinitionFile");

	error = midiInstrument->readDeviceDefinitionFile(smDeserializer, false);

	FRESULT fileSuccess = activeDeserializer->closeWriter();

	// If that somehow didn't work...
	if (error != Error::NONE || fileSuccess != FR_OK) {
		D_PRINTLN("reading midi device definition file failed -  %s", fileName->get());
		if (fileSuccess != FR_OK) {
			error = Error::SD_CARD;
		}

		return error;
	}
	else if (updateFileName) {
		// Share the String rather than copy its chars: that can't run out of RAM and lose the instrument's link to the
		// file it just loaded
		midiInstrument->deviceDefinitionFileName.set(fileName);
	}

	return Error::NONE;
}

Error StorageManager::openPatternFile(FilePointer* filePointer) {

	AudioEngine::logAction("openPatternFile");
	if (!filePointer->sclust) {
		return Error::FILE_NOT_FOUND;
	}
	char const* firstTagName = "pattern";
	char const* altTagName = "";

	Error error = openXMLFile(filePointer, smDeserializer, firstTagName, altTagName);
	return error;
}

Error StorageManager::openFavouriteFile(FilePointer* filePointer) {

	AudioEngine::logAction("openFavouriteFile");
	if (!filePointer->sclust) {
		return Error::FILE_NOT_FOUND;
	}
	char const* firstTagName = "favourites";
	char const* altTagName = "";

	Error error = openXMLFile(filePointer, smDeserializer, firstTagName, altTagName);
	return error;
}

// Returns error status
Error StorageManager::loadPatternFile(FilePointer* filePointer, String* fileName, bool overwriteExisting,
                                      bool noScaling, bool previewOnly, bool selectedDrumOnly) {

	AudioEngine::logAction("loadPatternFile");

	Error error = openPatternFile(filePointer);
	if (error != Error::NONE) {
		return error;
	}

	AudioEngine::logAction("readPatternFile");

	error = instrumentClipView.pasteNotesFromFile(smDeserializer, overwriteExisting, noScaling, previewOnly,
	                                              selectedDrumOnly);

	FRESULT fileSuccess = activeDeserializer->closeWriter();

	// If that somehow didn't work...
	if (error != Error::NONE || fileSuccess != FR_OK) {
		if (fileSuccess != FR_OK) {
			error = Error::SD_CARD;
		}

		return error;
	}

	return Error::NONE;
}

// Returns error status
Error StorageManager::loadFavouriteFile(FilePointer* filePointer, String* fileName) {

	AudioEngine::logAction("loadFavouriteFile");

	Error error = openFavouriteFile(filePointer);
	if (error != Error::NONE) {
		return error;
	}

	AudioEngine::logAction("readFavouriteFile");

	error = favouritesManager.loadFavouritesFromFile(smDeserializer);

	FRESULT fileSuccess = activeDeserializer->closeWriter();

	// If that somehow didn't work...
	if (error != Error::NONE || fileSuccess != FR_OK) {
		if (fileSuccess != FR_OK) {
			error = Error::SD_CARD;
		}

		return error;
	}

	return Error::NONE;
}

/**
 * Special function to read a synth preset into a sound drum
 */
Error StorageManager::loadSynthToDrum(Song* song, InstrumentClip* clip, bool mayReadSamplesFromFiles,
                                      lifetime::Unattached<SoundDrum>* getInstrument, FilePointer* filePointer,
                                      String* name, String* dirPath) {
	OutputType outputType = OutputType::SYNTH;
	lifetime::Unattached<SoundDrum> ownedDrum = lifetime::makeUnattached<SoundDrum>();
	SoundDrum* newDrum = ownedDrum.get();
	if (!newDrum) {
		return Error::INSUFFICIENT_RAM;
	}

	AudioEngine::logAction("loadSynthDrumFromFile");

	Error error = openInstrumentFile(outputType, filePointer);
	if (error != Error::NONE) {
		goto deleteDrumAndGetOut;
	}

	AudioEngine::logAction("loadInstrumentFromFile");

	error = newDrum->readFromFile(smDeserializer, song, clip, 0);
	if (error == Error::NONE) {
		error = activeDeserializer->takeStickyError(); // Automation cut short for lack of RAM
	}

	// If that somehow didn't work...
	if (activeDeserializer->closeWriter() != FR_OK && error == Error::NONE) {
		error = Error::SD_CARD;
	}
	if (error != Error::NONE) {
		// readFromFile() may already have backed up a ParamManager keyed by this drum
		song->deleteBackedUpParamManagersForModControllable(newDrum);
deleteDrumAndGetOut:
		return error; // ownedDrum deletes it
	}
	// The caller owns whatever drum this replaces - it may still be referenced by NoteRows in several Clips, so it's up
	// to the caller to move those over before deleting it
	*getInstrument = std::move(ownedDrum);
	return error;
}

// After calling this, you must make sure you set dirPath of Instrument.
lifetime::Unattached<Instrument> StorageManager::createNewInstrument(OutputType newOutputType,
                                                                     ParamManager* paramManager) {
	// Synth
	if (newOutputType == OutputType::SYNTH) {
		lifetime::Unattached<Instrument> newInstrument = lifetime::makeUnattached<SoundInstrument>();
		if (newInstrument && paramManager) {
			if (paramManager->setupWithPatching() != Error::NONE) {
				return nullptr;
			}
			Sound::initParams(paramManager);
		}
		return newInstrument;
	}

	if (newOutputType == OutputType::MIDI_OUT) {
		return lifetime::makeUnattached<MIDIInstrument>();
	}

	// Kit
	lifetime::Unattached<Instrument> newInstrument = lifetime::makeUnattached<Kit>();
	if (newInstrument && paramManager) {
		if (paramManager->setupUnpatched() != Error::NONE) {
			return nullptr;
		}
		GlobalEffectableForClip::initParams(paramManager);
	}
	return newInstrument;
}

Instrument* StorageManager::createNewNonAudioInstrument(OutputType outputType, int32_t slot, int32_t subSlot) {
	int32_t size = (outputType == OutputType::MIDI_OUT) ? sizeof(MIDIInstrument) : sizeof(CVInstrument);
	// Paul: Might make sense to put these into Internal?
	void* instrumentMemory = GeneralMemoryAllocator::get().allocLowSpeed(size);
	if (!instrumentMemory) { // RAM fail
		return nullptr;
	}

	NonAudioInstrument* newInstrument;

	if (outputType == OutputType::MIDI_OUT) {
		newInstrument = new (instrumentMemory) MIDIInstrument();
		((MIDIInstrument*)newInstrument)->channelSuffix = subSlot;
	}
	else {
		newInstrument = new (instrumentMemory) CVInstrument();
	}
	newInstrument->setChannel(slot);

	return newInstrument;
}

lifetime::Unattached<Drum> StorageManager::createNewDrum(DrumType drumType) {
	switch (drumType) {
	case DrumType::SOUND:
		return lifetime::makeUnattached<SoundDrum>(); // Empty if out of RAM, like the allocation failing
	case DrumType::MIDI:
		return lifetime::makeUnattached<MIDIDrum>();
	case DrumType::GATE:
		return lifetime::makeUnattached<GateDrum>();
	default:
		return nullptr;
	}
}

Error StorageManager::openXMLFile(FilePointer* filePointer, XMLDeserializer& reader, char const* firstTagName,
                                  char const* altTagName, bool ignoreIncorrectFirmware) {

	AudioEngine::logAction("openXMLFile");
	reader.reset();
	(void)reader.takeStickyError(); // A new file: forget the last one's
	// Prep to read first Cluster shortly
	openFilePointer(filePointer, reader);
	Error err = reader.openXMLFile(filePointer, firstTagName, altTagName, ignoreIncorrectFirmware);
	activeDeserializer = &reader;
	if (err == Error::NONE)
		return Error::NONE;
	reader.closeWriter();

	return Error::FILE_CORRUPTED;
}

Error StorageManager::openJsonFile(FilePointer* filePointer, JsonDeserializer& reader, char const* firstTagName,
                                   char const* altTagName, bool ignoreIncorrectFirmware) {

	AudioEngine::logAction("openJsonFile");
	reader.reset();
	(void)reader.takeStickyError(); // A new file: forget the last one's
	// Prep to read first Cluster shortly
	openFilePointer(filePointer, reader);
	Error err = reader.openJsonFile(filePointer, firstTagName, altTagName, ignoreIncorrectFirmware);
	activeDeserializer = &reader;
	if (err == Error::NONE)
		return Error::NONE;
	reader.closeWriter();

	return Error::FILE_CORRUPTED;
}

Error StorageManager::openDelugeFile(FileItem* currentFileItem, char const* firstTagName, char const* altTagName,
                                     bool ignoreIncorrectFirmware) {
	Error error;
	if (currentFileItem->filename.contains(".Json")) {
		error = StorageManager::openJsonFile(&currentFileItem->filePointer, smJsonDeserializer, firstTagName,
		                                     altTagName, ignoreIncorrectFirmware);
	}
	else {
		error = StorageManager::openXMLFile(&currentFileItem->filePointer, smDeserializer, firstTagName, altTagName,
		                                    ignoreIncorrectFirmware);
	}
	return error;
}

bool StorageManager::buildPathToFile(const char* fileName) {

	FRESULT res;
	DEF_STACK_STRING_BUF(s_container, 255);
	s_container.append(fileName);
	char* s = s_container.data();
	int i = strlen(s);

	while (i > 0 && s[i - 1] != '/') // Find decomposition point
		i--;

	if (i > 0) // Move to '/'
		i--;

	if (i > 0) {
		s[i] = 0; // replace '/' with NUL

		res = f_mkdir(s);

		if (res == FR_NO_PATH) {
			// try the next folder in the path
			if (buildPathToFile(s)) {
				// if that worked, try again
				res = f_mkdir(s);
			}
		}

		if (res == FR_OK || res == FR_EXIST)
			return true;
	}
	return false;
}

FileReader::FileReader() {
	fileClusterBufferAllocation = GeneralMemoryAllocator::get().allocLowSpeed(32768 + CACHE_LINE_SIZE * 2);
	fileClusterBuffer = fileClusterBufferAllocation ? (char*)fileClusterBufferAllocation + CACHE_LINE_SIZE : nullptr;
}

// Used to read an in-memory file stream.
// Caller 'owns' the memBuffer.
FileReader::FileReader(char* memBuffer, uint32_t bufLen) {
	fileClusterBuffer = memBuffer;
	currentReadBufferEndPos = bufLen;
	memoryBased = true;
	callRoutines = false;
	fileReadBufferCurrentPos = 0;
}

FileReader::~FileReader() {
	GeneralMemoryAllocator::get().dealloc(fileClusterBufferAllocation);
}

void FileReader::resetReader() {
	if (!memoryBased) {
		fileReadBufferCurrentPos = Cluster::size;
		currentReadBufferEndPos = Cluster::size;
	}
	else {
		fileReadBufferCurrentPos = 0;
	}
	readCount = 0;
	reachedBufferEnd = false;
}

// Returns whether successful loading took place
// return true "if still going".
bool FileReader::readFileClusterIfNecessary() {
	if (!fileClusterBuffer) {
		reachedBufferEnd = true;
		return false;
	}

	if (memoryBased) {
		if (fileReadBufferCurrentPos >= currentReadBufferEndPos) {
			reachedBufferEnd = true;
		}
		return !reachedBufferEnd;
	}
	// Load next Cluster if necessary
	if (fileReadBufferCurrentPos >= Cluster::size) {
		readCount = 0;
		bool result = readFileCluster();
		if (!result) {
			reachedBufferEnd = true;
		}
		return result;
	}

	// Watch out for end of file
	if (fileReadBufferCurrentPos >= currentReadBufferEndPos) {
		reachedBufferEnd = true;
	}

	return false;
}

bool FileReader::readFileCluster() {

	AudioEngine::logAction("readFileCluster");
	if (memoryBased) {
		return true;
	}

	FRESULT result = f_read(&readFIL, (UINT*)fileClusterBuffer, Cluster::size, &currentReadBufferEndPos);
	if (result) {
		return false;
	}

	// If error or we reached end of file
	if (!currentReadBufferEndPos) {
		return false;
	}

	fileReadBufferCurrentPos = 0;

	return true;
}

// Similar to readChar, but it does not advance the fileReadBufferCurrentPos.
// If you later want that to happen, you can call readChar then.
bool FileReader::peekChar(char* thisChar) {

	bool stillGoing = readFileClusterIfNecessary();
	if (reachedBufferEnd) {
		return false;
	}

	*thisChar = fileClusterBuffer[fileReadBufferCurrentPos];

	return true;
}

bool FileReader::readChar(char* thisChar) {

	bool stillGoing = readFileClusterIfNecessary();
	if (reachedBufferEnd) {
		return false;
	}

	*thisChar = fileClusterBuffer[fileReadBufferCurrentPos];

	fileReadBufferCurrentPos++;

	return true;
}

// Call various routines 1 out of N times, where N = 64 at present.
void FileReader::readDone() {
	readCount++; // Increment first, cos we don't want to call SD routine immediately when it's 0

	if (!callRoutines) {
		return;
	}

	if (!(readCount & 63)) { // 511 bad. 255 almost fine. 127 almost always fine
		AudioEngine::routineWithClusterLoading();

		uiTimerManager.routine();

		if (display->haveOLED()) {
			oledRoutine();
		}
		PIC::flush();
	}
}

FRESULT FileReader::closeWriter() {
	if (!memoryBased)
		return f_close(&readFIL);
	else
		return FRESULT::FR_OK;
}

FileWriter::FileWriter() {
	bufferSize = 32768;
	writeClusterBufferAllocation = GeneralMemoryAllocator::get().allocLowSpeed(bufferSize + CACHE_LINE_SIZE * 2);
	writeClusterBuffer = writeClusterBufferAllocation ? (char*)writeClusterBufferAllocation + CACHE_LINE_SIZE : nullptr;
}

FileWriter::FileWriter(bool inMem) : FileWriter() {
	memoryBased = true;
}

FileWriter::~FileWriter() {
	GeneralMemoryAllocator::get().dealloc(writeClusterBufferAllocation);
}

int32_t FileWriter::bytesWritten() {
	return fileTotalBytesWritten + fileWriteBufferCurrentPos;
}

void FileWriter::resetWriter() {
	fileWriteBufferCurrentPos = 0;
	fileTotalBytesWritten = 0;
	fileAccessFailedDuringWrite = false;
}

FRESULT FileWriter::closeWriter() {
	if (memoryBased) {
		if (writeClusterBuffer && fileWriteBufferCurrentPos < bufferSize) {
			writeClusterBuffer[fileWriteBufferCurrentPos] = 0;
			return FRESULT::FR_OK;
		}
		else {
			return FRESULT::FR_INT_ERR;
		}
	}
	return f_close(&writeFIL);
}

void FileWriter::writeBlock(uint8_t* block, uint32_t size) {
	for (uint32_t ix = 0; ix < size; ++ix) {
		writeByte(block[ix]);
	}
}

extern "C" void routineForSD(void);

void FileWriter::writeByte(int8_t b) {

	if (!writeClusterBuffer) {
		fileAccessFailedDuringWrite = true;
		return;
	}

	if (fileWriteBufferCurrentPos == bufferSize) {
		if (!memoryBased && !fileAccessFailedDuringWrite) {
			Error error = writeBufferToFile();
			if (error != Error::NONE) {
				fileAccessFailedDuringWrite = true;
				return;
			}
		}
		if (memoryBased) {
			fileAccessFailedDuringWrite = true;
			return;
		}
		fileWriteBufferCurrentPos = 0;
	}

	writeClusterBuffer[fileWriteBufferCurrentPos] = b;
	fileWriteBufferCurrentPos++;

	// Ensure we do some of the audio routine once in a while
	if (callRoutines && !(fileWriteBufferCurrentPos & 0b11111111)) {
		routineForSD();
	}
}
void FileWriter::writeChars(char const* output) {
	while (*output) {
		writeByte(*output);
		output++;
	}
}

Error FileWriter::writeBufferToFile() {
	if (!writeClusterBuffer) {
		return Error::INSUFFICIENT_RAM;
	}
	UINT bytesWritten;
	FRESULT result = f_write(&writeFIL, writeClusterBuffer, fileWriteBufferCurrentPos, &bytesWritten);
	if (result != FR_OK || bytesWritten != fileWriteBufferCurrentPos) {
		return Error::SD_CARD;
	}

	fileTotalBytesWritten += fileWriteBufferCurrentPos;

	return Error::NONE;
}

// Returns Error::WRITE_FAIL on any error, including errors while writing
Error FileWriter::closeAfterWriting(char const* path, char const* beginningString, char const* endString) {

	if (fileAccessFailedDuringWrite) {
		return Error::WRITE_FAIL; // Calling f_close if this is false might be dangerous - if access has failed, we
		                          // don't want it to flush any data to the card or anything
	}
	if (memoryBased)
		return Error::NONE;
	Error error = writeBufferToFile();
	if (error != Error::NONE) {
		return Error::WRITE_FAIL;
	}

	FRESULT result = closeWriter();
	if (result) {
		return Error::WRITE_FAIL;
	}

	// Read-back verification needs a path to reopen the file
	if (!path) {
		return Error::NONE;
	}

	result = f_open(&writeFIL, path, FA_READ);
	if (result) {
		return Error::WRITE_FAIL;
	}

	error = verifyWrittenFile(beginningString, endString);

	result = closeWriter();
	if (result && error == Error::NONE) {
		error = Error::WRITE_FAIL;
	}

	return error;
}

// Expects writeFIL to be open for reading; leaves closing it to the caller
Error FileWriter::verifyWrittenFile(char const* beginningString, char const* endString) {
	if (f_size(&writeFIL) != fileTotalBytesWritten) {
		return Error::WRITE_FAIL;
	}

	UINT dontCare;

	if (beginningString) {
		int32_t length = strlen(beginningString);
		if (f_read(&writeFIL, miscStringBuffer, length, &dontCare)) {
			return Error::WRITE_FAIL;
		}
		if (memcmp(miscStringBuffer, beginningString, length)) {
			return Error::WRITE_FAIL;
		}
	}

	if (endString) {
		int32_t length = strlen(endString);
		if (f_lseek(&writeFIL, fileTotalBytesWritten - length)) {
			return Error::WRITE_FAIL;
		}
		if (f_read(&writeFIL, miscStringBuffer, length, &dontCare)) {
			return Error::WRITE_FAIL;
		}
		if (memcmp(miscStringBuffer, endString, length)) {
			return Error::WRITE_FAIL;
		}
	}

	return Error::NONE;
}
