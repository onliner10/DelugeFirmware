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

#include "dsp/saturation.hpp"
#include "dsp/saturation_curves.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace deluge::dsp {

/// Saturation amount, stored in 1/4096 steps of the original 0..15 setting so the old whole steps stay exact.
constexpr int32_t kSaturationStep = 4096;
constexpr int32_t kSaturationMaxSteps = 15;
constexpr uint16_t kSaturationMax = kSaturationMaxSteps * kSaturationStep;
/// The menu shows 0..127
constexpr int32_t kSaturationMenuMax = 127;

[[nodiscard]] constexpr int32_t saturationToMenu(uint16_t amount) {
	return (amount * kSaturationMenuMax + kSaturationMax / 2) / kSaturationMax;
}
[[nodiscard]] constexpr uint16_t saturationFromMenu(int32_t value) {
	value = std::clamp<int32_t>(value, 0, kSaturationMenuMax);
	return static_cast<uint16_t>((value * kSaturationMax + kSaturationMenuMax / 2) / kSaturationMenuMax);
}

/// How the antialiased saturator runs for one amount and curve type (dsp/saturation_curves.h).
///
/// A whole step n does what the 0..15 setting always did: getTanHAntialiased(x, base + n) << max(n - gainFrom, 0).
/// Each step drives the tanh 6dB harder; from step gainFrom up the output ceiling stays put and the small-signal gain
/// rises, below it the gain stays 1 and the ceiling comes down.
///
/// In between, at n + f, the tanh is driven 2^f harder still: getTanHAntialiased(x * 2^(f-1), base + n + 1), which is
/// half of getTanHAntialiased(x * 2^f, base + n) without overflowing x. That is doubled back, and below gainFrom
/// also scaled by 2^-f so the gain stays 1. Whole steps take none of this, so they are bit-for-bit what they were.
struct SaturationSetting {
	uint16_t amount = 0;
	SaturationType type = SaturationType::CLASSIC;
	int16_t const* table = nullptr; ///< the type's antialiased table
	uint32_t tanhShift = 0;
	int32_t outShift = 0;
	q31_t preGain = 0;  ///< q31; 0 = none
	q31_t postGain = 0; ///< q31, after outShift; 0 = none

	/// base: 5 for a sound's voices, 3 for clips. gainFrom: 2 for voices, 3 for clips.
	static SaturationSetting make(uint16_t amount, int32_t base, int32_t gainFrom,
	                              SaturationType type = SaturationType::CLASSIC) {
		SaturationSetting s;
		s.amount = amount;
		s.type = type;
		s.table = saturationTable(type);
		int32_t n = amount / kSaturationStep;
		int32_t fraction = amount % kSaturationStep;
		if (fraction == 0) {
			s.tanhShift = base + n;
			s.outShift = std::max<int32_t>(n - gainFrom, 0);
			return s;
		}
		float f = static_cast<float>(fraction) / kSaturationStep;
		s.tanhShift = base + n + 1;
		s.preGain = static_cast<q31_t>(std::exp2(f - 1.f) * 2147483648.f);
		if (n >= gainFrom) {
			s.outShift = n - gainFrom + 1;
		}
		else {
			s.outShift = 1;
			s.postGain = static_cast<q31_t>(std::min(std::exp2(-f) * 2147483648.f, 2147483647.f));
		}
		return s;
	}

	/// One sample, with the channel's working value
	[[gnu::always_inline]] q31_t apply(q31_t x, uint32_t* workingValue) const {
		if (preGain != 0) {
			x = doublingMultiplyHigh(x, preGain);
		}
		q31_t y = getTanHAntialiased(x, workingValue, tanhShift, table) << outShift;
		if (postGain != 0) {
			y = doublingMultiplyHigh(y, postGain);
		}
		return y;
	}

	/// TUBE dynamic bias shift + natural sag + exact LUT operating-point DC cancellation, in 16-frame sub-blocks.
	///
	/// Pushing biasedTanh(v, 0.25) positively by up to ~3/32 of rail (v_bias <= 0.36) simultaneously boosts even-order
	/// harmonic bloom on loud transients and lowers local slope f'(v_bias) by ~1.5..3.5 dB (natural tube sag), while
	/// subtracting the exact LUT value f(bias) cancels operating-point DC instantaneously (zero transient thump).
	template <size_t kNumChannels>
	void applyTubeDynamicShaper(int32_t* data, size_t count, uint32_t* workingValues, int32_t& env) const {
		static_assert(kNumChannels == 1 || kNumChannels == 2);
		constexpr size_t kSubBlockFrames = 16;

		auto biasFromEnv = [shift = tanhShift](int32_t e) -> int32_t {
			int32_t const excess = e - kTubeBiasThreshold;
			if (excess <= 0) {
				return 0;
			}
			// Max ~3/32 (~0.094) of rail (v_bias_max ≈ 0.36)
			return (excess >> (shift + 4)) + (excess >> (shift + 5));
		};

		auto evalBiasDC = [&](int32_t b) -> int32_t {
			if (b == 0) {
				return 0;
			}
			uint32_t w =
			    static_cast<uint32_t>(lshiftAndSaturateUnknown(b, static_cast<uint8_t>(tanhShift))) + 2147483648u;
			int32_t dc = getTanHAntialiased(b, &w, tanhShift, table) << outShift;
			if (postGain != 0) {
				dc = doublingMultiplyHigh(dc, postGain);
			}
			return dc;
		};

		int32_t prevBias = biasFromEnv(env);
		int32_t prevDC = evalBiasDC(prevBias);

		size_t const totalFrames = count / kNumChannels;
		size_t frameOffset = 0;
		while (frameOffset < totalFrames) {
			size_t const chunkFrames = std::min<size_t>(kSubBlockFrames, totalFrames - frameOffset);
			size_t const chunkSamples = chunkFrames * kNumChannels;
			int32_t* const chunk = data + (frameOffset * kNumChannels);

			// 1. Linked stereo mean |x| over the sub-block, normalized to Q31 relative to rail = 2^(31 - tanhShift)
			uint32_t meanAbs = 0;
			if (chunkFrames == kSubBlockFrames) [[likely]] {
				constexpr int kMeanShift = (kNumChannels == 1) ? 4 : 5; // divide by 16 (mono) or 32 (stereo)
				uint32x4_t acc = vdupq_n_u32(0);
				for (size_t i = 0; i < chunkSamples; i += 4) {
					uint32x4_t const a = vreinterpretq_u32_s32(vqabsq_s32(vld1q_s32(&chunk[i])));
					acc = vaddq_u32(acc, vshrq_n_u32(a, kMeanShift));
				}
				std::array<uint32_t, 4> lanes{};
				vst1q_u32(lanes.data(), acc);
				meanAbs = lanes[0] + lanes[1] + lanes[2] + lanes[3];
			}
			else {
				uint64_t absSum = 0;
				for (size_t i = 0; i < chunkSamples; i++) {
					absSum += detail::absU32(chunk[i]);
				}
				meanAbs = static_cast<uint32_t>(absSum / chunkSamples);
			}
			int32_t const levelQ31 = detail::normalizeAbsToRailQ31(meanAbs, tanhShift);

			// 2. Asymmetric attack (~11.6 ms) / release (~92.9 ms) envelope, time-constant invariant to chunkFrames
			int64_t const diff = int64_t{levelQ31} - env;
			if (diff > 0) {
				int64_t const step = (diff * static_cast<int64_t>(chunkFrames)) >> kTubeEnvAttackShift;
				env += static_cast<int32_t>(step > 0 ? step : 1);
			}
			else if (diff < 0) {
				int64_t const step = ((-diff) * static_cast<int64_t>(chunkFrames)) >> kTubeEnvReleaseShift;
				env -= static_cast<int32_t>(step > 0 ? step : 1);
			}

			int32_t const nextBias = biasFromEnv(env);
			int32_t const nextDC = evalBiasDC(nextBias);

			// 3. Apply linearly ramped +bias before shaper (C0 continuous across sub-block boundaries)
			if (prevBias != 0 || nextBias != 0) {
				detail::addLinearRamp<kNumChannels>(chunk, chunkFrames, prevBias, nextBias);
			}

			// 4. Antialiased waveshaper + fractional postGain
			saturateTanHAntialiased<kNumChannels>(chunk, chunkSamples, workingValues, tanhShift, outShift, table);
			if (postGain != 0) {
				size_t const vecCount = chunkSamples & ~size_t{3};
				for (size_t i = 0; i < vecCount; i += 4) {
					vst1q_s32(&chunk[i], vqdmulhq_n_s32(vld1q_s32(&chunk[i]), postGain));
				}
				for (size_t i = vecCount; i < chunkSamples; i++) {
					chunk[i] = doublingMultiplyHigh(chunk[i], postGain);
				}
			}

			// 5. Subtract linearly ramped f(bias) to cancel operating-point DC instantaneously (zero thump)
			if (prevDC != 0 || nextDC != 0) {
				detail::addLinearRamp<kNumChannels>(chunk, chunkFrames, -prevDC, -nextDC);
			}

			prevBias = nextBias;
			prevDC = nextDC;
			frameOffset += chunkFrames;
		}

		// Trailing odd sample if a stereo buffer ever had an odd element count
		size_t const processedSamples = totalFrames * kNumChannels;
		if (processedSamples < count) {
			saturateTanHAntialiasedScalar<kNumChannels>(&data[processedSamples], count - processedSamples,
			                                            workingValues, tanhShift, outShift, table);
			if (postGain != 0) {
				for (size_t i = processedSamples; i < count; i++) {
					data[i] = doublingMultiplyHigh(data[i], postGain);
				}
			}
		}
	}

	/// A block of kNumChannels interleaved channels, in place. With trebleHistory, the treble the antialiasing takes
	/// away is put back after it (compensateSaturationTreble()), with that state. With postState:
	///  - asymmetric curves block DC after shaping,
	///  - TUBE applies envelope-driven dynamic bias shift + sag with exact LUT operating-point DC cancellation,
	///  - TAPE runs complementary bass pre/de-emphasis and split-band dynamic HF compression around the shaper.
	template <size_t kNumChannels>
	void applyBlock(int32_t* data, size_t count, uint32_t* workingValues,
	                std::array<int32_t, 4>* trebleHistory = nullptr, SaturationPostState* postState = nullptr) const {
		bool const doEmphasis = postState != nullptr && usesTapeEmphasis(type);
		bool const doTapeHF = postState != nullptr && usesTapeHFCompression(type);
		bool const doTubeBias = postState != nullptr && usesTubeBias(type) && tanhShift > 0;
		if (doEmphasis) {
			applyTapePreEmphasis<kNumChannels>(data, count, postState->pre);
		}
		size_t const vectorCount = count & ~size_t{3};
		if (preGain != 0) {
			for (size_t i = 0; i < vectorCount; i += 4) {
				vst1q_s32(&data[i], vqdmulhq_n_s32(vld1q_s32(&data[i]), preGain));
			}
			for (size_t i = vectorCount; i < count; i++) {
				data[i] = doublingMultiplyHigh(data[i], preGain);
			}
		}
		if (doTapeHF) {
			applyTapeHFCompression<kNumChannels>(data, count, tanhShift, postState->hfLow, postState->env);
		}
		if (doTubeBias) {
			applyTubeDynamicShaper<kNumChannels>(data, count, workingValues, postState->env);
		}
		else {
			saturateTanHAntialiased<kNumChannels>(data, count, workingValues, tanhShift, outShift, table);
			if (postGain != 0) {
				for (size_t i = 0; i < vectorCount; i += 4) {
					vst1q_s32(&data[i], vqdmulhq_n_s32(vld1q_s32(&data[i]), postGain));
				}
				for (size_t i = vectorCount; i < count; i++) {
					data[i] = doublingMultiplyHigh(data[i], postGain);
				}
			}
		}
		if (postState != nullptr && isAsymmetricSaturation(type)) {
			removeSaturationDC<kNumChannels>(data, count, postState->dc);
		}
		if (doEmphasis) {
			applyTapeDeEmphasis<kNumChannels>(data, count, postState->de);
		}
		if (trebleHistory != nullptr) {
			compensateSaturationTreble<kNumChannels>(data, count, *trebleHistory);
		}
	}
};

} // namespace deluge::dsp
