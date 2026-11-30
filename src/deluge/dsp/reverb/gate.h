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

#include "dsp/stereo_sample.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace deluge::dsp::reverb {

/// A gate on the reverb's output, keyed by the reverb's own input: the gated reverb of 80s drums. While what is sent
/// to the reverb is above the threshold the reverb is heard; once it has stayed below for the hold time, the tail is
/// faded out over the release time, however long the reverb itself would ring. The reverb keeps running underneath.
///
/// It has its own detector and times, apart from the sidechain that ducks the reverb. One reverb, so one gate:
/// everything sent to the reverb opens it and everything in the reverb is cut by it.
///
/// The settings are menu values: threshold 0 (off) to 50, hold and release 0 to 50.
class Gate {
public:
	static constexpr int32_t kMaxSetting = 50;
	static constexpr int32_t kDefaultHold = 30;    // 160 ms
	static constexpr int32_t kDefaultRelease = 10; // 9 ms
	static constexpr int32_t kOpen = std::numeric_limits<int32_t>::max();
	static constexpr float kSampleRateHz = 44100.f;

	/// The reverb input level, log2, that threshold 50 stands for; each step down is 1.5 dB less, so 1 is 73.5 dB
	/// under it. Measured in the emulator: one full-velocity saw voice at a full reverb send peaks at about 2^19.5 from
	/// a synth and 2^20.5 from a kit row, so those open the gate up to a threshold of about 32 and 36, and the same
	/// sounds at a moderate send up to the low twenties. The top leaves room for several loud sounds at once.
	static constexpr float kTopThresholdLog2 = 24.f;
	static constexpr float kThresholdStepLog2 = 0.25f;

	/// The gain to give the reverb over one block, from the first sample to the last
	struct Ramp {
		int32_t start;
		int32_t end;
		[[nodiscard]] bool open() const { return start == kOpen && end == kOpen; }
		[[nodiscard]] bool closed() const { return start == 0 && end == 0; }
	};

	[[nodiscard]] bool enabled() const { return threshold_ != 0; }
	[[nodiscard]] int32_t threshold() const { return threshold_; }
	[[nodiscard]] int32_t hold() const { return hold_; }
	[[nodiscard]] int32_t release() const { return release_; }

	void setThreshold(int32_t setting) {
		setting = std::clamp<int32_t>(setting, 0, kMaxSetting);
		if (threshold_ == 0 && setting != 0) {
			reset(); // Switched on: from open, so a tail that's ringing is released rather than cut
		}
		threshold_ = static_cast<uint8_t>(setting);
		thresholdLevel_ = thresholdLevel(setting);
	}
	void setHold(int32_t setting) {
		hold_ = static_cast<uint8_t>(std::clamp<int32_t>(setting, 0, kMaxSetting));
		holdSamples_ = holdSamples(hold_);
	}
	void setRelease(int32_t setting) {
		release_ = static_cast<uint8_t>(std::clamp<int32_t>(setting, 0, kMaxSetting));
		releaseStep_ = kOpen / releaseSamples(release_);
	}

	/// Open, with no hold running: what a song starts from
	void reset() {
		gain_ = kOpen;
		holdLeft_ = 0;
	}

	/// 10 ms at 0, doubling every 7.5 steps: 160 ms at 30, 1 s at 50
	[[nodiscard]] static int32_t holdSamples(int32_t setting) {
		return static_cast<int32_t>(0.010f * kSampleRateHz * std::exp2(static_cast<float>(setting) / 7.5f));
	}
	/// 3 ms at 0, doubling every 6.3 steps: 9 ms at 10, 730 ms at 50. Never shorter than a render block can ramp
	[[nodiscard]] static int32_t releaseSamples(int32_t setting) {
		return static_cast<int32_t>(0.003f * kSampleRateHz * std::exp2(static_cast<float>(setting) / 6.3f));
	}
	[[nodiscard]] static int32_t thresholdLevel(int32_t setting) {
		if (setting <= 0) {
			return std::numeric_limits<int32_t>::max();
		}
		return static_cast<int32_t>(
		    std::exp2(kTopThresholdLog2 - (static_cast<float>(kMaxSetting - setting) * kThresholdStepLog2)));
	}

	/// The largest magnitude in a block
	[[nodiscard]] static int32_t peak(std::span<const int32_t> block) {
		size_t const vectorCount = block.size() & ~size_t{3};
		int32x4_t most = vdupq_n_s32(0);
		for (size_t i = 0; i < vectorCount; i += 4) {
			most = vmaxq_s32(most, vqabsq_s32(vld1q_s32(&block[i])));
		}
		int32x2_t const pair = vmax_s32(vget_low_s32(most), vget_high_s32(most));
		int32_t result = std::max(vget_lane_s32(pair, 0), vget_lane_s32(pair, 1));
		for (size_t i = vectorCount; i < block.size(); i++) {
			int32_t const x = block[i];
			int32_t const magnitude = (x == std::numeric_limits<int32_t>::min()) ? kOpen : std::abs(x);
			result = std::max(result, magnitude);
		}
		return result;
	}

	/// Take the next block of the reverb's input and say what gain the reverb gets over it. The gain opens within the
	/// block the input crosses the threshold in, and falls in a straight line over the release time.
	[[nodiscard]] Ramp advance(std::span<const int32_t> key) {
		auto const numSamples = static_cast<int32_t>(key.size());
		int32_t const start = gain_;
		if (peak(key) >= thresholdLevel_) {
			holdLeft_ = holdSamples_;
			gain_ = kOpen;
		}
		else if (holdLeft_ > 0) {
			holdLeft_ -= numSamples;
			gain_ = kOpen;
		}
		else {
			int64_t const fall = static_cast<int64_t>(releaseStep_) * numSamples;
			gain_ = static_cast<int32_t>(std::max<int64_t>(static_cast<int64_t>(gain_) - fall, 0));
		}
		return {.start = start, .end = gain_};
	}

	/// The gain of sample i (0-based) of a block of numSamples under a ramp: a straight line that leaves the last
	/// sample one step short of nothing, so the next block carries on from ramp.end
	[[nodiscard]] static int32_t step(Ramp ramp, size_t numSamples) {
		return (ramp.end - ramp.start) / static_cast<int32_t>(numSamples);
	}

	/// out += wet * gain, the gain moving along the ramp. Scalar reference for mix()
	static void mixScalar(std::span<const StereoSample> wet, std::span<StereoSample> out, Ramp ramp) {
		int32_t const increment = step(ramp, wet.size());
		int32_t gain = ramp.start;
		for (size_t i = 0; i < wet.size(); i++) {
			gain += increment;
			out[i].l = addSaturating(out[i].l, scale(wet[i].l, gain));
			out[i].r = addSaturating(out[i].r, scale(wet[i].r, gain));
		}
	}

	/// Same as mixScalar(), bit for bit, two frames at a time
	static void mix(std::span<const StereoSample> wet, std::span<StereoSample> out, Ramp ramp) {
		int32_t const increment = step(ramp, wet.size());
		size_t const pairs = wet.size() / 2;
		int32_t const* wetData = &wet.data()->l;
		int32_t* outData = &out.data()->l;
		if (pairs > 0) {
			// Gains of {frame 0, frame 0, frame 1, frame 1}
			int32_t const first = ramp.start + increment;
			int32x4_t gain = vcombine_s32(vdup_n_s32(first), vdup_n_s32(first + increment));
			int32x4_t const twoSteps = vdupq_n_s32(2 * increment);
			for (size_t i = 0; i < pairs; i++) {
				// Gain first: SIMDe's host vqdmulh, which the spec runs, wrongly saturates when its first operand is
				// INT32_MIN, as a sample can be
				int32x4_t const scaled = vqdmulhq_s32(gain, vld1q_s32(&wetData[4 * i]));
				vst1q_s32(&outData[4 * i], vqaddq_s32(vld1q_s32(&outData[4 * i]), scaled));
				gain = vaddq_s32(gain, twoSteps);
			}
		}
		if ((wet.size() & 1) != 0) {
			size_t const last = wet.size() - 1;
			int32_t const lastGain = ramp.start + (increment * static_cast<int32_t>(wet.size()));
			out[last].l = addSaturating(out[last].l, scale(wet[last].l, lastGain));
			out[last].r = addSaturating(out[last].r, scale(wet[last].r, lastGain));
		}
	}

private:
	/// x * gain, gain q31: as vqdmulh computes it, floor(2 x gain / 2^32)
	[[gnu::always_inline]] static int32_t scale(int32_t x, int32_t gain) {
		return static_cast<int32_t>((static_cast<int64_t>(x) * gain) >> 31);
	}
	[[gnu::always_inline]] static int32_t addSaturating(int32_t a, int32_t b) {
		return static_cast<int32_t>(std::clamp<int64_t>(
		    static_cast<int64_t>(a) + b, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
	}

	uint8_t threshold_ = 0;
	uint8_t hold_ = kDefaultHold;
	uint8_t release_ = kDefaultRelease;
	int32_t thresholdLevel_ = std::numeric_limits<int32_t>::max();
	int32_t holdSamples_ = holdSamples(kDefaultHold);
	int32_t releaseStep_ = kOpen / releaseSamples(kDefaultRelease);
	int32_t gain_ = kOpen;
	int32_t holdLeft_ = 0;
};

} // namespace deluge::dsp::reverb
