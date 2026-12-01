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

#include "dsp/filter/filter.h"
#include "util/fixedpoint.h"
#include <argon.hpp>

namespace deluge::dsp::filter {

/// Trapezoidal (TPT / Cytomic) 2-pole state-variable filter with smooth bandpass-feedback saturation and
/// transparent soft output limiting. Unconditionally stable across the full audio range (~20 Hz .. ~22 kHz)
/// at 1x sample rate, with independent frequency/Q control, 2-lane NEON stereo processing, and sub-block cutoff
/// smoothing during fast sweeps.
class SVFilter : public Filter<SVFilter> {
public:
	SVFilter() = default;
	// returns a compensatory gain value
	q31_t setConfig(q31_t hpfFrequency, q31_t hpfResonance, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain);
	void doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrememt);
	void doFilterStereo(q31_t* startSample, q31_t* endSample);
	void resetFilter() {
		l = SVFState{0.f, 0.f};
		r = SVFState{0.f, 0.f};
		currentG_ = 0.f;
		hasPrev_ = false;
	}

private:
	struct SVFState {
		float ic1;
		float ic2;
	};
	struct Coeffs {
		float a1;
		float a2;
		float a3;
		float satGain;
		float m0;
		float m1;
		float m2;
	};
	[[nodiscard]] Coeffs makeCoeffs(float g) const;
	static void processMonoBlock(q31_t* startSample, int32_t numSamples, int32_t sampleIncrement, SVFState& state,
	                             Coeffs const& c);
	static void processStereoBlock(q31_t* startSample, int32_t numFrames, SVFState& sl, SVFState& sr, Coeffs const& c);

	SVFState l;
	SVFState r;

	float targetG_;
	float currentG_;
	float k_;
	float c_low_;
	float c_band_;
	float c_high_;
	bool hasPrev_;
};
} // namespace deluge::dsp::filter
