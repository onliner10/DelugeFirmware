// The treble compensation after the antialiased saturator (dsp::compensateSaturationTreble, the Saturation Treble
// community feature).
//
// - The NEON block must match the per-sample reference bit for bit, mono and stereo, whatever the block sizes
//   (the history carries across calls, including 1-3 sample blocks that never reach the vector loop).
// - It is the FIR [-1/8, 5/4, -1/8] per channel, one sample late: checked against a plain 64-bit evaluation.
// - DC passes unchanged, full-scale input saturates instead of wrapping.
// - Combined with the saturator's linear-region average (x[n] + x[n-1]) / 2, the small-signal response is flat to
//   within a fraction of a dB up to 10 kHz and never boosts.
// - SaturationSetting::applyBlock with no history is the saturator alone, as before.
//
// On the host the NEON intrinsics run through SIMDe, so this checks the algorithm, not the ARM code generation.

#include "dsp/saturation.hpp"
#include "dsp/saturation_setting.h"

#include "cppspec.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace {
using deluge::dsp::compensateSaturationTreble;
using deluge::dsp::compensateSaturationTrebleScalar;

constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();

uint32_t lcg(uint32_t& x) {
	x = (x * 1664525u) + 1013904223u;
	return x;
}

// Quiet and very loud stretches, with runs of full scale both ways so the saturating adds get exercised
std::vector<int32_t> testSignal(size_t n, uint32_t seed) {
	std::vector<int32_t> v(n);
	for (size_t i = 0; i < n; i++) {
		auto r = static_cast<int32_t>(lcg(seed));
		size_t const band = (i / 37) % 14;
		v[i] = (band == 12) ? kMax : (band == 13) ? kMin : (r >> band);
	}
	return v;
}

// Block sizes that hit every remainder mod 4, and 0
constexpr std::array<size_t, 12> kChunks{1, 2, 3, 4, 5, 7, 0, 8, 13, 6, 128, 31};

template <size_t kNumChannels>
size_t blockVsScalarMismatches() {
	std::vector<int32_t> const input = testSignal(4000, 4242);
	std::vector<int32_t> scalar = input;
	std::array<int32_t, 4> hScalar{};
	compensateSaturationTrebleScalar<kNumChannels>(scalar.data(), scalar.size(), hScalar);

	size_t mismatches = 0;
	// One call for the whole buffer, then the same buffer in uneven pieces (each a whole number of frames)
	for (bool chunked : {false, true}) {
		std::vector<int32_t> block = input;
		std::array<int32_t, 4> h{};
		if (!chunked) {
			compensateSaturationTreble<kNumChannels>(block.data(), block.size(), h);
		}
		else {
			size_t pos = 0;
			for (size_t k = 0; pos < block.size(); k++) {
				size_t const n = std::min(kChunks[k % kChunks.size()] * kNumChannels, block.size() - pos);
				compensateSaturationTreble<kNumChannels>(&block[pos], n, h);
				pos += n;
			}
		}
		for (size_t i = 0; i < input.size(); i++) {
			mismatches += block[i] != scalar[i];
		}
		// The history: only the last 2 frames matter, but the whole of it should agree
		mismatches += (h != hScalar);
	}
	return mismatches;
}

// The FIR in 64 bits, then clamped
template <size_t kNumChannels>
size_t referenceMismatches() {
	std::vector<int32_t> input = testSignal(1001 * kNumChannels, 99);
	std::vector<int32_t> out = input;
	std::array<int32_t, 4> h{};
	compensateSaturationTreble<kNumChannels>(out.data(), out.size(), h);
	auto at = [&](ptrdiff_t i) -> int64_t { return i < 0 ? 0 : input[i]; };
	auto clamp = [](int64_t x) { return std::clamp<int64_t>(x, kMin, kMax); };
	size_t mismatches = 0;
	constexpr auto k = static_cast<ptrdiff_t>(kNumChannels);
	for (ptrdiff_t i = 0; i < static_cast<ptrdiff_t>(input.size()); i++) {
		int64_t const x1 = at(i - k);
		int64_t const edge = clamp(clamp(x1 - at(i - (2 * k))) + clamp(x1 - at(i)));
		int64_t const expected = clamp(x1 + (edge >> 3));
		// Away from saturation the clamps do nothing: it's exactly 5/4 x[n-1] - 1/8 (x[n-2] + x[n]), floored
		mismatches += out[i] != expected;
	}
	return mismatches;
}

// Steady-state gain in dB of saturator average + compensation, for a small sine, measured through the code
double combinedGainDb(double freq) {
	constexpr double kFs = 44100;
	constexpr size_t kN = 8192;
	std::vector<int32_t> x(kN);
	for (size_t i = 0; i < kN; i++) {
		x[i] = static_cast<int32_t>(std::lround(1.0e8 * std::sin(2 * M_PI * freq * static_cast<double>(i) / kFs)));
	}
	// The ADAA's linear-region output, (x[n] + x[n-1]) / 2
	std::vector<int32_t> y(kN);
	for (size_t i = 0; i < kN; i++) {
		y[i] = static_cast<int32_t>((static_cast<int64_t>(x[i]) + (i == 0 ? 0 : x[i - 1])) / 2);
	}
	std::array<int32_t, 4> h{};
	compensateSaturationTreble<1>(y.data(), kN, h);
	double peak = 0;
	for (size_t i = kN / 2; i < kN; i++) {
		peak = std::max(peak, std::abs(static_cast<double>(y[i])));
	}
	return 20 * std::log10(peak / 1.0e8);
}
} // namespace

describe saturation_treble(
    "Saturation treble compensation", $ {
	    it(
	        "the NEON block matches the per-sample code bit for bit, in any block sizes", _ {
		        expect(blockVsScalarMismatches<1>()).to_equal(size_t{0});
		        expect(blockVsScalarMismatches<2>()).to_equal(size_t{0});
	        });

	    it(
	        "is the FIR [-1/8, 5/4, -1/8] per channel, one sample late, saturating", _ {
		        expect(referenceMismatches<1>()).to_equal(size_t{0});
		        expect(referenceMismatches<2>()).to_equal(size_t{0});
	        });

	    it(
	        "passes DC unchanged once the history is full", _ {
		        for (int32_t dc : {0, 12345, -98765432, kMax, kMin}) {
			        std::vector<int32_t> v(64, dc);
			        std::array<int32_t, 4> h{dc, dc, dc, dc};
			        compensateSaturationTreble<2>(v.data(), v.size(), h);
			        expect(std::all_of(v.begin(), v.end(), [dc](int32_t s) { return s == dc; })).to_be_true();
		        }
	        });

	    it(
	        "with the saturator's average, is flat to 5 kHz, loses under 1 dB at 10 kHz, and never boosts", _ {
		        expect(std::abs(combinedGainDb(1000))).to_be_less_than(0.05);
		        expect(std::abs(combinedGainDb(5000))).to_be_less_than(0.1);
		        expect(combinedGainDb(10000)).to_be_greater_than(-1.0);
		        expect(combinedGainDb(10000)).to_be_less_than(0.0);
		        expect(combinedGainDb(15000)).to_be_greater_than(-4.0);
		        double highest = -100;
		        for (double f = 100; f < 21000; f += 100) {
			        highest = std::max(highest, combinedGainDb(f));
		        }
		        expect(highest).to_be_less_than(0.05);
	        });

	    it(
	        "applyBlock with no treble history is the saturator alone; with one, the saturator then the compensation",
	        _ {
		        using deluge::dsp::SaturationSetting;
		        std::vector<int32_t> const input = testSignal(515, 7);
		        size_t mismatches = 0;
		        for (int32_t amount : {4096, 6000, 30000, 61440}) {
			        SaturationSetting const s = SaturationSetting::make(amount, 5, 2);
			        std::array<uint32_t, 2> w1{2147483648u, 2147483648u};
			        std::array<uint32_t, 2> w2 = w1;
			        std::vector<int32_t> plain = input;
			        s.applyBlock<2>(plain.data(), plain.size(), w1.data());
			        std::array<int32_t, 4> h{};
			        std::vector<int32_t> bright = input;
			        s.applyBlock<2>(bright.data(), bright.size(), w2.data(), &h);
			        std::array<int32_t, 4> hRef{};
			        std::vector<int32_t> expected = plain;
			        compensateSaturationTrebleScalar<2>(expected.data(), expected.size(), hRef);
			        mismatches += (bright != expected) + (w1 != w2) + (h != hRef);
		        }
		        expect(mismatches).to_equal(size_t{0});
	        });
    });

CPPSPEC_SPEC(saturation_treble)
