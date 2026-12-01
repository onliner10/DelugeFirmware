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

#pragma once
#include "deluge/util/fixedpoint.h"
#include "deluge/util/functions.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <limits>

namespace deluge::dsp {
/**
 * Fold reduces the input by the amount it's over the level
 */
constexpr q31_t FOLD_MIN = 0.1 * ONE_Q31;
constexpr q31_t THREE_FOURTHS = 0.75 * ONE_Q31;
inline q31_t fold(q31_t input, q31_t level) {
	// no folding occurs if max is 0 or if max is greater than input
	// to keep the knob range consistent fold starts from 0 and
	// increases, decreasing would lead to a large deadspace until
	// suddenly clipping occured
	// note 9db loss
	q31_t extra = 0;
	q31_t max = level >> 8;
	if (input > max) {
		extra = input - max;
	}
	else if (input < -max) {
		extra = input + max;
	}
	// this avoids inverting the wave
	return 2 * extra - input;
}
/**
 * This approximates wavefolding by taking an input between -1 and 1
 * and producing output that flips around zero several times
 */
inline q31_t polynomialOscillatorApproximation(q31_t x) {
	// requires 1 to be ONE_Q31
	// Wrapping 32-bit shifts/subtractions match the NEON vshlq_n_s32/vsubq_s32 implementation bit-for-bit,
	// including at x == INT32_MIN where 2 * multiply_32x32_rshift32(x, x) wraps in 2's complement.
	auto wrapLshift = [](q31_t v, unsigned bits) -> q31_t {
		return static_cast<q31_t>(static_cast<uint32_t>(v) << bits);
	};
	auto wrapSub = [](q31_t a, q31_t b) -> q31_t {
		return static_cast<q31_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b));
	};

	q31_t x2 = wrapLshift(multiply_32x32_rshift32(x, x), 1);
	q31_t x3 = wrapLshift(multiply_32x32_rshift32(x2, x), 1);
	// this is 4(3*x/4 - x^3) which is a nice shape
	q31_t r1 = wrapLshift(wrapSub(multiply_32x32_rshift32(THREE_FOURTHS, x), x3), 3);

	q31_t r2 = wrapLshift(multiply_32x32_rshift32(r1, r1), 1);
	q31_t r3 = wrapLshift(multiply_32x32_rshift32(r2, r1), 1);
	// at this point we've applied the polynomial twice
	q31_t out = wrapLshift(wrapSub(multiply_32x32_rshift32(THREE_FOURTHS, r1), r3), 3);

	return out;
}

inline void foldBufferPolyApproximationScalar(q31_t* startSample, q31_t const* endSample, q31_t level) {
	q31_t* currentSample = startSample;
	q31_t fold_level = add_saturate(level, FOLD_MIN);

	do {
		q31_t c = *currentSample;

		q31_t x = lshiftAndSaturateUnknown(multiply_32x32_rshift32(fold_level, c), 8);

		// volume compensation
		*currentSample = polynomialOscillatorApproximation(x) >> 7;

		currentSample += 1;
	} while (currentSample < endSample);
}

namespace fold_detail {
/// multiply_32x32_rshift32 on 4 lanes, exact for every input: the high words of the 64-bit products
[[gnu::always_inline]] inline int32x4_t multiplyHigh(int32x4_t a, int32x4_t b) {
	int64x2_t const low = vmull_s32(vget_low_s32(a), vget_low_s32(b));
	int64x2_t const high = vmull_s32(vget_high_s32(a), vget_high_s32(b));
	return vcombine_s32(vshrn_n_s64(low, 32), vshrn_n_s64(high, 32));
}

/// multiply_32x32_rshift32 on 4 lanes, by a factor that is never INT32_MIN: vqdmulh only saturates when both
/// are INT32_MIN, and otherwise floor(2ab / 2^32) >> 1 == floor(ab / 2^32).
/// (The factor goes first: SIMDe's host vqdmulh, which the specs run, wrongly saturates when its *first* operand
/// is INT32_MIN. The NEON instruction does not care about the order.)
[[gnu::always_inline]] inline int32x4_t multiplyHighByNotMin(int32x4_t a, int32x4_t notMin) {
	return vshrq_n_s32(vqdmulhq_s32(notMin, a), 1);
}
} // namespace fold_detail

/// Same output as foldBufferPolyApproximationScalar(), bit for bit, 4 samples at a time. Every sample is
/// independent. The "2 *" and "8 *" of polynomialOscillatorApproximation() wrap, and so do the shifts here.
/// The products of two signals (x * x, x2 * x, r1 * r1, r2 * r1) can have both factors INT32_MIN, so they use
/// full 64-bit products; the ones by fold_level (> 0, from add_saturate(level > 0, FOLD_MIN)) and THREE_FOURTHS
/// use vqdmulh.
inline void foldBufferPolyApproximation(q31_t* startSample, q31_t* endSample, q31_t level) {
	using namespace fold_detail;
	q31_t fold_level = add_saturate(level, FOLD_MIN);
	if (fold_level == std::numeric_limits<q31_t>::min()) [[unlikely]] {
		foldBufferPolyApproximationScalar(startSample, endSample, level);
		return;
	}

	int32x4_t const fold_level_vector = vdupq_n_s32(fold_level);
	int32x4_t const three_fourths = vdupq_n_s32(THREE_FOURTHS);
	q31_t* current_sample = startSample;
	for (; endSample - current_sample >= 4; current_sample += 4) {
		int32x4_t const c = vld1q_s32(current_sample);

		// lshiftAndSaturateUnknown(.., 8): a saturating shift saturates to INT32_MAX, not to 0x7FFFFF00
		int32x4_t x = vqshlq_n_s32(multiplyHighByNotMin(c, fold_level_vector), 8);
		x = vbicq_s32(x, vdupq_n_s32(0xFF));

		int32x4_t const x2 = vshlq_n_s32(multiplyHigh(x, x), 1);
		int32x4_t const x3 = vshlq_n_s32(multiplyHigh(x2, x), 1);
		int32x4_t const r1 = vshlq_n_s32(vsubq_s32(multiplyHighByNotMin(x, three_fourths), x3), 3);

		int32x4_t const r2 = vshlq_n_s32(multiplyHigh(r1, r1), 1);
		int32x4_t const r3 = vshlq_n_s32(multiplyHigh(r2, r1), 1);
		int32x4_t const out = vshlq_n_s32(vsubq_s32(multiplyHighByNotMin(r1, three_fourths), r3), 3);

		// volume compensation
		vst1q_s32(current_sample, vshrq_n_s32(out, 7));
	}
	if (current_sample < endSample) {
		foldBufferPolyApproximationScalar(current_sample, endSample, level);
	}
}

namespace fold_detail {
/// Exact first-order antiderivative average of f(u) = P(P(u)) = sin(9 arcsin(u))
/// = 9u - 120u^3 + 432u^5 - 576u^7 + 256u^9 between u0 and u1 in [-1, 1].
/// Factoring (u1 - u0) out of F(u1) - F(u0) removes the division and any cancellation at u1 == u0:
///   (F(u1) - F(u0)) / (u1 - u0) = (u1 + u0) * (4.5 - 30*S2 + 72*S3 - 72*S4 + 25.6*S5)
/// where a = u1^2, b = u0^2, p = a + b, q = a * b, S2 = p, S3 = p^2 - q, S4 = p*(p^2 - 2q), S5 = S3^2 - p^2*q.
[[gnu::always_inline]] inline float foldAdaa1Sample(float u1, float u0) {
	float const a = u1 * u1;
	float const b = u0 * u0;
	float const p = a + b;
	float const q = a * b;
	float const p2 = p * p;
	float const s3 = p2 - q;
	float const s4 = p * (p2 - (q + q));
	float const s5 = (s3 * s3) - (p2 * q);
	float const poly = ((4.5f - (30.f * p)) + (72.f * s3)) + ((25.6f * s5) - (72.f * s4));
	return (u1 + u0) * poly;
}

[[gnu::always_inline]] inline float32x4_t foldAdaa1Neon(float32x4_t u1, float32x4_t u0) {
	float32x4_t const a = vmulq_f32(u1, u1);
	float32x4_t const b = vmulq_f32(u0, u0);
	float32x4_t const p = vaddq_f32(a, b);
	float32x4_t const q = vmulq_f32(a, b);
	float32x4_t const p2 = vmulq_f32(p, p);
	float32x4_t const s3 = vsubq_f32(p2, q);
	float32x4_t const s4 = vmulq_f32(p, vsubq_f32(p2, vaddq_f32(q, q)));
	float32x4_t const s5 = vsubq_f32(vmulq_f32(s3, s3), vmulq_f32(p2, q));
	float32x4_t const t0 = vsubq_f32(vdupq_n_f32(4.5f), vmulq_n_f32(p, 30.f));
	float32x4_t const t1 = vmulq_n_f32(s3, 72.f);
	float32x4_t const t2 = vsubq_f32(vmulq_n_f32(s5, 25.6f), vmulq_n_f32(s4, 72.f));
	float32x4_t const poly = vaddq_f32(vaddq_f32(t0, t1), t2);
	return vmulq_f32(vaddq_f32(u1, u0), poly);
}
} // namespace fold_detail

/// Scalar reference for foldBufferAntialiased<kNumChannels>().
template <size_t kNumChannels>
inline void foldBufferAntialiasedScalar(q31_t* startSample, q31_t const* endSample, q31_t level, float* lastInputs) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	q31_t const fold_level = add_saturate(level, FOLD_MIN);
	float const gain = static_cast<float>(fold_level) * (128.f / 2147483648.f);
	size_t const count = static_cast<size_t>(endSample - startSample);
	for (size_t i = 0; i < count; i++) {
		size_t const ch = i % kNumChannels;
		float const u = std::clamp((static_cast<float>(startSample[i]) * (1.f / 2147483648.f)) * gain, -1.f, 1.f);
		float const y = fold_detail::foldAdaa1Sample(u, lastInputs[ch]);
		lastInputs[ch] = u;
		startSample[i] = static_cast<q31_t>(y * 16777216.f);
	}
}

/// First-order antialiased (ADAA1) version of the polynomial wavefolder, 4 samples at a time in NEON float.
/// Matches foldBufferPolyApproximation() on DC/low frequencies while strongly suppressing high-frequency aliasing.
/// lastInputs holds the previous clamped normalized input per channel (zeros on reset).
template <size_t kNumChannels>
inline void foldBufferAntialiased(q31_t* startSample, q31_t* endSample, q31_t level, float* lastInputs) {
	static_assert(kNumChannels == 1 || kNumChannels == 2);
	q31_t const fold_level = add_saturate(level, FOLD_MIN);
	float const gain = static_cast<float>(fold_level) * (128.f / 2147483648.f);
	float32x4_t const negOne = vdupq_n_f32(-1.f);
	float32x4_t const posOne = vdupq_n_f32(1.f);

	float32x4_t carried = vdupq_n_f32(lastInputs[0]);
	if constexpr (kNumChannels == 2) {
		carried = vsetq_lane_f32(lastInputs[1], carried, 3);
	}

	q31_t* current_sample = startSample;
	for (; endSample - current_sample >= 4; current_sample += 4) {
		float32x4_t const c = vcvtq_n_f32_s32(vld1q_s32(current_sample), 31);
		float32x4_t const u = vmaxq_f32(negOne, vminq_f32(posOne, vmulq_n_f32(c, gain)));
		float32x4_t const uPrev = vextq_f32(carried, u, 4 - kNumChannels);
		float32x4_t const y = fold_detail::foldAdaa1Neon(u, uPrev);
		vst1q_s32(current_sample, vcvtq_n_s32_f32(y, 24));
		carried = u;
	}

	if constexpr (kNumChannels == 1) {
		lastInputs[0] = vgetq_lane_f32(carried, 3);
	}
	else {
		lastInputs[0] = vgetq_lane_f32(carried, 2);
		lastInputs[1] = vgetq_lane_f32(carried, 3);
	}

	if (current_sample < endSample) {
		foldBufferAntialiasedScalar<kNumChannels>(current_sample, endSample, level, lastInputs);
	}
}
/**
 * foldBuffer folds a whole buffer. Works for stereo too
 */
inline void foldBuffer(q31_t* startSample, q31_t* endSample, q31_t foldLevel) {
	q31_t* currentSample = startSample;
	do {
		q31_t outs = fold(*currentSample, foldLevel);
		// volume compensation
		*currentSample = outs + 4 * multiply_32x32_rshift32(outs, foldLevel);

		currentSample += 1;
	} while (currentSample < endSample);
}

/**
 * Converts a float already scaled into q31 range, clamping rather than overflowing.
 *
 * Letting an out-of-range float reach a narrowing cast is undefined behaviour, and the two
 * targets disagree about it in the worst possible way: ARM's VCVT saturates, so an overdriven
 * tail clips to full-scale positive, while x86 yields INT32_MIN, flipping the same sample to
 * full-scale negative. Anything specced on the host would misreport what the hardware does.
 */
inline q31_t toQ31Saturating(float scaled) {
	// (float)INT32_MAX rounds up to 2^31, which is itself out of range, so the ceiling has to
	// be the largest float below it.
	constexpr float kMax = 2147483520.f; // 0x7FFFFF80
	constexpr float kMin = -2147483648.f;
	return static_cast<q31_t>(std::clamp(scaled, kMin, kMax));
}
} // namespace deluge::dsp
