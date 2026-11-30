#include "storage/DX7Cartridge.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
	DX7Cartridge cart;
	std::vector<std::byte> buf(size);
	if (size > 0) {
		std::memcpy(buf.data(), data, size);
	}
	if (cart.load(buf) == deluge::l10n::String::EMPTY_STRING) {
		char names[32][11]{};
		cart.getProgramNames(names);
		std::array<uint8_t, 156> unpacked{};
		for (int i = 0; i < cart.numPatches(); ++i) {
			cart.unpackProgram(unpacked, static_cast<size_t>(i));
			assert(unpacked[134] <= 31); // algorithm
			assert(unpacked[138] <= 99); // lfo delay
		}
	}

	if (size >= 155) {
		std::array<uint8_t, kDx7VoiceParamCount> raw{};
		std::memcpy(raw.data(), data, kDx7VoiceParamCount);
		DX7Cartridge::sanitizeUnpackedPatch(raw);
		assert(raw[134] <= 31);
		assert(raw[138] <= 99);
	}
	return 0;
}
