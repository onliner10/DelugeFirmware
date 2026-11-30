#include "CppUTest/TestHarness.h"
#include "storage/DX7Cartridge.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

void assertPatchInBounds(std::span<const uint8_t> patch) {
	CHECK_TRUE(patch.size() >= 155);
	for (size_t op = 0; op < 6; ++op) {
		const uint8_t* p = &patch[op * 21];
		for (size_t i = 0; i < 11; ++i) {
			CHECK_TRUE(p[i] <= 99);
		}
		CHECK_TRUE(p[11] <= 3);
		CHECK_TRUE(p[12] <= 3);
		CHECK_TRUE(p[13] <= 7);
		CHECK_TRUE(p[14] <= 3);
		CHECK_TRUE(p[15] <= 7);
		CHECK_TRUE(p[16] <= 99);
		CHECK_TRUE(p[17] <= 1);
		CHECK_TRUE(p[18] <= 31);
		CHECK_TRUE(p[19] <= 99);
		CHECK_TRUE(p[20] <= 14);
	}
	for (size_t i = 0; i < 8; ++i) {
		CHECK_TRUE(patch[126 + i] <= 99);
	}
	CHECK_TRUE(patch[134] <= 31); // algorithm
	CHECK_TRUE(patch[135] <= 7);  // feedback
	CHECK_TRUE(patch[136] <= 1);  // osc key sync
	CHECK_TRUE(patch[137] <= 99); // lfo speed
	CHECK_TRUE(patch[138] <= 99); // lfo delay (prevents negative shift UB)
	CHECK_TRUE(patch[139] <= 99);
	CHECK_TRUE(patch[140] <= 99);
	CHECK_TRUE(patch[141] <= 1);
	CHECK_TRUE(patch[142] <= 5);
	CHECK_TRUE(patch[143] <= 7);
	CHECK_TRUE(patch[144] <= 48);
	for (size_t i = 0; i < 10; ++i) {
		CHECK_TRUE(patch[145 + i] <= 127);
	}
}

uint32_t xorshift32(uint32_t& state) {
	uint32_t x = state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	state = x;
	return x;
}

} // namespace

TEST_GROUP(DX7CartridgeTests){};

TEST(DX7CartridgeTests, SingleVoiceSysexSanitizesOutOfRangeFields) {
	std::array<std::byte, kSmallSysexSize> syx{};
	syx[0] = std::byte{0xF0};
	syx[1] = std::byte{67};
	syx[2] = std::byte{0};
	syx[3] = std::byte{0}; // single voice
	syx[4] = std::byte{0x01};
	syx[5] = std::byte{0x1B};
	// Fill voice payload with out-of-range bytes (including algorithm = 0x7F, lfo delay = 0x7F)
	for (size_t i = 6; i < 6 + 155; ++i) {
		syx[i] = std::byte{0x7F};
	}
	syx[161] = sysexChecksum({&syx[6], 155});
	syx[162] = std::byte{0xF7};

	DX7Cartridge cart;
	auto err = cart.load(syx);
	CHECK_EQUAL(static_cast<int>(deluge::l10n::String::EMPTY_STRING), static_cast<int>(err));
	CHECK_FALSE(cart.isCartridge());
	CHECK_EQUAL(1, cart.numPatches());

	std::array<uint8_t, 156> unpacked{};
	cart.unpackProgram(unpacked, 0);
	assertPatchInBounds(unpacked);
}

TEST(DX7CartridgeTests, SanitizeUnpackedPatchClampsAllFields) {
	std::array<uint8_t, 156> patch{};
	std::memset(patch.data(), 0xFF, patch.size());
	DX7Cartridge::sanitizeUnpackedPatch(std::span<uint8_t, kDx7VoiceParamCount>{patch.data(), kDx7VoiceParamCount});
	assertPatchInBounds(patch);
}

TEST(DX7CartridgeTests, RejectsTruncatedAndMalformedBuffers) {
	DX7Cartridge cart;
	std::array<std::byte, 5> tiny{};
	CHECK_TRUE(cart.load(tiny) != deluge::l10n::String::EMPTY_STRING);

	std::array<std::byte, 200> noEnd{};
	noEnd[0] = std::byte{0xF0};
	CHECK_TRUE(cart.load(noEnd) != deluge::l10n::String::EMPTY_STRING);

	std::array<std::byte, 100> rawTooShort{};
	rawTooShort[0] = std::byte{0x01};
	CHECK_TRUE(cart.load(rawTooShort) != deluge::l10n::String::EMPTY_STRING);

	// 163-byte message with cartridge format byte (9) must be rejected instead of reading 32 uninitialized patches
	std::array<std::byte, kSmallSysexSize> mismatch{};
	mismatch[0] = std::byte{0xF0};
	mismatch[1] = std::byte{67};
	mismatch[3] = std::byte{9};
	mismatch[161] = sysexChecksum({&mismatch[6], 155});
	mismatch[162] = std::byte{0xF7};
	CHECK_EQUAL(static_cast<int>(deluge::l10n::String::STRING_FOR_DX_ERROR_SYSEX_ID),
	            static_cast<int>(cart.load(mismatch)));
}

TEST(DX7CartridgeTests, FuzzRandomSingleVoiceAndCartridgeInputs) {
	uint32_t rng = 0xC0FFEE42u;
	DX7Cartridge cart;
	std::array<uint8_t, 156> unpacked{};

	// Fuzz 250 random single-voice sysex messages (valid checksum, arbitrary payload)
	std::array<std::byte, kSmallSysexSize> single{};
	single[0] = std::byte{0xF0};
	single[1] = std::byte{67};
	single[3] = std::byte{0};
	single[162] = std::byte{0xF7};
	for (int iter = 0; iter < 250; ++iter) {
		for (size_t i = 6; i < 6 + 155; ++i) {
			uint8_t b = static_cast<uint8_t>(xorshift32(rng) & 0xFF);
			if (b == 0xF7) {
				b = 0xFE;
			}
			single[i] = static_cast<std::byte>(b);
		}
		single[161] = sysexChecksum({&single[6], 155});
		auto err = cart.load(single);
		CHECK_EQUAL(static_cast<int>(deluge::l10n::String::EMPTY_STRING), static_cast<int>(err));
		cart.unpackProgram(unpacked, 0);
		assertPatchInBounds(unpacked);
	}

	// Fuzz 32 random 32-voice cartridges (1024 unpacked voices)
	std::array<std::byte, kSysexSize> bulk{};
	bulk[0] = std::byte{0xF0};
	bulk[1] = std::byte{67};
	bulk[3] = std::byte{9};
	bulk[4103] = std::byte{0xF7};
	for (int iter = 0; iter < 32; ++iter) {
		for (size_t i = 6; i < 6 + 4096; ++i) {
			uint8_t b = static_cast<uint8_t>(xorshift32(rng) & 0xFF);
			if (b == 0xF7) {
				b = 0xFE;
			}
			bulk[i] = static_cast<std::byte>(b);
		}
		bulk[4102] = sysexChecksum({&bulk[6], 4096});
		auto err = cart.load(bulk);
		CHECK_EQUAL(static_cast<int>(deluge::l10n::String::EMPTY_STRING), static_cast<int>(err));
		for (size_t v = 0; v < 32; ++v) {
			cart.unpackProgram(unpacked, v);
			assertPatchInBounds(unpacked);
		}
	}
}
