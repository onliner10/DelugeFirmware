/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/favourite/favourite_manager.h"
#include "hid/display/display.h"
#include "lib/printf.h"
#include "util/exceptions.h"
#include <cstdint>
#include <string.h>

FavouritesManager favouritesManager{};

FavouritesManager::FavouritesManager() {
	resetFavourites();
}

FavouritesManager::~FavouritesManager() {
	if (!currentCategory.empty()) {
		saveFavouriteBank();
	}
}
void FavouritesManager::close() {
	if (unsavedChanges) {
		saveFavouriteBank();
	}
	resetFavourites();
	currentCategory.clear();
	currentFavouriteNumber = std::nullopt;
	return;
}

void FavouritesManager::resetFavourites() {
	favourites.clear();
	favourites.resize(kNumFavourites);
	for (uint8_t i = 0; i < kNumFavourites; i++) {
		favourites[i].position = i;
	}
}

void FavouritesManager::setCategory(const std::string& category) {
	if (unsavedChanges && !currentCategory.empty()) {
		saveFavouriteBank();
	}
	currentCategory = category;
	currentBankNumber = 0;
	currentFavouriteNumber = std::nullopt;
	loadFavouritesBank();
}

FavouritesManager::FilePath FavouritesManager::getFilenameForSave() const {
	FilePath path;
	snprintf(path.chars, sizeof(path.chars), "SETTINGS/FAVOURITES/%s_Bank%u.xml", currentCategory.c_str(),
	         static_cast<unsigned>(currentBankNumber));
	return path;
}

void FavouritesManager::loadFavouritesBank() {
	resetFavourites();
	FilePath filePath = getFilenameForSave();
	FilePointer fileToLoad{};
	bool fileExists = StorageManager::fileExists(filePath.chars, &fileToLoad);
	if (!fileExists) {
		// Create an empty bank and keep the in-memory defaults.
		saveFavouriteBank();
		return;
	}
	String path;
	if (path.set(filePath.chars) != Error::NONE) {
		return; // Out of RAM: no favourites shown this time
	}
	Error error = StorageManager::loadFavouriteFile(&fileToLoad, &path);
	if (error != Error::NONE) {
		resetFavourites();
	}
}

Error FavouritesManager::loadFavouritesFromFile(Deserializer& reader) {
	reader.match('{');
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "favourite")) {
			int32_t position = -1;
			String fileName;
			bool fileNameLost = false;
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "position")) {
					position = reader.readTagOrAttributeValueInt();
					if (position >= 0 && position < kNumFavourites) {
						favourites[position].position = position;
					}
					else {
						position = -1;
					}
				}
				else if (!strcmp(tagName, "colour")) {
					int32_t colour = reader.readTagOrAttributeValueInt();
					if (position >= 0) {
						favourites[position].colour = static_cast<uint8_t>(colour);
					}
				}
				else if (!strcmp(tagName, "instrumentPresetFolder")) {
					if (reader.readTagOrAttributeValueString(&fileName) == Error::INSUFFICIENT_RAM) {
						fileNameLost = true;
					}
					else if (position >= 0) {
						try {
							favourites[position].filename = fileName.get();
						} catch (deluge::exception) {
							fileNameLost = true; // Out of RAM for the copy
						}
					}
				}
				reader.exitTag(tagName); // Also skips the contents of any unknown attribute / child tag
			}
			reader.exitTag("favourite");
			// Leave the slot empty rather than keep a favourite pointing at no (or a truncated) preset
			if (fileNameLost && position >= 0) {
				favourites[position].colour = std::nullopt;
				favourites[position].filename.clear();
			}
		}
		else {
			reader.exitTag(tagName);
		}
	}
	return Error::NONE;
}

void FavouritesManager::saveFavouriteBank() const {
	if (currentCategory.empty() || favourites.empty()) {
		return;
	}

	FilePath filePath = getFilenameForSave();
	String pathDuringWrite;
	Error error = StorageManager::createXMLFileForSafeOverwrite(filePath.chars, smSerializer, true, &pathDuringWrite);
	if (error != Error::NONE) {
		display->removeWorkingAnimation();
		display->displayError(error);
		return;
	}

	Serializer& writer = GetSerializer();

	writer.writeArrayStart("favourites");
	for (const auto& fav : favourites) {
		if (fav.colour.has_value()) {
			writer.writeOpeningTagBeginning("favourite");
			writer.writeAttribute("position", fav.position);
			writer.writeAttribute("colour", fav.colour.value());
			writer.writeAttribute("instrumentPresetFolder", fav.filename.c_str());
			writer.closeTag();
		}
	}
	writer.writeArrayEnding("favourites");
	error = writer.closeFileAfterWriting(pathDuringWrite.get());
	error = StorageManager::finishSafeOverwrite(error, pathDuringWrite.get(), filePath.chars);
	if (error == Error::NONE) {
		unsavedChanges = false;
	}
}

void FavouritesManager::selectFavouritesBank(uint8_t bankNumber) {
	if (bankNumber > 15)
		return;
	if (unsavedChanges) {
		saveFavouriteBank();
	}
	currentBankNumber = bankNumber;
	currentFavouriteNumber = std::nullopt;
	loadFavouritesBank();
}

void FavouritesManager::setFavourite(uint8_t position, uint8_t colour, const std::string& filename) {
	if (position >= kNumFavourites)
		return;
	if (favourites.size() <= position) {
		favourites.resize(kNumFavourites);
	}
	try {
		favourites[position] = Favourite(position, static_cast<uint8_t>(colour), filename);
	} catch (deluge::exception) {
		return; // Out of RAM for the filename: the pad stays as it was
	}
	currentFavouriteNumber = position;
	saveFavouriteBank();
}

void FavouritesManager::unsetFavourite(uint8_t position) {
	if (position >= kNumFavourites)
		return;
	currentFavouriteNumber = position;
	favourites[position] = Favourite(position, std::nullopt, "");
	saveFavouriteBank();
}

bool FavouritesManager::isEmpty(uint8_t position) const {
	if (position >= kNumFavourites || favourites.size() <= position)
		return true;
	return !favourites[position].colour.has_value();
}

std::array<std::optional<uint8_t>, kNumFavourites> FavouritesManager::getFavouriteColours() const {
	std::array<std::optional<uint8_t>, kNumFavourites> colours{};
	for (uint8_t i = 0; i < kNumFavourites && i < favourites.size(); i++) {
		colours[i] = favourites[i].colour;
	}
	return colours; // Copy elision makes this efficient
}

void FavouritesManager::changeColour(uint8_t position, int32_t offset) {
	if (position < kNumFavourites && favourites.size() > position && favourites[position].colour.has_value()) {
		favourites[position].colour =
		    ((favourites[position].colour.value() + offset) % kNumFavourites + kNumFavourites) % kNumFavourites;
		unsavedChanges = true;
		return;
	}
	return;
}

const std::string& FavouritesManager::getFavouriteFilename(uint8_t position) {
	static const std::string emptyString = ""; // Safe default value
	currentFavouriteNumber = position;
	if (position >= kNumFavourites || favourites.size() <= position || !favourites[position].colour.has_value()) {
		return emptyString; // Return a reference to an empty string instead of nullptr
	}
	return favourites[position].filename;
}
