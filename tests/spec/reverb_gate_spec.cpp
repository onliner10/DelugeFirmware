// The reverb's gate (dsp/reverb/gate.h): a gate on the reverb's output, keyed by the reverb's input.
//
// - Threshold 0 is off.
// - Input over the threshold opens the gate within that block; it stays open for the hold time after the last block
//   over the threshold, then falls to nothing over the release time. Times are in samples, whatever the block sizes.
// - The gain is continuous: every block starts from where the last one ended.
// - Switched on while a tail rings, it starts open and releases, rather than cutting.
// - The NEON peak detector and mix match their scalar versions bit for bit.
//
// On the host the NEON intrinsics run through SIMDe, so this checks the algorithm, not the ARM code generation.

#include "dsp/reverb/gate.h"

#include "cppspec.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace {
using deluge::dsp::reverb::Gate;

constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr std::array<size_t, 9> kBlocks{128, 1, 37, 128, 3, 64, 127, 2, 100};

uint32_t lcg(uint32_t& x) {
	x = (x * 1664525u) + 1013904223u;
	return x;
}

struct Run {
	bool continuous = true;
	bool openedAtOnce = false;
	int64_t lastOpenSample = -1; // last sample position (end of block) where the gate was still fully open
	int64_t firstShutSample = -1;
	bool reopened = false;
};

// A burst of `loud` for burstSamples, then silence for 3 s, in uneven blocks
Run burstThenSilence(int32_t threshold, int32_t hold, int32_t release, int32_t burstSamples) {
	Gate gate;
	gate.setHold(hold);
	gate.setRelease(release);
	gate.setThreshold(threshold);
	// Let it shut first
	std::vector<int32_t> silence(128, 0);
	for (int i = 0; i < 2000; i++) {
		(void)gate.advance(silence);
	}
	int32_t const loud = Gate::thresholdLevel(threshold) + 1;
	Run run;
	int64_t pos = 0;
	int32_t last = 0; // shut by now
	bool first = true;
	for (size_t k = 0; pos < burstSamples + (3 * 44100); k++) {
		size_t const n = kBlocks[k % kBlocks.size()];
		std::vector<int32_t> block(n, 0);
		for (size_t i = 0; i < n; i++) {
			if (pos + static_cast<int64_t>(i) < burstSamples) {
				block[i] = ((i & 1) != 0) ? loud : -loud;
			}
		}
		Gate::Ramp const ramp = gate.advance(block);
		run.continuous = run.continuous && (ramp.start == last);
		if (first) {
			run.openedAtOnce = (ramp.start == 0) && (ramp.end == Gate::kOpen);
			first = false;
		}
		last = ramp.end;
		pos += static_cast<int64_t>(n);
		if (ramp.end == Gate::kOpen) {
			run.lastOpenSample = pos;
			run.reopened = run.reopened || (run.firstShutSample >= 0);
		}
		else if (ramp.end == 0 && run.firstShutSample < 0) {
			run.firstShutSample = pos;
		}
	}
	return run;
}

size_t mixMismatches() {
	uint32_t seed = 31337;
	size_t mismatches = 0;
	for (size_t n : {size_t{1}, size_t{2}, size_t{3}, size_t{4}, size_t{7}, size_t{64}, size_t{127}, size_t{128}}) {
		for (Gate::Ramp ramp : {Gate::Ramp{0, Gate::kOpen}, Gate::Ramp{Gate::kOpen, 0}, Gate::Ramp{123456789, 23456},
		                        Gate::Ramp{1000, 1000}, Gate::Ramp{Gate::kOpen, Gate::kOpen - 77}}) {
			std::vector<StereoSample> wet(n);
			std::vector<StereoSample> a(n);
			for (size_t i = 0; i < n; i++) {
				// Mostly ordinary levels, with full-scale values both ways so the saturating add gets used
				auto pick = [&]() -> int32_t {
					uint32_t const r = lcg(seed);
					return ((r & 15u) == 0) ? kMax : ((r & 15u) == 1) ? kMin : (static_cast<int32_t>(lcg(seed)) >> 3);
				};
				wet[i] = {.l = pick(), .r = pick()};
				a[i] = {.l = pick(), .r = pick()};
			}
			std::vector<StereoSample> b = a;
			Gate::mix(wet, a, ramp);
			Gate::mixScalar(wet, b, ramp);
			for (size_t i = 0; i < n; i++) {
				mismatches += (a[i].l != b[i].l) + (a[i].r != b[i].r);
			}
		}
	}
	return mismatches;
}

size_t peakMismatches() {
	uint32_t seed = 99;
	size_t mismatches = 0;
	for (size_t n = 0; n <= 130; n++) {
		std::vector<int32_t> v(n);
		int64_t expected = 0;
		for (size_t i = 0; i < n; i++) {
			v[i] = static_cast<int32_t>(lcg(seed)) >> (n % 20);
			if (n == 77 && i == 5) {
				v[i] = kMin;
			}
			expected = std::max<int64_t>(expected, std::min<int64_t>(std::abs(static_cast<int64_t>(v[i])), kMax));
		}
		mismatches += Gate::peak(v) != expected;
	}
	return mismatches;
}
} // namespace

describe reverb_gate(
    "Reverb gate", $ {
	    it(
	        "is off at threshold 0, and on above it", _ {
		        Gate gate;
		        expect(gate.enabled()).to_be_false();
		        gate.setThreshold(1);
		        expect(gate.enabled()).to_be_true();
		        gate.setThreshold(0);
		        expect(gate.enabled()).to_be_false();
	        });

	    it(
	        "opens within the block the input crosses the threshold in, from wherever it was", _ {
		        Run const run = burstThenSilence(30, 20, 10, 2000);
		        expect(run.openedAtOnce).to_be_true();
		        expect(run.continuous).to_be_true();
		        expect(run.reopened).to_be_false();
	        });

	    it(
	        "stays open for the hold time after the input drops, then shuts within the release time", _ {
		        for (int32_t hold : {0, 20, 30, 50}) {
			        for (int32_t release : {0, 10, 30, 50}) {
				        int32_t const burst = 2000;
				        Run const run = burstThenSilence(25, hold, release, burst);
				        int64_t const holdSamples = Gate::holdSamples(hold);
				        int64_t const releaseSamples = Gate::releaseSamples(release);
				        // Still open when the hold runs out (give or take the blocks around the edges: 128 samples
				        // each)...
				        expect(run.lastOpenSample).to_be_greater_than(burst + holdSamples - 129);
				        expect(run.lastOpenSample).to_be_less_than(burst + holdSamples + 257);
				        // ...and shut one release later
				        expect(run.firstShutSample).to_be_greater_than(run.lastOpenSample + releaseSamples - 129);
				        expect(run.firstShutSample).to_be_less_than(run.lastOpenSample + releaseSamples + 257);
				        expect(run.continuous).to_be_true();
			        }
		        }
	        });

	    it(
	        "stays open as long as the input stays over the threshold", _ {
		        Gate gate;
		        gate.setThreshold(40);
		        std::vector<int32_t> loud(128, Gate::thresholdLevel(40));
		        bool alwaysOpen = true;
		        for (int i = 0; i < 3000; i++) {
			        Gate::Ramp const ramp = gate.advance(loud);
			        alwaysOpen = alwaysOpen && ramp.open();
		        }
		        expect(alwaysOpen).to_be_true();
		        // One count under the threshold doesn't open it
		        Gate quiet;
		        quiet.setThreshold(40);
		        std::vector<int32_t> under(128, Gate::thresholdLevel(40) - 1);
		        Gate::Ramp ramp{};
		        for (int i = 0; i < 3000; i++) {
			        ramp = quiet.advance(under);
		        }
		        expect(ramp.closed()).to_be_true();
	        });

	    it(
	        "switched on, starts open and releases rather than cutting", _ {
		        Gate gate;
		        gate.setRelease(30);
		        gate.setThreshold(20);
		        std::vector<int32_t> silence(128, 0);
		        Gate::Ramp const first = gate.advance(silence);
		        expect(first.start).to_equal(Gate::kOpen);
		        expect(first.end).to_be_less_than(Gate::kOpen);
		        expect(first.end).to_be_greater_than(Gate::kOpen / 2);
	        });

	    it(
	        "raises the threshold 1.5 dB a step, from 73.5 dB under the top", _ {
		        double const top = Gate::thresholdLevel(50);
		        double const bottom = Gate::thresholdLevel(1);
		        expect(20 * std::log10(top / bottom)).to_be_greater_than(73.0);
		        expect(20 * std::log10(top / bottom)).to_be_less_than(74.0);
		        bool rising = true;
		        for (int32_t v = 2; v <= 50; v++) {
			        rising = rising && (Gate::thresholdLevel(v) > Gate::thresholdLevel(v - 1));
		        }
		        expect(rising).to_be_true();
	        });

	    it(
	        "the NEON peak and mix match the scalar ones bit for bit", _ {
		        expect(peakMismatches()).to_equal(size_t{0});
		        expect(mixMismatches()).to_equal(size_t{0});
	        });

	    it(
	        "the mix ramps the gain in a straight line and lands on the ramp's end", _ {
		        std::vector<StereoSample> wet(128, StereoSample{.l = 1 << 24, .r = -(1 << 24)});
		        std::vector<StereoSample> out(128, StereoSample{});
		        Gate::mix(wet, out, {.start = Gate::kOpen, .end = 0});
		        bool falling = true;
		        for (size_t i = 1; i < out.size(); i++) {
			        falling = falling && (out[i].l < out[i - 1].l) && (out[i].r > out[i - 1].r);
		        }
		        expect(falling).to_be_true();
		        expect(out[0].l).to_be_greater_than((1 << 24) - (1 << 18)); // one step of 128 down from full
		        expect(std::abs(out[127].l)).to_be_less_than(2);            // the last sample has reached the end
	        });
    });

CPPSPEC_SPEC(reverb_gate)
