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
#include "dsp/filter/svf.h"
#include "dsp/util.hpp"
#include <algorithm>
#include <cmath>

namespace deluge::dsp::filter {

namespace {
constexpr int32_t kSweepSubBlock = 16;

[[gnu::always_inline]] inline float saneScalar(float v) {
	return (std::abs(v) < 1e4f) ? v : 0.f;
}
} // namespace

q31_t SVFilter::setConfig(q31_t freq, q31_t res, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain) {
	// Same cutoff curve as MatrixFilter: G = g / (1 + g), g = tan(pi f / fs), stable up to ~22 kHz.
	curveFrequency(freq);
	float const G = std::clamp(static_cast<float>(fc) * (1.f / 2147483648.f), 0.002f, 0.992f);
	targetG_ = G / (1.f - G);

	// Resonance arrives in 0..2^29. Quadratic damping curve: Butterworth (Q=0.707, k=sqrt(2)) at 0,
	// crossing k=0 near the top for smooth self-oscillation bounded by bandpass feedback saturation.
	float const r = std::clamp(static_cast<float>(res) * (1.f / 536870912.f), 0.f, 1.f);
	float const inv = 1.f - r;
	k_ = (1.41421356f * inv * inv) - (0.015f * r * r * r);

	float const m = std::clamp(static_cast<float>(lpfMorph) * (1.f / 2147483648.f), 0.f, 1.f);
	if (lpfMode == FilterMode::SVF_BAND) {
		if (m > 0.5f) {
			float const t = 2.f * (m - 0.5f);
			c_low_ = 0.f;
			c_band_ = 1.f - t;
			c_high_ = t;
		}
		else {
			float const t = 2.f * m;
			c_low_ = 1.f - t;
			c_band_ = t;
			c_high_ = 0.f;
		}
	}
	else {
		c_low_ = 1.f - m;
		c_band_ = 0.f;
		c_high_ = m;
	}

	if (!hasPrev_) {
		currentG_ = targetG_;
		hasPrev_ = true;
	}
	return filterGain;
}

SVFilter::Coeffs SVFilter::makeCoeffs(float g) const {
	float const a1 = 1.f / (1.f + (g * (g + k_)));
	float const a2 = g * a1;
	float const a3 = g * a2;
	// Scaling the bandpass state damper by a2 cancels the pole growth's frequency dependence, giving uniform
	// self-oscillation amplitude (~0.35) across the entire audio spectrum.
	float const satGain = 0.12f * a2;
	return Coeffs{
	    .a1 = a1,
	    .a2 = a2,
	    .a3 = a3,
	    .satGain = satGain,
	    .m0 = c_high_,
	    .m1 = c_band_ - (k_ * c_high_),
	    .m2 = c_low_ - c_high_,
	};
}

[[gnu::hot]] void SVFilter::processMonoBlock(q31_t* startSample, int32_t numSamples, int32_t sampleIncrement,
                                             SVFState& state, Coeffs const& c) {
	float ic1 = state.ic1;
	float ic2 = state.ic2;
	float const a1 = c.a1;
	float const a2 = c.a2;
	float const a3 = c.a3;
	float const satGain = c.satGain;
	float const m0 = c.m0;
	float const m1 = c.m1;
	float const m2 = c.m2;
	q31_t* p = startSample;
	for (int32_t i = 0; i < numSamples; i++, p += sampleIncrement) {
		float const x = static_cast<float>(*p) * (1.f / 2147483648.f);
		float const v3 = x - ic2;
		float const v1 = (a1 * ic1) + (a2 * v3);
		float const v2 = ic2 + (a2 * ic1) + (a3 * v3);
		float const nextIc1 = (2.f * v1) - ic1;
		ic1 = nextIc1 / (1.f + (satGain * nextIc1 * nextIc1));
		ic2 = (2.f * v2) - ic2;
		float const y = detail::softLimitScalar((m0 * x) + (m1 * v1) + (m2 * v2));
		*p = toQ31Saturating(y * 2147483648.f);
	}
	state.ic1 = saneScalar(ic1);
	state.ic2 = saneScalar(ic2);
}

[[gnu::hot]] void SVFilter::processStereoBlock(q31_t* startSample, int32_t numFrames, SVFState& sl, SVFState& sr,
                                               Coeffs const& c) {
	// Run left and right channels simultaneously in 2-lane NEON float32x2_t registers
	float const initIc1[2] = {sl.ic1, sr.ic1};
	float const initIc2[2] = {sl.ic2, sr.ic2};
	float32x2_t ic1 = vld1_f32(initIc1);
	float32x2_t ic2 = vld1_f32(initIc2);
	float32x2_t const one = vdup_n_f32(1.f);
	float const a1 = c.a1;
	float const a2 = c.a2;
	float const a3 = c.a3;
	float const satGain = c.satGain;
	float const m0 = c.m0;
	float const m1 = c.m1;
	float const m2 = c.m2;

	q31_t* p = startSample;
	for (int32_t i = 0; i < numFrames; i++, p += 2) {
		float32x2_t const x = vcvt_n_f32_s32(vld1_s32(p), 31);
		float32x2_t const v3 = vsub_f32(x, ic2);
		float32x2_t const v1 = vadd_f32(vmul_n_f32(ic1, a1), vmul_n_f32(v3, a2));
		float32x2_t const v2 = vadd_f32(vadd_f32(ic2, vmul_n_f32(ic1, a2)), vmul_n_f32(v3, a3));

		float32x2_t const nextIc1 = vsub_f32(vadd_f32(v1, v1), ic1);
		float32x2_t const denom = vadd_f32(one, vmul_n_f32(vmul_f32(nextIc1, nextIc1), satGain));
		float32x2_t recip = vrecpe_f32(denom);
		recip = vmul_f32(recip, vrecps_f32(denom, recip));
		recip = vmul_f32(recip, vrecps_f32(denom, recip));
		ic1 = vmul_f32(nextIc1, recip);
		ic2 = vsub_f32(vadd_f32(v2, v2), ic2);

		float32x2_t const rawY = vadd_f32(vadd_f32(vmul_n_f32(x, m0), vmul_n_f32(v1, m1)), vmul_n_f32(v2, m2));
		vst1_s32(p, vcvt_n_s32_f32(detail::softLimitNeon2(rawY), 31));
	}
	sl.ic1 = saneScalar(vget_lane_f32(ic1, 0));
	sr.ic1 = saneScalar(vget_lane_f32(ic1, 1));
	sl.ic2 = saneScalar(vget_lane_f32(ic2, 0));
	sr.ic2 = saneScalar(vget_lane_f32(ic2, 1));
}

[[gnu::hot]] void SVFilter::doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	int32_t const numSamples = static_cast<int32_t>((endSample - startSample + sampleIncrement - 1) / sampleIncrement);
	if (numSamples <= 0) {
		return;
	}
	// Seed self-oscillation from true silence with an inaudible -80 dBFS impulse when k < 0
	if (k_ < 0.f && (std::abs(l.ic1) + std::abs(l.ic2)) < 1e-7f) {
		l.ic1 = 1e-4f;
	}
	float const maxG = std::max(targetG_, currentG_);
	if (numSamples > kSweepSubBlock && std::abs(targetG_ - currentG_) > 0.03f * maxG) {
		int32_t const numChunks = (numSamples + kSweepSubBlock - 1) / kSweepSubBlock;
		float const invChunks = 1.f / static_cast<float>(numChunks);
		float const startG = currentG_;
		int32_t done = 0;
		for (int32_t chunk = 1; done < numSamples; chunk++) {
			int32_t const n = std::min(kSweepSubBlock, numSamples - done);
			float const t = static_cast<float>(chunk) * invChunks;
			currentG_ = startG + ((targetG_ - startG) * t);
			processMonoBlock(startSample + (done * sampleIncrement), n, sampleIncrement, l, makeCoeffs(currentG_));
			done += n;
		}
		currentG_ = targetG_;
	}
	else {
		currentG_ = targetG_;
		processMonoBlock(startSample, numSamples, sampleIncrement, l, makeCoeffs(currentG_));
	}
}

[[gnu::hot]] void SVFilter::doFilterStereo(q31_t* startSample, q31_t* endSample) {
	int32_t const numFrames = static_cast<int32_t>((endSample - startSample) >> 1);
	if (numFrames <= 0) {
		return;
	}
	if (k_ < 0.f) {
		if ((std::abs(l.ic1) + std::abs(l.ic2)) < 1e-7f) {
			l.ic1 = 1e-4f;
		}
		if ((std::abs(r.ic1) + std::abs(r.ic2)) < 1e-7f) {
			r.ic1 = 1e-4f;
		}
	}
	float const maxG = std::max(targetG_, currentG_);
	if (numFrames > kSweepSubBlock && std::abs(targetG_ - currentG_) > 0.03f * maxG) {
		int32_t const numChunks = (numFrames + kSweepSubBlock - 1) / kSweepSubBlock;
		float const invChunks = 1.f / static_cast<float>(numChunks);
		float const startG = currentG_;
		int32_t done = 0;
		for (int32_t chunk = 1; done < numFrames; chunk++) {
			int32_t const n = std::min(kSweepSubBlock, numFrames - done);
			float const t = static_cast<float>(chunk) * invChunks;
			currentG_ = startG + ((targetG_ - startG) * t);
			processStereoBlock(startSample + (done * 2), n, l, r, makeCoeffs(currentG_));
			done += n;
		}
		currentG_ = targetG_;
	}
	else {
		currentG_ = targetG_;
		processStereoBlock(startSample, numFrames, l, r, makeCoeffs(currentG_));
	}
}
} // namespace deluge::dsp::filter
