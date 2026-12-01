// Specs for low-CPU saturation, wavefolder, SVF, and MatrixLadder sound-quality enhancements:
//  - Asymmetric saturation curves (TUBE, DIODE, TAPE): genuine 2nd-harmonic generation, DC blocking, and bit-exact
//    complementary 1-pole bass pre/de-emphasis for TAPE.
//  - Algebraic division-free ADAA1 wavefolder (dsp::foldBufferAntialiased): matches scalar reference, matches direct
//    integral of P(P(u)), and substantially suppresses high-frequency aliasing vs foldBufferPolyApproximation().
//  - Cytomic TPT SVFilter: full >18 kHz bandwidth, accurate BP/Notch morph, bounded frequency-invariant
//    self-oscillation, and 2-lane NEON stereo parity with mono.
//  - Enhanced MatrixLadder / MatrixFilter: transparent soft output limiting, AGC-stabilized self-oscillation from
//    silence, smooth sub-block cutoff sweeps, and NEON input drive warmth.

#include "dsp/filter/matrix_filter.h"
#include "dsp/filter/matrix_ladder.h"
#include "dsp/filter/svf.h"
#include "dsp/saturation.hpp"
#include "dsp/saturation_curves.h"
#include "dsp/saturation_setting.h"
#include "dsp/util.hpp"

#include "cppspec.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace {
constexpr double kFs = 44100.0;

uint32_t lcg(uint32_t& x) {
	x = (x * 1664525u) + 1013904223u;
	return x;
}

// Goertzel / DFT magnitude at a single frequency in Hz over buffer[start..end)
double toneMagnitude(std::vector<int32_t> const& buf, size_t start, double freqHz) {
	double re = 0.0;
	double im = 0.0;
	size_t const n = buf.size() - start;
	double const w = 2.0 * M_PI * freqHz / kFs;
	for (size_t i = 0; i < n; i++) {
		double const x = static_cast<double>(buf[start + i]);
		re += x * std::cos(w * static_cast<double>(i));
		im -= x * std::sin(w * static_cast<double>(i));
	}
	return (2.0 * std::hypot(re, im)) / static_cast<double>(n);
}

double rmsOf(std::vector<int32_t> const& buf, size_t start) {
	double sum = 0.0;
	size_t const n = buf.size() - start;
	for (size_t i = start; i < buf.size(); i++) {
		double const x = static_cast<double>(buf[i]);
		sum += x * x;
	}
	return std::sqrt(sum / static_cast<double>(n));
}

double meanOf(std::vector<int32_t> const& buf, size_t start) {
	double sum = 0.0;
	size_t const n = buf.size() - start;
	for (size_t i = start; i < buf.size(); i++) {
		sum += static_cast<double>(buf[i]);
	}
	return sum / static_cast<double>(n);
}

// ---------------------------------------------------------------------------
// 1. Asymmetric saturation, DC blocker, and TAPE pre/de-emphasis
// ---------------------------------------------------------------------------
double secondHarmonicRatioDb(deluge::dsp::SaturationType type) {
	using namespace deluge::dsp;
	constexpr double kFreq = 441.0; // exact integer cycles over N = 4000 (40 cycles)
	constexpr size_t kN = 8000;
	std::vector<int32_t> buf(kN);
	// Realistic full-level Deluge voice (~2^24) driven cleanly into the curve's knee (base=5 + step 2 -> shift 7)
	for (size_t i = 0; i < kN; i++) {
		buf[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * kFreq * static_cast<double>(i) / kFs) * 1.2e7);
	}
	SaturationSetting const s = SaturationSetting::make(2 * kSaturationStep, 5, 2, type);
	std::array<uint32_t, 2> w{2147483648u, 2147483648u};
	SaturationPostState post{};
	s.applyBlock<1>(buf.data(), buf.size(), w.data(), nullptr, &post);
	double const f1 = toneMagnitude(buf, 4000, kFreq);
	double const f2 = toneMagnitude(buf, 4000, 2.0 * kFreq);
	return 20.0 * std::log10((f2 + 1e-9) / (f1 + 1e-9));
}

double dcRatioAfterBlock(deluge::dsp::SaturationType type) {
	using namespace deluge::dsp;
	constexpr double kFreq = 441.0;
	constexpr size_t kN = 16000;
	std::vector<int32_t> buf(kN);
	for (size_t i = 0; i < kN; i++) {
		buf[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * kFreq * static_cast<double>(i) / kFs) * 1.5e7);
	}
	SaturationSetting const s = SaturationSetting::make(3 * kSaturationStep, 5, 2, type);
	std::array<uint32_t, 2> w{2147483648u, 2147483648u};
	SaturationPostState post{};
	s.applyBlock<1>(buf.data(), buf.size(), w.data(), nullptr, &post);
	return std::abs(meanOf(buf, 12000)) / (rmsOf(buf, 12000) + 1e-9);
}

template <size_t kCh>
size_t tapeEmphasisRoundTripMismatches() {
	using namespace deluge::dsp;
	uint32_t seed = 1337;
	std::vector<int32_t> input(2047 * kCh);
	for (auto& x : input) {
		x = static_cast<int32_t>(lcg(seed)) >> 4; // well clear of int32 saturation
	}
	std::vector<int32_t> buf = input;
	std::array<int32_t, 2> pre{};
	std::array<int32_t, 2> de{};
	applyTapePreEmphasis<kCh>(buf.data(), buf.size(), pre);
	applyTapeDeEmphasis<kCh>(buf.data(), buf.size(), de);
	size_t mismatches = 0;
	for (size_t i = 0; i < input.size(); i++) {
		mismatches += (buf[i] != input[i]);
	}
	return mismatches;
}

// Measure small-signal gain and 2nd-harmonic ratio of TUBE when cold (env=0) vs charged, plus operating-point DC
// cancellation during bias decay and exact settlement to 0 on silence.
struct TubeMemoryMetrics {
	double coldGain;
	double hotGain;
	double coldH2Db;
	double hotH2Db;
	double silentDecayPeakRatio;
	int32_t envAfterSilence;
	double stereoParityMaxDiff;
};

TubeMemoryMetrics measureTubeMemory() {
	using namespace deluge::dsp;
	constexpr double kFreq = 441.0;
	SaturationSetting const s = SaturationSetting::make(2 * kSaturationStep, 5, 2, SaturationType::TUBE);
	// rail = 2^(31 - 7) = 2^24 = 16,777,216. Probe = 3% of rail (below bias threshold -> stays cold when alone).
	constexpr double kRail = static_cast<double>(1u << 24);
	constexpr double kProbeAmp = 5.0e5;

	auto runProbe = [&](int32_t initialEnv) {
		constexpr size_t kN = 400; // 4 exact cycles at 441 Hz
		std::vector<int32_t> buf(kN);
		for (size_t i = 0; i < kN; i++) {
			buf[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * kFreq * static_cast<double>(i) / kFs) * kProbeAmp);
		}
		std::array<uint32_t, 2> w{2147483648u, 2147483648u};
		SaturationPostState post{};
		post.env = initialEnv;
		s.applyBlock<1>(buf.data(), buf.size(), w.data(), nullptr, &post);
		double const f1 = toneMagnitude(buf, 100, kFreq);
		double const f2 = toneMagnitude(buf, 100, 2.0 * kFreq);
		return std::pair{f1 / kProbeAmp, 20.0 * std::log10((f2 + 1e-9) / (f1 + 1e-9))};
	};

	auto [coldGain, coldH2Db] = runProbe(0);
	auto [hotGain, hotH2Db] = runProbe(INT32_MAX / 2);

	// Operating-point DC cancellation test: charge env to half full-scale, prime ADAA working value to bias,
	// then decay over silence in 128-sample blocks. Without exact LUT cancellation this would emit a ~0.25*rail thump;
	// with cancellation the output stays near 0 across the entire release tail.
	SaturationPostState post{};
	post.env = INT32_MAX / 2;
	int32_t const initBias =
	    ((post.env - kTubeBiasThreshold) >> (s.tanhShift + 4)) + ((post.env - kTubeBiasThreshold) >> (s.tanhShift + 5));
	uint32_t const initW =
	    static_cast<uint32_t>(lshiftAndSaturateUnknown(initBias, static_cast<uint8_t>(s.tanhShift))) + 2147483648u;
	std::array<uint32_t, 2> w{initW, initW};

	int32_t peakSilent = 0;
	std::vector<int32_t> block(128, 0);
	// ~100,000 samples (~2.27 s ≈ 24 * tau_rel) decays env from INT32_MAX/2 strictly to 0
	for (int b = 0; b < 800; b++) {
		std::fill(block.begin(), block.end(), 0);
		s.applyBlock<1>(block.data(), block.size(), w.data(), nullptr, &post);
		for (int32_t sample : block) {
			peakSilent = std::max(peakSilent, std::abs(sample));
		}
	}

	// Stereo linked parity: feeding identical L == R should match mono closely
	constexpr size_t kStereoN = 256;
	std::vector<int32_t> monoBuf(kStereoN);
	std::vector<int32_t> stereoBuf(kStereoN * 2);
	for (size_t i = 0; i < kStereoN; i++) {
		int32_t const v = static_cast<int32_t>(std::sin(2.0 * M_PI * kFreq * static_cast<double>(i) / kFs) * 1.2e7);
		monoBuf[i] = v;
		stereoBuf[i * 2] = v;
		stereoBuf[(i * 2) + 1] = v;
	}
	std::array<uint32_t, 2> wMono{2147483648u, 2147483648u};
	std::array<uint32_t, 2> wStereo{2147483648u, 2147483648u};
	SaturationPostState pMono{};
	SaturationPostState pStereo{};
	s.applyBlock<1>(monoBuf.data(), monoBuf.size(), wMono.data(), nullptr, &pMono);
	s.applyBlock<2>(stereoBuf.data(), stereoBuf.size(), wStereo.data(), nullptr, &pStereo);
	double maxDiff = 0.0;
	for (size_t i = 0; i < kStereoN; i++) {
		maxDiff = std::max(maxDiff, std::abs(static_cast<double>(monoBuf[i] - stereoBuf[i * 2])) / kRail);
		maxDiff = std::max(maxDiff, std::abs(static_cast<double>(monoBuf[i] - stereoBuf[(i * 2) + 1])) / kRail);
	}

	return {
	    .coldGain = coldGain,
	    .hotGain = hotGain,
	    .coldH2Db = coldH2Db,
	    .hotH2Db = hotH2Db,
	    .silentDecayPeakRatio = static_cast<double>(peakSilent) / kRail,
	    .envAfterSilence = post.env,
	    .stereoParityMaxDiff = maxDiff,
	};
}

double boundaryJumpDb(deluge::dsp::SaturationType type, double freqHz) {
	using namespace deluge::dsp;
	constexpr size_t kN = 4096;
	auto runAmount = [&](uint16_t amount) {
		std::vector<int32_t> buf(kN);
		for (size_t i = 0; i < kN; i++) {
			buf[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * freqHz * static_cast<double>(i) / kFs) * 1.2e7);
		}
		SaturationSetting const s = SaturationSetting::make(amount, 5, 2, type);
		std::array<uint32_t, 2> w{2147483648u, 2147483648u};
		SaturationPostState post{};
		s.applyBlock<1>(buf.data(), buf.size(), w.data(), nullptr, &post);
		return rmsOf(buf, 2048);
	};
	double const below = runAmount(2 * kSaturationStep - 1);
	double const exact = runAmount(2 * kSaturationStep);
	double const above = runAmount(2 * kSaturationStep + 1);
	double const d1 = std::abs(20.0 * std::log10((exact + 1e-9) / (below + 1e-9)));
	double const d2 = std::abs(20.0 * std::log10((above + 1e-9) / (exact + 1e-9)));
	return std::max(d1, d2);
}

struct TapeHFMetrics {
	size_t quietMismatches;
	double loud10kAttenDb;
	double loud441AttenDb;
	int32_t hfLowAfterSilence;
	int32_t envAfterSilence;
};

TapeHFMetrics measureTapeHF() {
	using namespace deluge::dsp;
	constexpr uint32_t kShift = 7; // rail = 2^24 = 16,777,216
	constexpr size_t kN = 4410;    // exact integer cycles at 10 kHz and 441 Hz

	// 1. Quiet 10 kHz tone (~2% of rail -> below kTapeHFThreshold): must be bit-exact untouched
	std::vector<int32_t> quietIn(kN);
	for (size_t i = 0; i < kN; i++) {
		quietIn[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * 10000.0 * static_cast<double>(i) / kFs) * 3.0e5);
	}
	std::vector<int32_t> quietOut = quietIn;
	std::array<int32_t, 2> hfLow{};
	int32_t env = 0;
	applyTapeHFCompression<1>(quietOut.data(), quietOut.size(), kShift, hfLow, env);
	size_t quietMismatches = 0;
	for (size_t i = 0; i < kN; i++) {
		quietMismatches += (quietOut[i] != quietIn[i]);
	}

	// 2. Loud 10 kHz tone (~85% of rail): should get strong dynamic HF smoothing (~4-6 dB)
	std::vector<int32_t> loud10k(kN);
	for (size_t i = 0; i < kN; i++) {
		loud10k[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * 10000.0 * static_cast<double>(i) / kFs) * 1.4e7);
	}
	double const in10k = toneMagnitude(loud10k, 1000, 10000.0);
	hfLow.fill(0);
	env = 0;
	applyTapeHFCompression<1>(loud10k.data(), loud10k.size(), kShift, hfLow, env);
	double const out10k = toneMagnitude(loud10k, 1000, 10000.0);
	double const loud10kAttenDb = 20.0 * std::log10((in10k + 1e-9) / (out10k + 1e-9));

	// Feed silence to verify exact settlement to 0
	std::vector<int32_t> silence(12000, 0);
	applyTapeHFCompression<1>(silence.data(), silence.size(), kShift, hfLow, env);
	int32_t const hfLowEnd = hfLow[0];
	int32_t const envEnd = env;

	// 3. Loud 441 Hz tone (~85% of rail): midrange must be untouched (< 0.1 dB)
	std::vector<int32_t> loud441(kN);
	for (size_t i = 0; i < kN; i++) {
		loud441[i] = static_cast<int32_t>(std::sin(2.0 * M_PI * 441.0 * static_cast<double>(i) / kFs) * 1.4e7);
	}
	double const in441 = toneMagnitude(loud441, 1000, 441.0);
	hfLow.fill(0);
	env = 0;
	applyTapeHFCompression<1>(loud441.data(), loud441.size(), kShift, hfLow, env);
	double const out441 = toneMagnitude(loud441, 1000, 441.0);
	double const loud441AttenDb = std::abs(20.0 * std::log10((in441 + 1e-9) / (out441 + 1e-9)));

	return {
	    .quietMismatches = quietMismatches,
	    .loud10kAttenDb = loud10kAttenDb,
	    .loud441AttenDb = loud441AttenDb,
	    .hfLowAfterSilence = hfLowEnd,
	    .envAfterSilence = envEnd,
	};
}

size_t classicBitExactWithPostState() {
	using namespace deluge::dsp;
	uint32_t seed = 9001;
	std::vector<int32_t> a(256 * 2);
	for (auto& x : a) {
		x = static_cast<int32_t>(lcg(seed)) >> 4;
	}
	std::vector<int32_t> b = a;
	SaturationSetting const s = SaturationSetting::make(3 * kSaturationStep + 1234, 5, 2, SaturationType::CLASSIC);
	std::array<uint32_t, 2> wA{2147483648u, 2147483648u};
	std::array<uint32_t, 2> wB = wA;
	SaturationPostState post{};
	s.applyBlock<2>(a.data(), a.size(), wA.data(), nullptr, nullptr);
	s.applyBlock<2>(b.data(), b.size(), wB.data(), nullptr, &post);
	size_t mismatches = 0;
	for (size_t i = 0; i < a.size(); i++) {
		mismatches += (a[i] != b[i]);
	}
	return mismatches;
}

// ---------------------------------------------------------------------------
// 2. Algebraic ADAA1 wavefolder
// ---------------------------------------------------------------------------
double foldPolyDouble(double u) {
	double const r1 = 3.0 * u - (4.0 * u * u * u);
	return 3.0 * r1 - (4.0 * r1 * r1 * r1);
}

double foldIntegralNumeric(double u0, double u1) {
	if (std::abs(u1 - u0) < 1e-9) {
		return foldPolyDouble(0.5 * (u0 + u1));
	}
	constexpr int kSteps = 1024;
	double sum = 0.5 * (foldPolyDouble(u0) + foldPolyDouble(u1));
	for (int i = 1; i < kSteps; i++) {
		double const t = u0 + ((u1 - u0) * static_cast<double>(i) / kSteps);
		sum += foldPolyDouble(t);
	}
	return sum / kSteps;
}

double worstFoldAdaaMathError() {
	uint32_t seed = 2026;
	double worst = 0.0;
	for (int i = 0; i < 400; i++) {
		double const u0 = -1.0 + (2.0 * (static_cast<double>(lcg(seed)) / 4294967295.0));
		double const u1 = (i % 10 == 0) ? u0 : (-1.0 + (2.0 * (static_cast<double>(lcg(seed)) / 4294967295.0)));
		double const expected = foldIntegralNumeric(u0, u1);
		double const actual = deluge::dsp::fold_detail::foldAdaa1Sample(static_cast<float>(u1), static_cast<float>(u0));
		worst = std::max(worst, std::abs(actual - expected));
	}
	return worst;
}

template <size_t kCh>
int32_t worstFoldNeonVsScalarDiff() {
	uint32_t seed = 888;
	int32_t worst = 0;
	for (size_t len : {1u, 2u, 3u, 4u, 5u, 7u, 15u, 17u, 128u}) {
		std::vector<q31_t> input(len * kCh);
		for (auto& s : input) {
			s = static_cast<q31_t>(lcg(seed)) >> 5;
		}
		std::vector<q31_t> neon = input;
		std::vector<q31_t> scalar = input;
		std::array<float, 2> stNeon{0.f, 0.f};
		std::array<float, 2> stScalar{0.f, 0.f};
		q31_t const level = 0x30000000;
		deluge::dsp::foldBufferAntialiased<kCh>(neon.data(), neon.data() + neon.size(), level, stNeon.data());
		deluge::dsp::foldBufferAntialiasedScalar<kCh>(scalar.data(), scalar.data() + scalar.size(), level,
		                                              stScalar.data());
		for (size_t i = 0; i < input.size(); i++) {
			worst = std::max(worst, std::abs(neon[i] - scalar[i]));
		}
	}
	return worst;
}

double wavefoldAliasingReductionDb() {
	constexpr double f0 = 3370.0;
	constexpr size_t kN = 8192;
	std::vector<q31_t> orig(kN);
	for (size_t i = 0; i < kN; i++) {
		orig[i] = static_cast<q31_t>(std::sin(2.0 * M_PI * f0 * static_cast<double>(i) / kFs) * 3.0e7);
	}
	std::vector<q31_t> raw = orig;
	std::vector<q31_t> adaa = orig;
	q31_t const level = 0x20000000;
	deluge::dsp::foldBufferPolyApproximation(raw.data(), raw.data() + raw.size(), level);
	std::array<float, 2> st{0.f, 0.f};
	deluge::dsp::foldBufferAntialiased<1>(adaa.data(), adaa.data() + adaa.size(), level, st.data());

	auto aliasEnergy = [&](std::vector<q31_t> const& buf) {
		double sum = 0.0;
		for (double fa : {20510.0, 13770.0, 7030.0, 290.0}) {
			double const m = toneMagnitude(buf, 512, fa);
			sum += m * m;
		}
		return std::sqrt(sum);
	};
	return 20.0 * std::log10((aliasEnergy(raw) + 1e-9) / (aliasEnergy(adaa) + 1e-9));
}

// ---------------------------------------------------------------------------
// 3. Cytomic TPT SVFilter
// ---------------------------------------------------------------------------
// Filter frequency encoding: (freq << 5) feeds instantTan where 2^25 corresponds to 0.0225 rad = ~316 Hz.
constexpr q31_t freqParamForHz(double hz) {
	double const theta = M_PI * hz / kFs;
	return static_cast<q31_t>((theta / 0.0225) * static_cast<double>(1u << 20));
}

double svfPassbandAt18kHzDb() {
	deluge::dsp::filter::SVFilter svf;
	svf.reset(false);
	svf.configure(ONE_Q31, 0, FilterMode::SVF_BAND, 0, ONE_Q31);
	constexpr size_t kN = 4096;
	std::vector<q31_t> buf(kN);
	for (size_t i = 0; i < kN; i++) {
		buf[i] = static_cast<q31_t>(std::sin(2.0 * M_PI * 18000.0 * static_cast<double>(i) / kFs) * 2.0e8);
	}
	svf.doFilter(buf.data(), buf.data() + buf.size(), 1);
	double const outMag = toneMagnitude(buf, 1024, 18000.0);
	return 20.0 * std::log10(outMag / 2.0e8);
}

double svfSelfOscRms(q31_t freq) {
	deluge::dsp::filter::SVFilter svf;
	svf.reset(false);
	svf.configure(freq, 536870912, FilterMode::SVF_BAND, 0, ONE_Q31);
	std::vector<q31_t> buf(128, 0);
	double lastRms = 0.0;
	for (int block = 0; block < 400; block++) {
		std::fill(buf.begin(), buf.end(), 0);
		svf.doFilter(buf.data(), buf.data() + buf.size(), 1);
		lastRms = rmsOf(buf, 0) / 2147483648.0;
	}
	return lastRms;
}

double svfStereoVsMonoMaxDiff() {
	deluge::dsp::filter::SVFilter mono;
	deluge::dsp::filter::SVFilter stereo;
	mono.reset(false);
	stereo.reset(false);
	q31_t const f = freqParamForHz(1500.0);
	mono.configure(f, 350000000, FilterMode::SVF_NOTCH, 0x10000000, ONE_Q31);
	stereo.configure(f, 350000000, FilterMode::SVF_NOTCH, 0x10000000, ONE_Q31);
	constexpr size_t kN = 256;
	std::vector<q31_t> mBuf(kN);
	std::vector<q31_t> sBuf(kN * 2);
	uint32_t seed = 55;
	for (size_t i = 0; i < kN; i++) {
		q31_t const x = static_cast<q31_t>(lcg(seed)) >> 3;
		mBuf[i] = x;
		sBuf[i * 2] = x;
		sBuf[(i * 2) + 1] = x;
	}
	mono.doFilter(mBuf.data(), mBuf.data() + mBuf.size(), 1);
	stereo.doFilterStereo(sBuf.data(), sBuf.data() + sBuf.size());
	double worst = 0.0;
	for (size_t i = 0; i < kN; i++) {
		worst = std::max(worst, std::abs(static_cast<double>(mBuf[i] - sBuf[i * 2])) / 2147483648.0);
		worst = std::max(worst, std::abs(static_cast<double>(mBuf[i] - sBuf[(i * 2) + 1])) / 2147483648.0);
	}
	return worst;
}

// ---------------------------------------------------------------------------
// 4. Enhanced MatrixLadder / MatrixFilter
// ---------------------------------------------------------------------------
double matrixSelfOscRms(FilterMode mode) {
	deluge::dsp::filter::MatrixFilter mf;
	mf.reset(false);
	mf.configure(freqParamForHz(1000.0), 536870912, mode, 0, ONE_Q31);
	std::vector<q31_t> buf(128, 0);
	double lastRms = 0.0;
	for (int block = 0; block < 300; block++) {
		std::fill(buf.begin(), buf.end(), 0);
		mf.doFilter(buf.data(), buf.data() + buf.size(), 1);
		lastRms = rmsOf(buf, 0) / 2147483648.0;
	}
	return lastRms;
}

bool matrixSoftLimitsInsteadOfHardClip() {
	deluge::dsp::filter::MatrixFilter mf;
	mf.reset(false);
	// High Q resonant peak driven by hot sine right at the 1.5 kHz cutoff
	mf.configure(freqParamForHz(1500.0), 420000000, FilterMode::TRANSISTOR_24DB, 0, ONE_Q31);
	std::vector<q31_t> buf(1024);
	for (size_t i = 0; i < buf.size(); i++) {
		buf[i] = static_cast<q31_t>(std::sin(2.0 * M_PI * 1500.0 * static_cast<double>(i) / kFs) * 1.2e9);
	}
	mf.doFilter(buf.data(), buf.data() + buf.size(), 1);
	int32_t maxAbs = 0;
	for (q31_t s : buf) {
		if (s == std::numeric_limits<q31_t>::min() || s == std::numeric_limits<q31_t>::max()) {
			return false; // hard-clipped to INT32 rail
		}
		maxAbs = std::max(maxAbs, std::abs(s));
	}
	// Peak was hot enough to engage the soft limiter (> 0.75 FS) without hitting INT32_MAX
	return maxAbs > static_cast<int32_t>(0.76 * 2147483647.0);
}

double matrixDriveThirdHarmonicDb(q31_t morph) {
	deluge::dsp::filter::MatrixFilter mf;
	mf.reset(false);
	// Wide-open cutoff, zero resonance, exact integer cycles (30 cycles over 3000 samples at 441 Hz)
	mf.configure(ONE_Q31, 0, FilterMode::TRANSISTOR_24DB, morph, ONE_Q31);
	constexpr size_t kN = 4000;
	std::vector<q31_t> buf(kN);
	for (size_t i = 0; i < kN; i++) {
		buf[i] = static_cast<q31_t>(std::sin(2.0 * M_PI * 441.0 * static_cast<double>(i) / kFs) * 4.0e8);
	}
	mf.doFilter(buf.data(), buf.data() + buf.size(), 1);
	double const f1 = toneMagnitude(buf, 1000, 441.0);
	double const f3 = toneMagnitude(buf, 1000, 3.0 * 441.0);
	return 20.0 * std::log10((f3 + 1e-9) / (f1 + 1e-9));
}

} // namespace

describe dsp_enhancements(
    "Low-CPU saturation, wavefolder, SVF, and MatrixLadder enhancements", $ {
	    before_all([] { deluge::dsp::generateSaturationTables(); });

	    it(
	        "TUBE, DIODE, and TAPE generate genuine 2nd-harmonic warmth while CLASSIC has almost none", _ {
		        expect(secondHarmonicRatioDb(deluge::dsp::SaturationType::CLASSIC)).to_be_less_than(-50.0);
		        expect(secondHarmonicRatioDb(deluge::dsp::SaturationType::TUBE)).to_be_greater_than(-25.0);
		        expect(secondHarmonicRatioDb(deluge::dsp::SaturationType::DIODE)).to_be_greater_than(-25.0);
		        expect(secondHarmonicRatioDb(deluge::dsp::SaturationType::TAPE)).to_be_greater_than(-35.0);
	        });

	    it(
	        "asymmetric saturation curves block DC offset cleanly", _ {
		        expect(dcRatioAfterBlock(deluge::dsp::SaturationType::TUBE)).to_be_less_than(0.01);
		        expect(dcRatioAfterBlock(deluge::dsp::SaturationType::DIODE)).to_be_less_than(0.01);
		        expect(dcRatioAfterBlock(deluge::dsp::SaturationType::TAPE)).to_be_less_than(0.01);
	        });

	    it(
	        "TAPE complementary pre/de-emphasis is a bit-exact round-trip when unclipped", _ {
		        expect(tapeEmphasisRoundTripMismatches<1>()).to_equal(size_t{0});
		        expect(tapeEmphasisRoundTripMismatches<2>()).to_equal(size_t{0});
	        });

	    it(
	        "TUBE dynamic bias shift adds 2nd-harmonic bloom and sag without operating-point DC thump", _ {
		        auto const m = measureTubeMemory();
		        // Charged envelope produces ~1-4 dB smooth tube sag and stronger 2nd-harmonic bloom
		        double const sagDb = 20.0 * std::log10((m.coldGain + 1e-9) / (m.hotGain + 1e-9));
		        expect(sagDb).to_be_greater_than(0.8);
		        expect(sagDb).to_be_less_than(4.5);
		        expect(m.hotH2Db - m.coldH2Db).to_be_greater_than(3.0);
		        // Exact LUT DC cancellation suppresses operating-point thump below -60 dB across bias decay
		        expect(m.silentDecayPeakRatio).to_be_less_than(1e-3);
		        // Envelope settles strictly to 0 on silence and linked stereo matches mono
		        expect(m.envAfterSilence).to_equal(int32_t{0});
		        expect(m.stereoParityMaxDiff).to_be_less_than(1e-4);
	        });

	    it(
	        "TAPE split-band dynamic HF shelf stays transparent on quiet highs/mids and smooths loud 10 kHz", _ {
		        auto const m = measureTapeHF();
		        expect(m.quietMismatches).to_equal(size_t{0});
		        expect(m.loud10kAttenDb).to_be_greater_than(3.5);
		        expect(m.loud10kAttenDb).to_be_less_than(7.0);
		        expect(m.loud441AttenDb).to_be_less_than(0.15);
		        expect(m.hfLowAfterSilence).to_equal(int32_t{0});
		        expect(m.envAfterSilence).to_equal(int32_t{0});
	        });

	    it(
	        "TUBE and TAPE dynamic memory stay continuous across 6 dB Drive step boundaries and leave CLASSIC exact",
	        _ {
		        expect(boundaryJumpDb(deluge::dsp::SaturationType::TUBE, 441.0)).to_be_less_than(0.15);
		        expect(boundaryJumpDb(deluge::dsp::SaturationType::TAPE, 10000.0)).to_be_less_than(0.15);
		        expect(classicBitExactWithPostState()).to_equal(size_t{0});
	        });

	    it(
	        "ADAA1 wavefolder matches the exact integral of P(P(u)) and matches scalar/NEON", _ {
		        expect(worstFoldAdaaMathError()).to_be_less_than(1e-4);
		        expect(worstFoldNeonVsScalarDiff<1>()).to_be_less_than(3);
		        expect(worstFoldNeonVsScalarDiff<2>()).to_be_less_than(3);
	        });

	    it(
	        "ADAA1 wavefolder reduces high-frequency aliasing by at least 12 dB",
	        _ { expect(wavefoldAliasingReductionDb()).to_be_greater_than(12.0); });

	    it(
	        "Cytomic TPT SVFilter opens past 18 kHz without Chamberlin's 14.5 kHz ceiling",
	        _ { expect(svfPassbandAt18kHzDb()).to_be_greater_than(-1.5); });

	    it(
	        "Cytomic TPT SVFilter self-oscillates with uniform bounded amplitude across frequencies", _ {
		        double const lowRms = svfSelfOscRms(freqParamForHz(300.0));
		        double const highRms = svfSelfOscRms(freqParamForHz(5000.0));
		        expect(lowRms).to_be_greater_than(0.05);
		        expect(lowRms).to_be_less_than(0.6);
		        expect(highRms).to_be_greater_than(0.05);
		        expect(highRms).to_be_less_than(0.6);
	        });

	    it(
	        "Cytomic TPT SVFilter 2-lane NEON stereo matches mono closely",
	        _ { expect(svfStereoVsMonoMaxDiff()).to_be_less_than(1e-4); });

	    it(
	        "MatrixFilter 24dB and 12dB self-oscillate cleanly from silence via sub-block AGC", _ {
		        double const rms24 = matrixSelfOscRms(FilterMode::TRANSISTOR_24DB);
		        double const rms12 = matrixSelfOscRms(FilterMode::TRANSISTOR_12DB);
		        expect(rms24).to_be_greater_than(0.05);
		        expect(rms24).to_be_less_than(0.6);
		        expect(rms12).to_be_greater_than(0.05);
		        expect(rms12).to_be_less_than(0.6);
	        });

	    it(
	        "MatrixLadder soft-limits hot resonant peaks instead of hard-clipping INT32_MAX",
	        _ { expect(matrixSoftLimitsInsteadOfHardClip()).to_be_true(); });

	    it(
	        "MatrixFilter Drive (morph) adds measurable harmonic warmth when > 0 and stays clean at 0", _ {
		        expect(matrixDriveThirdHarmonicDb(0)).to_be_less_than(-70.0);
		        expect(matrixDriveThirdHarmonicDb(0x18000000)).to_be_greater_than(-35.0);
	        });
    });

CPPSPEC_SPEC(dsp_enhancements)
