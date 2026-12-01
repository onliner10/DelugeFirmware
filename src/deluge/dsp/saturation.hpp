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

#include "util/functions.h"
#include "util/lookuptables/lookuptables.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace deluge::dsp {

namespace detail {
/// The 32 bits at a 2-byte aligned table address, {t[x], t[x + 1]}, for a NEON lane load. The firmware runs
/// with alignment checking off.
inline uint32_t const* tablePairAt(int16_t const* address) {
	return reinterpret_cast<uint32_t const*>(address); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
}
} // namespace detail

/// The per-sample antialiased tanh saturation, applied in place to a block: what calling
/// getTanHAntialiased(sample, &lastWorkingValues[channel], saturationAmount) << shiftAmount on every sample does.
/// The buffer holds kNumChannels interleaved channels, each carrying its own working value in lastWorkingValues.
template <size_t kNumChannels>
inline void saturateTanHAntialiasedScalar(int32_t* buffer, size_t count, uint32_t* lastWorkingValues,
                                          uint32_t saturationAmount, int32_t shiftAmount,
                                          int16_t const* tableStart = &tanH2d[0][0]) {
	for (size_t i = 0; i < count; i++) {
		buffer[i] = getTanHAntialiased(buffer[i], &lastWorkingValues[i % kNumChannels], saturationAmount, tableStart)
		            << shiftAmount;
	}
}

/// Same output as saturateTanHAntialiasedScalar(), bit for bit, four samples at a time.
///
/// Each output depends only on its own input and on the previous *input* working value of its channel, which
/// is kNumChannels samples back in the interleaved buffer, so 4 samples are independent. Two passes:
///  1. NEON: replace every input with its working value, (ssat(x, 32 - s) << s) ^ 0x80000000. A saturating
///     shift saturates to INT32_MAX rather than to (2^(31-s) - 1) << s, so its low s bits get cleared.
///  2. The table index of each sample is read from the buffer with plain core loads (moving NEON lanes to core
///     registers stalls the Cortex-A9), each {t[x], t[x+1]} pair is gathered as one 32-bit lane (2-byte aligned
///     only: the firmware runs with alignment checking off), and the interpolation runs in NEON. The working
///     values of the previous 4 samples are carried in registers, since their slots are already overwritten.
///
/// Only valid while signed_saturate_operand_unknown() saturates to exactly 32 - saturationAmount bits, i.e.
/// saturationAmount 1..20 (Sound uses 6..20). Anything else runs the scalar code.
template <size_t kNumChannels>
/// tableStart: any 65 x 129 table laid out like tanH2d (see dsp/saturation_curves.h); tanH2d by default.
inline void saturateTanHAntialiased(int32_t* buffer, size_t count, uint32_t* lastWorkingValues,
                                    uint32_t saturationAmount, int32_t shiftAmount,
                                    int16_t const* tableStart = &tanH2d[0][0]) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);

	if (saturationAmount < 1 || saturationAmount > 20) [[unlikely]] {
		saturateTanHAntialiasedScalar<kNumChannels>(buffer, count, lastWorkingValues, saturationAmount, shiftAmount,
		                                            tableStart);
		return;
	}

	size_t const vector_count = count & ~size_t{3};

	// Pass 1: working values
	{
		int32x4_t const shift = vdupq_n_s32(static_cast<int32_t>(saturationAmount));
		uint32x4_t const low_bits = vdupq_n_u32((1u << saturationAmount) - 1);
		uint32x4_t const sign_bit = vdupq_n_u32(2147483648u);
		for (size_t i = 0; i < vector_count; i += 4) {
			uint32x4_t saturated = vreinterpretq_u32_s32(vqshlq_s32(vld1q_s32(&buffer[i]), shift));
			vst1q_s32(&buffer[i], vreinterpretq_s32_u32(veorq_u32(vbicq_u32(saturated, low_bits), sign_bit)));
		}
	}

	// Pass 2: the 2d table lookup, as in interpolateTableSigned2d(workingValue, lastWorkingValue, 32, 32,
	// tanH2d, 7, 6) >> (saturationAmount + 1), then << shiftAmount
	{
		constexpr size_t row_length = sizeof(tanH2d[0]) / sizeof(tanH2d[0][0]);
		int16_t const* const table = tableStart;
		int32x4_t const final_right_shift = vdupq_n_s32(-static_cast<int32_t>(saturationAmount + 1));
		int32x4_t const final_left_shift = vdupq_n_s32(shiftAmount);
		int32x4_t const max_strength = vdupq_n_s32(2147483647);

		// The working values kNumChannels samples back, as a vector (its last kNumChannels lanes) and as scalars
		std::array<uint32_t, kNumChannels> carried{};
		uint32x4_t carried_vector = vdupq_n_u32(lastWorkingValues[0]);
		for (size_t c = 0; c < kNumChannels; c++) {
			carried[c] = lastWorkingValues[c];
		}
		if constexpr (kNumChannels == 2) {
			carried_vector = vsetq_lane_u32(lastWorkingValues[1], carried_vector, 3);
		}

		for (size_t i = 0; i < vector_count; i += 4) {
			auto const w0 = static_cast<uint32_t>(buffer[i]);
			auto const w1 = static_cast<uint32_t>(buffer[i + 1]);
			auto const w2 = static_cast<uint32_t>(buffer[i + 2]);
			auto const w3 = static_cast<uint32_t>(buffer[i + 3]);
			// The previous working value of each of the 4 samples
			uint32_t const p0 = carried[0];
			uint32_t const p1 = (kNumChannels == 1) ? w0 : carried[kNumChannels - 1];
			uint32_t const p2 = (kNumChannels == 1) ? w1 : w0;
			uint32_t const p3 = (kNumChannels == 1) ? w2 : w1;

			// Address of t[y][x]; t[y + 1][x] is one row further on
			auto address = [table](uint32_t workingValue, uint32_t previous) {
				return table + ((previous >> 26) * row_length) + (workingValue >> 25);
			};
			int16_t const* a0 = address(w0, p0);
			int16_t const* a1 = address(w1, p1);
			int16_t const* a2 = address(w2, p2);
			int16_t const* a3 = address(w3, p3);

			// {t[x] in the low half, t[x + 1] in the high half} for row y and row y + 1
			uint32x4_t pairs1 = vld1q_dup_u32(detail::tablePairAt(a0));
			pairs1 = vld1q_lane_u32(detail::tablePairAt(a1), pairs1, 1);
			pairs1 = vld1q_lane_u32(detail::tablePairAt(a2), pairs1, 2);
			pairs1 = vld1q_lane_u32(detail::tablePairAt(a3), pairs1, 3);
			uint32x4_t pairs2 = vld1q_dup_u32(detail::tablePairAt(a0 + row_length));
			pairs2 = vld1q_lane_u32(detail::tablePairAt(a1 + row_length), pairs2, 1);
			pairs2 = vld1q_lane_u32(detail::tablePairAt(a2 + row_length), pairs2, 2);
			pairs2 = vld1q_lane_u32(detail::tablePairAt(a3 + row_length), pairs2, 3);

			uint32x4_t const working = vreinterpretq_u32_s32(vld1q_s32(&buffer[i]));
			uint32x4_t const previous = vextq_u32(carried_vector, working, 4 - kNumChannels);

			// Along x: t[x] * (65536 - f) + t[x + 1] * f == (t[x] << 16) + (t[x + 1] - t[x]) * f, mod 2^32,
			// and the true value fits in an int32
			int32x4_t const fraction = vreinterpretq_s32_u32(vmovl_u16(vshrn_n_u32(working, 9)));
			int16x4_t const low1 = vmovn_s32(vreinterpretq_s32_u32(pairs1));
			int16x4_t const high1 = vshrn_n_s32(vreinterpretq_s32_u32(pairs1), 16);
			int32x4_t const value1 = vmlaq_s32(vshll_n_s16(low1, 16), vsubl_s16(high1, low1), fraction);
			int16x4_t const low2 = vmovn_s32(vreinterpretq_s32_u32(pairs2));
			int16x4_t const high2 = vshrn_n_s32(vreinterpretq_s32_u32(pairs2), 16);
			int32x4_t const value2 = vmlaq_s32(vshll_n_s16(low2, 16), vsubl_s16(high2, low2), fraction);

			// Along y: strength2 = (previous << 5) & INT32_MAX, strength1 = INT32_MAX - strength2.
			// smmul(a, b) == vqdmulh(a, b) >> 1 (floor of a floor), with no saturation as the strengths are never
			// INT32_MIN. (Strength first: SIMDe's host vqdmulh, which the spec runs, wrongly saturates when its
			// first operand is INT32_MIN, as a value can be.)
			int32x4_t const strength2 = vreinterpretq_s32_u32(vshrq_n_u32(vshlq_n_u32(previous, 6), 1));
			int32x4_t const strength1 = vsubq_s32(max_strength, strength2);
			int32x4_t result = vshrq_n_s32(vqdmulhq_s32(strength1, value1), 1);
			result = vsraq_n_s32(result, vqdmulhq_s32(strength2, value2), 1);
			result = vshlq_s32(vshlq_s32(result, final_right_shift), final_left_shift);
			vst1q_s32(&buffer[i], result);

			carried_vector = working;
			if constexpr (kNumChannels == 1) {
				carried[0] = w3;
			}
			else {
				carried[0] = w2;
				carried[1] = w3;
			}
		}

		for (size_t c = 0; c < kNumChannels; c++) {
			lastWorkingValues[c] = carried[c];
		}
	}

	// The last 1-3 samples
	saturateTanHAntialiasedScalar<kNumChannels>(&buffer[vector_count], count - vector_count, lastWorkingValues,
	                                            saturationAmount, shiftAmount, tableStart);
}

/// The saturators above return the curve averaged over the last two inputs (first-order antiderivative
/// antialiasing). Where the curve is straight that is (x[n] + x[n-1]) / 2, which takes the treble down at any
/// amount: -2.4 dB at 10 kHz, -6.3 at 15 kHz, -16.7 at 20 kHz. This linear-phase 3-tap FIR, [-1/8, 5/4, -1/8], one
/// sample late, puts most of it back: -0.7 / -1.5 / -3.5 dB at 10 / 12 / 15 kHz, with no boost anywhere. Against an
/// 8x oversampled saturator of the same curve it halves the harmonic level error, with peaks at most ~0.7 dB above
/// that one's and aliases ~2 dB up (the averaging had been taking them down too).
///
/// y[n] = x[n-1] + ((x[n-1] - x[n-2]) + (x[n-1] - x[n])) / 8, per channel, saturating (so DC passes unchanged even at
/// full scale). history: the last 4 input samples of the interleaved buffer, oldest first (zeros to start from
/// silence); a mono buffer uses only the last 2.
constexpr int32_t kSaturationTrebleShift = 3;

namespace detail {
[[gnu::always_inline]] inline int32_t clampToInt32(int64_t x) {
	return static_cast<int32_t>(std::clamp<int64_t>(x, INT32_MIN, INT32_MAX));
}
} // namespace detail

/// One sample, history updated: the scalar reference for compensateSaturationTreble()
template <size_t kNumChannels>
[[gnu::always_inline]] inline int32_t compensateSaturationTrebleSample(int32_t x, std::array<int32_t, 4>& history) {
	int32_t const x1 = history[4 - kNumChannels];
	int32_t const x0 = history[4 - (2 * kNumChannels)];
	int32_t const edge =
	    detail::clampToInt32(int64_t{detail::clampToInt32(int64_t{x1} - x0)} + detail::clampToInt32(int64_t{x1} - x));
	history = {history[1], history[2], history[3], x};
	return detail::clampToInt32(int64_t{x1} + (edge >> kSaturationTrebleShift));
}

template <size_t kNumChannels>
inline void compensateSaturationTrebleScalar(int32_t* buffer, size_t count, std::array<int32_t, 4>& history) {
	for (size_t i = 0; i < count; i++) {
		buffer[i] = compensateSaturationTrebleSample<kNumChannels>(buffer[i], history);
	}
}

/// Same output as compensateSaturationTrebleScalar(), bit for bit, four samples at a time
template <size_t kNumChannels>
inline void compensateSaturationTreble(int32_t* buffer, size_t count, std::array<int32_t, 4>& history) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	size_t const vector_count = count & ~size_t{3};
	if (vector_count != 0) {
		// The 4 inputs before the current 4, carried in a register: the buffer is overwritten as it goes
		int32x4_t previous = vld1q_s32(history.data());
		for (size_t i = 0; i < vector_count; i += 4) {
			int32x4_t const x = vld1q_s32(&buffer[i]);
			int32x4_t const x1 = vextq_s32(previous, x, 4 - kNumChannels);
			int32x4_t const x0 = (kNumChannels == 2) ? previous : vextq_s32(previous, x, 2);
			int32x4_t const edge = vqaddq_s32(vqsubq_s32(x1, x0), vqsubq_s32(x1, x));
			vst1q_s32(&buffer[i], vqaddq_s32(x1, vshrq_n_s32(edge, kSaturationTrebleShift)));
			previous = x;
		}
		vst1q_s32(history.data(), previous);
	}
	compensateSaturationTrebleScalar<kNumChannels>(&buffer[vector_count], count - vector_count, history);
}

/// Per-channel state for saturation conditioning: DC blocking (for asymmetric curves like TUBE/DIODE/TAPE),
/// complementary 1-pole bass pre/de-emphasis + split-band dynamic HF compression (for TAPE), and a linked stereo
/// Q31 envelope (shared between TUBE dynamic bias shift and TAPE HF self-erasure). Zero is silence.
struct SaturationPostState {
	std::array<int32_t, 2> dc{};
	std::array<int32_t, 2> pre{};
	std::array<int32_t, 2> de{};
	std::array<int32_t, 2> hfLow{}; ///< 1-pole ~5.1 kHz split filter state for TAPE HF compression
	int32_t env{0};                 ///< Linked stereo Q31 envelope (0..INT32_MAX, normalized to saturator rail)

	void reset() {
		dc.fill(0);
		pre.fill(0);
		de.fill(0);
		hfLow.fill(0);
		env = 0;
	}
};

/// Constants for TUBE dynamic bias shift (sub-block linked stereo envelope, Q31 normalized to rail = 2^(31-tanhShift))
constexpr int32_t kTubeBiasThreshold = INT32_MAX / 24; ///< ~4.2% of rail: quiet signals stay exact unity linear
constexpr int32_t kTubeEnvAttackShift = 9;             ///< ~512 frames (~11.6 ms at 44.1 kHz)
constexpr int32_t kTubeEnvReleaseShift = 12;           ///< ~4096 frames (~92.9 ms at 44.1 kHz)

/// Constants for TAPE split-band dynamic HF compression (~5.1 kHz 1-pole shelf, Q31 normalized to rail)
constexpr int32_t kTapeHFThreshold = INT32_MAX / 20; ///< ~5% of rail: quiet highs stay untouched
constexpr int32_t kTapeMaxHFAtten = static_cast<int32_t>(0.85 * 2147483647.0); ///< k_max = 0.425 (-5.6 dB @ 10 kHz)
constexpr int32_t kTapeHFAttackShift = 4;                                      ///< ~16 frames (~0.36 ms at 44.1 kHz)
constexpr int32_t kTapeHFReleaseShift = 9;                                     ///< ~512 frames (~11.6 ms at 44.1 kHz)

namespace detail {
/// Unsigned magnitude of an int32_t without signed-overflow UB at INT32_MIN.
[[gnu::always_inline]] inline uint32_t absU32(int32_t x) {
	return (x < 0) ? (0u - static_cast<uint32_t>(x)) : static_cast<uint32_t>(x);
}

/// Saturating shift-left of an unsigned magnitude into Q31 [0, INT32_MAX] relative to rail = 2^(31 - shift).
[[gnu::always_inline]] inline int32_t normalizeAbsToRailQ31(uint32_t mag, uint32_t shift) {
	if (shift >= 31) [[unlikely]] {
		return (mag != 0) ? INT32_MAX : 0;
	}
	uint32_t const limit = static_cast<uint32_t>(INT32_MAX) >> shift;
	return (mag >= limit) ? INT32_MAX : static_cast<int32_t>(mag << shift);
}

/// Saturating addition of a linearly ramped offset across `frames` frames (from startVal at frame -1 to endVal at
/// frame frames - 1), preserving C0 continuity across sub-block boundaries.
template <size_t kNumChannels>
inline void addLinearRamp(int32_t* buffer, size_t frames, int32_t startVal, int32_t endVal) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	size_t const samples = frames * kNumChannels;
	if (startVal == endVal) {
		if (startVal == 0) {
			return;
		}
		int32x4_t const v = vdupq_n_s32(startVal);
		size_t const vecCount = samples & ~size_t{3};
		for (size_t i = 0; i < vecCount; i += 4) {
			vst1q_s32(&buffer[i], vqaddq_s32(vld1q_s32(&buffer[i]), v));
		}
		for (size_t i = vecCount; i < samples; i++) {
			buffer[i] = clampToInt32(int64_t{buffer[i]} + startVal);
		}
		return;
	}

	int64_t const delta = int64_t{endVal} - startVal;
	if (frames == 16) [[likely]] {
		for (size_t f = 0; f < 16; f++) {
			int32_t const val = startVal + static_cast<int32_t>((delta * static_cast<int64_t>(f + 1)) >> 4);
			if constexpr (kNumChannels == 1) {
				buffer[f] = clampToInt32(int64_t{buffer[f]} + val);
			}
			else {
				buffer[f * 2] = clampToInt32(int64_t{buffer[f * 2]} + val);
				buffer[(f * 2) + 1] = clampToInt32(int64_t{buffer[(f * 2) + 1]} + val);
			}
		}
		return;
	}

	auto const denom = static_cast<int64_t>(frames);
	for (size_t f = 0; f < frames; f++) {
		int32_t const val = startVal + static_cast<int32_t>((delta * static_cast<int64_t>(f + 1)) / denom);
		if constexpr (kNumChannels == 1) {
			buffer[f] = clampToInt32(int64_t{buffer[f]} + val);
		}
		else {
			buffer[f * 2] = clampToInt32(int64_t{buffer[f * 2]} + val);
			buffer[(f * 2) + 1] = clampToInt32(int64_t{buffer[(f * 2) + 1]} + val);
		}
	}
}
} // namespace detail

/// One-pole DC blocker (~3.4 Hz at 44.1 kHz) per channel, overflow-safe at full scale and settling exactly to 0.
constexpr int32_t kSaturationDCShift = 11;

template <size_t kNumChannels>
inline void removeSaturationDC(int32_t* buffer, size_t count, std::array<int32_t, 2>& state) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	if constexpr (kNumChannels == 1) {
		int32_t s = state[0];
		for (size_t i = 0; i < count; i++) {
			int64_t const diff = int64_t{buffer[i]} - s;
			buffer[i] = detail::clampToInt32(diff);
			s += static_cast<int32_t>((diff >> kSaturationDCShift) + (diff > 0));
		}
		state[0] = s;
	}
	else {
		int32_t sL = state[0];
		int32_t sR = state[1];
		size_t i = 0;
		for (; i + 1 < count; i += 2) {
			int64_t const diffL = int64_t{buffer[i]} - sL;
			buffer[i] = detail::clampToInt32(diffL);
			sL += static_cast<int32_t>((diffL >> kSaturationDCShift) + (diffL > 0));

			int64_t const diffR = int64_t{buffer[i + 1]} - sR;
			buffer[i + 1] = detail::clampToInt32(diffR);
			sR += static_cast<int32_t>((diffR >> kSaturationDCShift) + (diffR > 0));
		}
		if (i < count) {
			int64_t const diffL = int64_t{buffer[i]} - sL;
			buffer[i] = detail::clampToInt32(diffL);
			sL += static_cast<int32_t>((diffL >> kSaturationDCShift) + (diffL > 0));
		}
		state[0] = sL;
		state[1] = sR;
	}
}

/// Complementary 1-pole bass pre-emphasis (~110 Hz, -6 dB below corner) and exact inverse de-emphasis (+6 dB below
/// corner). Zero multiplies: just shifts and saturating adds. Without clipping in between, de(pre(x)) == x bit-for-bit.
/// With clipping in between, sub-bass hits the shaper 6 dB cleaner (preventing low-end IMD mud) and is restored after.
constexpr int32_t kTapeEmphasisShift = 6;

template <size_t kNumChannels>
inline void applyTapePreEmphasis(int32_t* buffer, size_t count, std::array<int32_t, 2>& state) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	if constexpr (kNumChannels == 1) {
		int32_t s = state[0];
		for (size_t i = 0; i < count; i++) {
			int32_t const x = buffer[i];
			int64_t const diff = int64_t{x} - s;
			buffer[i] = detail::clampToInt32(int64_t{x} - (s >> 1));
			s += static_cast<int32_t>((diff >> kTapeEmphasisShift) + (diff > 0));
		}
		state[0] = s;
	}
	else {
		int32_t sL = state[0];
		int32_t sR = state[1];
		size_t i = 0;
		for (; i + 1 < count; i += 2) {
			int32_t const xL = buffer[i];
			int64_t const diffL = int64_t{xL} - sL;
			buffer[i] = detail::clampToInt32(int64_t{xL} - (sL >> 1));
			sL += static_cast<int32_t>((diffL >> kTapeEmphasisShift) + (diffL > 0));

			int32_t const xR = buffer[i + 1];
			int64_t const diffR = int64_t{xR} - sR;
			buffer[i + 1] = detail::clampToInt32(int64_t{xR} - (sR >> 1));
			sR += static_cast<int32_t>((diffR >> kTapeEmphasisShift) + (diffR > 0));
		}
		if (i < count) {
			int32_t const xL = buffer[i];
			int64_t const diffL = int64_t{xL} - sL;
			buffer[i] = detail::clampToInt32(int64_t{xL} - (sL >> 1));
			sL += static_cast<int32_t>((diffL >> kTapeEmphasisShift) + (diffL > 0));
		}
		state[0] = sL;
		state[1] = sR;
	}
}

template <size_t kNumChannels>
inline void applyTapeDeEmphasis(int32_t* buffer, size_t count, std::array<int32_t, 2>& state) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	if constexpr (kNumChannels == 1) {
		int32_t s = state[0];
		for (size_t i = 0; i < count; i++) {
			int32_t const out = detail::clampToInt32(int64_t{buffer[i]} + (s >> 1));
			int64_t const diff = int64_t{out} - s;
			s += static_cast<int32_t>((diff >> kTapeEmphasisShift) + (diff > 0));
			buffer[i] = out;
		}
		state[0] = s;
	}
	else {
		int32_t sL = state[0];
		int32_t sR = state[1];
		size_t i = 0;
		for (; i + 1 < count; i += 2) {
			int32_t const outL = detail::clampToInt32(int64_t{buffer[i]} + (sL >> 1));
			int64_t const diffL = int64_t{outL} - sL;
			sL += static_cast<int32_t>((diffL >> kTapeEmphasisShift) + (diffL > 0));
			buffer[i] = outL;

			int32_t const outR = detail::clampToInt32(int64_t{buffer[i + 1]} + (sR >> 1));
			int64_t const diffR = int64_t{outR} - sR;
			sR += static_cast<int32_t>((diffR >> kTapeEmphasisShift) + (diffR > 0));
			buffer[i + 1] = outR;
		}
		if (i < count) {
			int32_t const outL = detail::clampToInt32(int64_t{buffer[i]} + (sL >> 1));
			int64_t const diffL = int64_t{outL} - sL;
			sL += static_cast<int32_t>((diffL >> kTapeEmphasisShift) + (diffL > 0));
			buffer[i] = outL;
		}
		state[0] = sL;
		state[1] = sR;
	}
}

/// a * b, both q31, as vqdmulh computes it: floor(2ab / 2^32). Scalar and NEON paths then agree bit for bit.
[[gnu::always_inline]] inline int32_t doublingMultiplyHigh(int32_t a, int32_t b) {
	return static_cast<int32_t>((static_cast<int64_t>(a) * b) >> 31);
}

/// Split-band dynamic HF compression (~5.1 kHz 1-pole shelf) modeling analog tape self-erasure / head-gap HF loss.
///
/// Uses a fixed-pole zero-multiply split filter s[n] = (s[n-1] + x[n]) / 2 and high-band halfDiff = (x[n] - s[n-1])/2
/// (exact 0 dB at DC, -3 dB at 5.07 kHz). A fast-attack (~0.36 ms), crisp-release (~11.6 ms) linked stereo Q31
/// envelope normalized to rail = 2^(31 - tanhShift) drives a smooth shelf attenuation y = x - atten * halfDiff:
///   - Below kTapeHFThreshold (~5% of rail): atten == 0, bit-exact transparent (quiet highs stay bright).
///   - At full HF saturation: k = atten/2 caps at 0.425 (-5.6 dB @ 10 kHz, -7.3 dB @ 15 kHz) with zero aliasing.
template <size_t kNumChannels>
inline void applyTapeHFCompression(int32_t* buffer, size_t count, uint32_t tanhShift, std::array<int32_t, 2>& hfLow,
                                   int32_t& env) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	constexpr int32_t kExcessCap = kTapeMaxHFAtten / 3;
	int32_t e = env;

	auto stepEnv = [&](int32_t levelQ31) {
		int64_t const envDiff = int64_t{levelQ31} - e;
		if (envDiff > 0) {
			int32_t const step = static_cast<int32_t>(envDiff >> kTapeHFAttackShift);
			e += (step > 0) ? step : 1;
		}
		else if (envDiff < 0) {
			int32_t const step = static_cast<int32_t>((-envDiff) >> kTapeHFReleaseShift);
			e -= (step > 0) ? step : 1;
		}
	};

	if constexpr (kNumChannels == 1) {
		int32_t s = hfLow[0];
		for (size_t i = 0; i < count; i++) {
			int32_t const x = buffer[i];
			int64_t const diff = int64_t{x} - s;
			int32_t const halfDiff = static_cast<int32_t>(diff >> 1);
			s += halfDiff + (diff > 0);

			stepEnv(detail::normalizeAbsToRailQ31(detail::absU32(halfDiff), tanhShift));
			int32_t const excess = e - kTapeHFThreshold;
			if (excess > 0) {
				int32_t const atten = (excess >= kExcessCap) ? kTapeMaxHFAtten : (excess * 3);
				buffer[i] = detail::clampToInt32(int64_t{x} - doublingMultiplyHigh(halfDiff, atten));
			}
		}
		hfLow[0] = s;
	}
	else {
		int32_t sL = hfLow[0];
		int32_t sR = hfLow[1];
		size_t i = 0;
		for (; i + 1 < count; i += 2) {
			int32_t const xL = buffer[i];
			int64_t const diffL = int64_t{xL} - sL;
			int32_t const halfDiffL = static_cast<int32_t>(diffL >> 1);
			sL += halfDiffL + (diffL > 0);

			int32_t const xR = buffer[i + 1];
			int64_t const diffR = int64_t{xR} - sR;
			int32_t const halfDiffR = static_cast<int32_t>(diffR >> 1);
			sR += halfDiffR + (diffR > 0);

			uint32_t const absL = detail::absU32(halfDiffL);
			uint32_t const absR = detail::absU32(halfDiffR);
			uint32_t const mag = (absL >> 1) + (absR >> 1) + ((absL & absR) & 1u);
			stepEnv(detail::normalizeAbsToRailQ31(mag, tanhShift));

			int32_t const excess = e - kTapeHFThreshold;
			if (excess > 0) {
				int32_t const atten = (excess >= kExcessCap) ? kTapeMaxHFAtten : (excess * 3);
				buffer[i] = detail::clampToInt32(int64_t{xL} - doublingMultiplyHigh(halfDiffL, atten));
				buffer[i + 1] = detail::clampToInt32(int64_t{xR} - doublingMultiplyHigh(halfDiffR, atten));
			}
		}
		if (i < count) {
			int32_t const xL = buffer[i];
			int64_t const diffL = int64_t{xL} - sL;
			int32_t const halfDiffL = static_cast<int32_t>(diffL >> 1);
			sL += halfDiffL + (diffL > 0);
			stepEnv(detail::normalizeAbsToRailQ31(detail::absU32(halfDiffL), tanhShift));
			int32_t const excess = e - kTapeHFThreshold;
			if (excess > 0) {
				int32_t const atten = (excess >= kExcessCap) ? kTapeMaxHFAtten : (excess * 3);
				buffer[i] = detail::clampToInt32(int64_t{xL} - doublingMultiplyHigh(halfDiffL, atten));
			}
		}
		hfLow[0] = sL;
		hfLow[1] = sR;
	}
	env = e;
}

} // namespace deluge::dsp
