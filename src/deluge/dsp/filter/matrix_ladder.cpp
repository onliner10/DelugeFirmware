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
#include "dsp/filter/matrix_ladder.h"
#include "dsp/filter/filter.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace deluge::dsp::filter {

namespace {
/// Four floats into a vector. f4(a, b, c, d) is a GCC extension, which clang reads as a cast
[[gnu::always_inline]] inline float32x4_t f4(float a, float b, float c, float d) {
	std::array<float, 4> const v{a, b, c, d};
	return vld1q_f32(v.data());
}

[[gnu::always_inline]] inline float32x4_t matVec(float32x4_t const (&m)[4], float32x4_t v) {
	float32x4_t t0 = vmulq_lane_f32(m[0], vget_low_f32(v), 0);
	float32x4_t t1 = vmulq_lane_f32(m[1], vget_low_f32(v), 1);
	float32x4_t t2 = vmulq_lane_f32(m[2], vget_high_f32(v), 0);
	float32x4_t t3 = vmulq_lane_f32(m[3], vget_high_f32(v), 1);
	return vaddq_f32(vaddq_f32(t0, t1), vaddq_f32(t2, t3));
}
// out = m n, all as columns
[[gnu::always_inline]] inline void matMul(float32x4_t const (&m)[4], float32x4_t const (&n)[4], float32x4_t (&out)[4]) {
	for (int32_t i = 0; i < 4; i++) {
		out[i] = matVec(m, n[i]);
	}
}
// Columns <-> rows
[[gnu::always_inline]] inline void transpose(float32x4_t const (&in)[4], float32x4_t (&out)[4]) {
	float32x4x2_t const t01 = vtrnq_f32(in[0], in[1]);
	float32x4x2_t const t23 = vtrnq_f32(in[2], in[3]);
	out[0] = vcombine_f32(vget_low_f32(t01.val[0]), vget_low_f32(t23.val[0]));
	out[1] = vcombine_f32(vget_low_f32(t01.val[1]), vget_low_f32(t23.val[1]));
	out[2] = vcombine_f32(vget_high_f32(t01.val[0]), vget_high_f32(t23.val[0]));
	out[3] = vcombine_f32(vget_high_f32(t01.val[1]), vget_high_f32(t23.val[1]));
}
[[gnu::always_inline]] inline float dot(float32x4_t a, float32x4_t b) {
	float32x4_t const m = vmulq_f32(a, b);
	float32x2_t const s = vadd_f32(vget_low_f32(m), vget_high_f32(m));
	return vget_lane_f32(vpadd_f32(s, s), 0);
}

// The 2-pole state-variable filter (trapezoidal): hp = (x - (2R + g) s1 - s2) / (1 + 2Rg + g^2), bp = g hp + s1,
// lp = g bp + s2, s1' = 2 bp - s1, s2' = 2 lp - s2. All linear in x and the memories, so its matrices come straight out
void svfMatrices(bool highpass, float g, float R, float32x4_t (&a)[4], float32x4_t& b, float32x4_t& c, float& d) {
	float const h = 1.f / (1.f + (2.f * R * g) + (g * g));
	// hp = h x + hp1 s1 + hp2 s2
	float const hp1 = -h * ((2.f * R) + g);
	float const hp2 = -h;
	// bp = g h x + (g hp1 + 1) s1 + g hp2 s2
	float const bp1 = (g * hp1) + 1.f;
	float const bp2 = g * hp2;
	// lp = g^2 h x + g bp1 s1 + (g bp2 + 1) s2
	float const lp1 = g * bp1;
	float const lp2 = (g * bp2) + 1.f;
	a[0] = f4((2.f * bp1) - 1.f, 2.f * lp1, 0.f, 0.f); // column for s1
	a[1] = f4(2.f * bp2, (2.f * lp2) - 1.f, 0.f, 0.f); // column for s2
	a[2] = vdupq_n_f32(0.f);
	a[3] = vdupq_n_f32(0.f);
	b = f4(2.f * g * h, 2.f * g * g * h, 0.f, 0.f);
	if (highpass) {
		c = f4(hp1, hp2, 0.f, 0.f);
		d = h;
	}
	else {
		c = f4(lp1, lp2, 0.f, 0.f);
		d = g * g * h;
	}
}

template <int L>
using Lane = std::integral_constant<int, L>;

// One sample's step A s + B x, as four independent products added in a tree
[[gnu::always_inline]] inline float32x4_t step(float32x4_t const (&a)[4], float32x4_t b, float32x4_t s, float32x2_t x,
                                               auto xLane) {
	float32x2_t const lo = vget_low_f32(s);
	float32x2_t const hi = vget_high_f32(s);
	float32x4_t t0 = vmulq_lane_f32(a[0], lo, 0);
	float32x4_t const t1 = vmulq_lane_f32(a[1], lo, 1);
	float32x4_t const t2 = vmulq_lane_f32(a[2], hi, 0);
	float32x4_t const t3 = vmulq_lane_f32(a[3], hi, 1);
	t0 = vmlaq_lane_f32(t0, b, x, decltype(xLane)::value);
	return vaddq_f32(vaddq_f32(t0, t1), vaddq_f32(t2, t3));
}
} // namespace

// Ladders: each stage is a trapezoidal one-pole: with G = g / (1 + g), its lowpass output is lp = G in + (1 - G) s and
// its memory becomes s' = 2 lp - s; the highpass output is in - lp. A stage's output is linear in its input and memory,
// so the ladder's output is linear in the loop input u and the memories, and the feedback u = c x - k y can be solved
// for u directly: no delay in the loop. Substituting gives the four matrices. c = 1 + k keeps the passband at unity
// gain (a ladder's passband otherwise drops by 1 / (1 + k) as resonance goes up).
void MatrixLadder::configureReference(Topology topology, float g, float k) {
	lastG_ = 0.f; // configure() mustn't take these for its own
	if (topology == Topology::SVF_LP || topology == Topology::SVF_HP) {
		svfMatrices(topology == Topology::SVF_HP, g, k, a_, b_, c_, d_);
		configureFourSteps();
		return;
	}
	bool const highpass = (topology == Topology::HP4 || topology == Topology::HP2);
	int32_t const n = (topology == Topology::LP4 || topology == Topology::HP4) ? 4 : 2;
	float const G = g / (1.f + g);
	float const beta = 1.f - G;
	float const c = 1.f + k;

	std::array<std::array<float, 4>, 4> A{}; // A[row j][column i]
	std::array<float, 4> B{};
	std::array<float, 4> C{};
	float D = 0.f;

	if (!highpass) {
		std::array<float, 5> Gp{1.f, G, G * G, G * G * G, G * G * G * G}; // G^j
		// y_n = G^n u + sum_i w_i s_i, w_i = G^(n-i) beta
		std::array<float, 4> w{};
		for (int32_t i = 0; i < n; i++) {
			w[i] = Gp[n - 1 - i] * beta;
		}
		float const d0 = 1.f / (1.f + k * Gp[n]);
		float const a = d0 * c;
		std::array<float, 4> r{};
		for (int32_t i = 0; i < n; i++) {
			r[i] = -d0 * k * w[i];
		}
		// y_j = G^j u + sum_{i <= j} G^(j-i) beta s_i (stages and memories 1-based in the maths, 0-based here)
		for (int32_t j = 0; j < n; j++) {
			for (int32_t i = 0; i < n; i++) {
				float y = (Gp[j + 1] * r[i]) + ((i <= j) ? Gp[j - i] * beta : 0.f);
				A[j][i] = 2.f * y - ((i == j) ? 1.f : 0.f);
			}
			B[j] = 2.f * Gp[j + 1] * a;
		}
		for (int32_t i = 0; i < n; i++) {
			C[i] = (Gp[n] * r[i]) + w[i];
		}
		D = Gp[n] * a;
	}
	else {
		std::array<float, 5> Bp{1.f, beta, beta * beta, beta * beta * beta, beta * beta * beta * beta}; // beta^j
		// in_j = beta^(j-1) u - sum_{i < j} beta^(j-i) s_i; y = beta^n u + sum_i v_i s_i, v_i = -beta^(n-i+1)
		std::array<float, 4> v{};
		for (int32_t i = 0; i < n; i++) {
			v[i] = -Bp[n - i];
		}
		float const d0 = 1.f / (1.f + k * Bp[n]);
		float const a = d0 * c;
		std::array<float, 4> r{};
		for (int32_t i = 0; i < n; i++) {
			r[i] = -d0 * k * v[i];
		}
		// s_j' = 2 G in_j + (2 beta - 1) s_j
		for (int32_t j = 0; j < n; j++) {
			for (int32_t i = 0; i < n; i++) {
				float in = (Bp[j] * r[i]) - ((i < j) ? Bp[j - i] : 0.f);
				A[j][i] = (2.f * G * in) + ((i == j) ? ((2.f * beta) - 1.f) : 0.f);
			}
			B[j] = 2.f * G * Bp[j] * a;
		}
		for (int32_t i = 0; i < n; i++) {
			C[i] = (Bp[n] * r[i]) + v[i];
		}
		D = Bp[n] * a;
	}

	for (int32_t i = 0; i < 4; i++) {
		float column[4] = {A[0][i], A[1][i], A[2][i], A[3][i]};
		a_[i] = vld1q_f32(column);
	}
	b_ = vld1q_f32(B.data());
	c_ = vld1q_f32(C.data());
	d_ = D;
	configureFourSteps();
}

void MatrixLadder::configure(Topology topology, float g, float k) {
	targetTopology_ = topology;
	targetG_ = g;
	targetK_ = k;
	currentG_ = g;
	drive_ = 0.f;
	hasParams_ = true;
	configureMatrices(topology, g, k);
}

void MatrixLadder::setParams(Topology topology, float g, float k, float drive) {
	bool const topoChanged = (!hasParams_ || topology != targetTopology_);
	targetTopology_ = topology;
	targetG_ = g;
	targetK_ = k;
	drive_ = drive;
	if (topoChanged) {
		currentG_ = g;
		env_ = 0.f;
		hasParams_ = true;
		configureMatrices(topology, g, k);
	}
	else if (!needsAgc() && std::abs(targetG_ - currentG_) <= (0.03f * std::max(targetG_, currentG_))) {
		currentG_ = g;
		configureMatrices(topology, g, k);
	}
}

bool MatrixLadder::needsAgc() const {
	switch (targetTopology_) {
	case Topology::LP4:
	case Topology::HP4:
		return targetK_ > 3.2f;
	case Topology::LP2:
	case Topology::HP2:
		return targetK_ > 1.6f;
	case Topology::SVF_LP:
	case Topology::SVF_HP:
		return targetK_ < 0.12f;
	}
	return false;
}

float MatrixLadder::computeAgcK(float peak) {
	// Fast attack, smooth analog release on state magnitude
	env_ = (peak > env_) ? ((0.35f * peak) + (0.65f * env_)) : (0.94f * env_);
	float const aOsc = 0.40f + (0.15f * drive_);
	float const excess = env_ / aOsc;
	float const excess2 = excess * excess;
	switch (targetTopology_) {
	case Topology::LP4:
	case Topology::HP4:
		return std::clamp(targetK_ - (0.36f * excess2), 0.f, 4.20f);
	case Topology::LP2:
	case Topology::HP2:
		return std::clamp(targetK_ - (0.18f * excess2), 0.f, 2.10f);
	case Topology::SVF_LP:
	case Topology::SVF_HP:
		return std::clamp(targetK_ + (0.03f * excess2), -0.015f, 0.7071f);
	}
	return targetK_;
}

// The same matrices as configureReference(), the ladders' built a column at a time in NEON registers
void MatrixLadder::configureMatrices(Topology topology, float g, float k) {
	if (topology == lastTopology_ && g == lastG_ && k == lastK_) {
		return;
	}
	lastTopology_ = topology;
	lastG_ = g;
	lastK_ = k;
	if (topology == Topology::SVF_LP || topology == Topology::SVF_HP) {
		svfMatrices(topology == Topology::SVF_HP, g, k, a_, b_, c_, d_);
		configureFourSteps();
		return;
	}
	bool const highpass = (topology == Topology::HP4 || topology == Topology::HP2);
	bool const four = (topology == Topology::LP4 || topology == Topology::HP4);
	float const G = g / (1.f + g);
	float const beta = 1.f - G;
	float const c = 1.f + k;
	float32x4_t const zero = vdupq_n_f32(0.f);
	// Lanes 2 and 3 of the 2-pole ladders stay 0
	float32x4_t const live = four ? vdupq_n_f32(1.f) : f4(1.f, 1.f, 0.f, 0.f);
	float32x4_t const e0 = f4(1.f, 0.f, 0.f, 0.f);
	float32x4_t const e1 = f4(0.f, 1.f, 0.f, 0.f);
	float32x4_t const e2 = f4(0.f, 0.f, 1.f, 0.f);
	float32x4_t const e3 = f4(0.f, 0.f, 0.f, 1.f);
	if (!highpass) {
		float const G2 = G * G;
		float const G3 = G2 * G;
		float const G4 = G2 * G2;
		float const Gn = four ? G4 : G2;
		float32x4_t const gv = vmulq_f32(f4(G, G2, G3, G4), live);  // G^(j+1)
		float32x4_t const pv = vmulq_f32(f4(1.f, G, G2, G3), live); // G^j
		// w_i = G^(n-1-i) beta
		float32x4_t const w = vmulq_n_f32(four ? f4(G3, G2, G, 1.f) : f4(G, 1.f, 0.f, 0.f), beta);
		float const d0 = 1.f / (1.f + k * Gn);
		float const a = d0 * c;
		float32x4_t const r = vmulq_n_f32(w, -d0 * k);
		// Column i: 2 (G^(j+1) r_i + [j >= i] G^(j-i) beta) - [j == i]
		float32x4_t const twoBetaPv = vmulq_n_f32(pv, 2.f * beta);
		float32x4_t const twoGv = vaddq_f32(gv, gv);
		a_[0] = vmulq_f32(vsubq_f32(vmlaq_lane_f32(twoBetaPv, twoGv, vget_low_f32(r), 0), e0), live);
		a_[1] =
		    vmulq_f32(vsubq_f32(vmlaq_lane_f32(vextq_f32(zero, twoBetaPv, 3), twoGv, vget_low_f32(r), 1), e1), live);
		a_[2] =
		    vmulq_f32(vsubq_f32(vmlaq_lane_f32(vextq_f32(zero, twoBetaPv, 2), twoGv, vget_high_f32(r), 0), e2), live);
		a_[3] =
		    vmulq_f32(vsubq_f32(vmlaq_lane_f32(vextq_f32(zero, twoBetaPv, 1), twoGv, vget_high_f32(r), 1), e3), live);
		b_ = vmulq_n_f32(gv, 2.f * a);
		c_ = vmlaq_n_f32(w, r, Gn);
		d_ = Gn * a;
	}
	else {
		float const B2 = beta * beta;
		float const B3 = B2 * beta;
		float const B4 = B2 * B2;
		float const Bn = four ? B4 : B2;
		float32x4_t const bv = vmulq_f32(f4(1.f, beta, B2, B3), live); // beta^j
		// v_i = -beta^(n-i)
		float32x4_t const v = four ? f4(-B4, -B3, -B2, -beta) : f4(-B2, -beta, 0.f, 0.f);
		float const d0 = 1.f / (1.f + k * Bn);
		float const a = d0 * c;
		float32x4_t const r = vmulq_n_f32(v, -d0 * k);
		// Column i: 2G (beta^j r_i - [j > i] beta^(j-i)) + [j == i] (2 beta - 1)
		float32x4_t const twoGbv = vmulq_n_f32(bv, 2.f * G);
		// [0, 2G beta, 2G beta^2, 2G beta^3]: shifted down by i lanes, the [j > i] terms of column i
		float32x4_t const sub = vmulq_n_f32(vextq_f32(zero, f4(beta, B2, B3, 0.f), 3), 2.f * G);
		float const diag = (2.f * beta) - 1.f;
		a_[0] = vmulq_f32(vmlaq_n_f32(vsubq_f32(vmulq_lane_f32(twoGbv, vget_low_f32(r), 0), sub), e0, diag), live);
		a_[1] = vmulq_f32(
		    vmlaq_n_f32(vsubq_f32(vmulq_lane_f32(twoGbv, vget_low_f32(r), 1), vextq_f32(zero, sub, 3)), e1, diag),
		    live);
		a_[2] = vmulq_f32(
		    vmlaq_n_f32(vsubq_f32(vmulq_lane_f32(twoGbv, vget_high_f32(r), 0), vextq_f32(zero, sub, 2)), e2, diag),
		    live);
		a_[3] = vmulq_f32(
		    vmlaq_n_f32(vsubq_f32(vmulq_lane_f32(twoGbv, vget_high_f32(r), 1), vextq_f32(zero, sub, 1)), e3, diag),
		    live);
		b_ = vmulq_n_f32(twoGbv, a);
		c_ = vmlaq_n_f32(v, r, Bn);
		d_ = Bn * a;
	}
	configureFourSteps();
}

// The four-sample matrices, from A, B, C and D: two matrix products (A^2, A^4) and a few matrix-vector ones
void MatrixLadder::configureFourSteps() {
	float32x4_t a2[4];
	matMul(a_, a_, a2);
	matMul(a2, a2, a4_);
	float32x4_t const ab = matVec(a_, b_);
	float32x4_t const a2b = matVec(a2, b_);
	p_[0] = matVec(a_, a2b);
	p_[1] = a2b;
	p_[2] = ab;
	p_[3] = b_;
	// Row k of O is C A^k, i.e. (A^T)^k C
	float32x4_t at[4];
	transpose(a_, at);
	float32x4_t r[4];
	r[0] = c_;
	r[1] = matVec(at, c_);
	r[2] = matVec(at, r[1]);
	r[3] = matVec(at, r[2]);
	// o_[i] holds element i of each row, so O s = sum_i o_[i] s_i
	transpose(r, o_);
	float const markov[4] = {d_, dot(c_, b_), dot(r[1], b_), dot(r[2], b_)};
	markov_ = vld1q_f32(markov);
}

namespace {
constexpr int32_t kSubBlock = 16;

/// A state that isn't finite, or has run far beyond any audio level, can only be garbage (coefficients that were
/// never worked out, say): zero it rather than let it silence the filter, or blow up, for good. Once per buffer
[[gnu::always_inline]] inline float32x4_t sane(float32x4_t s) {
	// abs(s) < 1e6 is false for NaN as well as for anything huge
	uint32x4_t const ok = vcltq_f32(vabsq_f32(s), vdupq_n_f32(1e6f));
	uint32x2_t const ok2 = vand_u32(vget_low_u32(ok), vget_high_u32(ok));
	if ((vget_lane_u32(ok2, 0) & vget_lane_u32(ok2, 1)) != 0) [[likely]] {
		return s;
	}
	return vdupq_n_f32(0.f);
}

[[gnu::always_inline]] inline float statePeak(float32x4_t s) {
	float32x4_t const a = vabsq_f32(s);
	float32x2_t const m = vmax_f32(vget_low_f32(a), vget_high_f32(a));
	return vget_lane_f32(vpmax_f32(m, m), 0);
}

[[gnu::always_inline]] inline bool wantsSelfOsc(MatrixLadder::Topology topology, float targetK) {
	switch (topology) {
	case MatrixLadder::Topology::LP4:
	case MatrixLadder::Topology::HP4:
		return targetK > 4.f;
	case MatrixLadder::Topology::LP2:
	case MatrixLadder::Topology::HP2:
		return targetK > 2.f;
	case MatrixLadder::Topology::SVF_LP:
	case MatrixLadder::Topology::SVF_HP:
		return targetK < 0.f;
	}
	return false;
}

/// Smooth symmetric soft-saturating pre-drive in NEON: post * (pre * x) / sqrt(1 + (pre * x)^2), zero DC offset.
[[gnu::always_inline]] inline float32x4_t driveInputNeon4(float32x4_t x, float pre, float post) {
	float32x4_t const one = vdupq_n_f32(1.f);
	float32x4_t const u = vmulq_n_f32(x, pre);
	float32x4_t const d = vaddq_f32(one, vmulq_f32(u, u));
	float32x4_t r = vrsqrteq_f32(d);
	r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(d, r), r));
	r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(d, r), r));
	return vmulq_n_f32(vmulq_f32(u, r), post);
}

[[gnu::always_inline]] inline float driveInputScalar(float x, float pre, float post) {
	float const u = x * pre;
	return (u / std::sqrt(1.f + (u * u))) * post;
}

/// Four samples: their outputs, and the state after them. Every product its own multiply and the sums as trees: on the
/// Cortex-A9, chains of float multiply-accumulates wait on each other (measured: 39.5 cycles/sample with chains, 26
/// like this)
struct Four {
	float32x4_t o0, o1, o2, o3, f0, f1, f2, f3, q0, q1, q2, q3;
	float32x2_t mk01, mk23;

	[[gnu::always_inline]] inline float32x4_t run(float32x4_t& s, float32x4_t x) const {
		float32x4_t const zero = vdupq_n_f32(0.f);
		float32x2_t const x01 = vget_low_f32(x);
		float32x2_t const x23 = vget_high_f32(x);
		float32x2_t const s01 = vget_low_f32(s);
		float32x2_t const s23 = vget_high_f32(s);
		float32x4_t const n0 = vmulq_lane_f32(f0, s01, 0);
		float32x4_t const n1 = vmulq_lane_f32(f1, s01, 1);
		float32x4_t const n2 = vmulq_lane_f32(f2, s23, 0);
		float32x4_t const n3 = vmulq_lane_f32(f3, s23, 1);
		float32x4_t const n4 = vmulq_lane_f32(q0, x01, 0);
		float32x4_t const n5 = vmulq_lane_f32(q1, x01, 1);
		float32x4_t const n6 = vmulq_lane_f32(q2, x23, 0);
		float32x4_t const n7 = vmulq_lane_f32(q3, x23, 1);
		float32x4_t const y0 = vmulq_lane_f32(o0, s01, 0);
		float32x4_t const y1 = vmulq_lane_f32(o1, s01, 1);
		float32x4_t const y2 = vmulq_lane_f32(o2, s23, 0);
		float32x4_t const y3 = vmulq_lane_f32(o3, s23, 1);
		float32x4_t const y4 = vmulq_lane_f32(x, mk01, 0);
		float32x4_t const y5 = vmulq_lane_f32(vextq_f32(zero, x, 3), mk01, 1);
		float32x4_t const y6 = vmulq_lane_f32(vextq_f32(zero, x, 2), mk23, 0);
		float32x4_t const y7 = vmulq_lane_f32(vextq_f32(zero, x, 1), mk23, 1);
		s = vaddq_f32(vaddq_f32(vaddq_f32(n0, n1), vaddq_f32(n2, n3)), vaddq_f32(vaddq_f32(n4, n5), vaddq_f32(n6, n7)));
		return vaddq_f32(vaddq_f32(vaddq_f32(y0, y1), vaddq_f32(y2, y3)),
		                 vaddq_f32(vaddq_f32(y4, y5), vaddq_f32(y6, y7)));
	}
};

/// One sample at a time, for the last 1-3 of a buffer
template <bool kDrive>
[[gnu::always_inline]] inline void singleSteps(float32x4_t const (&a)[4], float32x4_t b, float32x4_t c, float d,
                                               float32x4_t& s, q31_t* p, int32_t numSamples, int32_t stride,
                                               float drivePre = 1.f, float drivePost = 1.f) {
	for (int32_t i = 0; i < numSamples; i++, p += stride) {
		float xin = static_cast<float>(*p) * (1.f / 2147483648.f);
		if constexpr (kDrive) {
			xin = driveInputScalar(xin, drivePre, drivePost);
		}
		float32x2_t const x = vdup_n_f32(xin);
		float32x4_t const sc = vmulq_f32(s, c);
		float32x2_t const sum2 = vadd_f32(vget_low_f32(sc), vget_high_f32(sc));
		float32x2_t const y = detail::softLimitNeon2(vmla_n_f32(vpadd_f32(sum2, sum2), x, d));
		*p = vget_lane_s32(vcvt_n_s32_f32(y, 31), 0);
		s = step(a, b, s, x, Lane<0>{});
	}
}
} // namespace

template <bool kDrive>
[[gnu::hot]] void MatrixLadder::processBlock(q31_t* buffer, int32_t numSamples, int32_t stride, float32x4_t& s) const {
	Four const k{o_[0],
	             o_[1],
	             o_[2],
	             o_[3],
	             a4_[0],
	             a4_[1],
	             a4_[2],
	             a4_[3],
	             p_[0],
	             p_[1],
	             p_[2],
	             p_[3],
	             vget_low_f32(markov_),
	             vget_high_f32(markov_)};
	float const d2 = drive_ * drive_;
	float const drivePre = 1.f + (5.f * d2);
	float const drivePost = 1.f / (1.f + (2.5f * d2));
	int32_t i = 0;
	for (; i + 4 <= numSamples; i += 4) {
		q31_t* p = buffer + (i * stride);
		int32x4_t in = vdupq_n_s32(0);
		int32x4x2_t pair{};
		if (stride == 1) {
			in = vld1q_s32(p);
		}
		else {
			pair = vld2q_s32(p);
			in = pair.val[0];
		}
		float32x4_t x = vcvtq_n_f32_s32(in, 31);
		if constexpr (kDrive) {
			x = driveInputNeon4(x, drivePre, drivePost);
		}
		int32x4_t const out = vcvtq_n_s32_f32(detail::softLimitNeon4(k.run(s, x)), 31);
		if (stride == 1) {
			vst1q_s32(p, out);
		}
		else {
			pair.val[0] = out;
			vst2q_s32(p, pair);
		}
	}
	if (i < numSamples) {
		singleSteps<kDrive>(a_, b_, c_, d_, s, buffer + (i * stride), numSamples - i, stride, drivePre, drivePost);
	}
}

template <bool kDrive>
[[gnu::hot]] void MatrixLadder::processStereoBlock(q31_t* buffer, int32_t numFrames, float32x4_t& sl,
                                                   float32x4_t& sr) const {
	Four const k{o_[0],
	             o_[1],
	             o_[2],
	             o_[3],
	             a4_[0],
	             a4_[1],
	             a4_[2],
	             a4_[3],
	             p_[0],
	             p_[1],
	             p_[2],
	             p_[3],
	             vget_low_f32(markov_),
	             vget_high_f32(markov_)};
	float const d2 = drive_ * drive_;
	float const drivePre = 1.f + (5.f * d2);
	float const drivePost = 1.f / (1.f + (2.5f * d2));
	int32_t i = 0;
	for (; i + 4 <= numFrames; i += 4) {
		q31_t* p = buffer + (i * 2);
		int32x4x2_t lr = vld2q_s32(p);
		float32x4_t xl = vcvtq_n_f32_s32(lr.val[0], 31);
		float32x4_t xr = vcvtq_n_f32_s32(lr.val[1], 31);
		if constexpr (kDrive) {
			xl = driveInputNeon4(xl, drivePre, drivePost);
			xr = driveInputNeon4(xr, drivePre, drivePost);
		}
		// The two channels' recursions side by side: each one's work fills the other's waits
		float32x4_t const yl = detail::softLimitNeon4(k.run(sl, xl));
		float32x4_t const yr = detail::softLimitNeon4(k.run(sr, xr));
		lr.val[0] = vcvtq_n_s32_f32(yl, 31);
		lr.val[1] = vcvtq_n_s32_f32(yr, 31);
		vst2q_s32(p, lr);
	}
	if (i < numFrames) {
		singleSteps<kDrive>(a_, b_, c_, d_, sl, buffer + (i * 2), numFrames - i, 2, drivePre, drivePost);
		singleSteps<kDrive>(a_, b_, c_, d_, sr, buffer + (i * 2) + 1, numFrames - i, 2, drivePre, drivePost);
	}
}

void MatrixLadder::process(q31_t* buffer, int32_t numSamples, int32_t stride) {
	if (numSamples <= 0) {
		return;
	}
	float32x4_t s = state_;
	bool const agc = hasParams_ && needsAgc();
	float const maxG = std::max(targetG_, currentG_);
	bool const sweeping = hasParams_ && (numSamples > kSubBlock) && (std::abs(targetG_ - currentG_) > (0.03f * maxG));
	bool const hasDrive = drive_ > 0.f;

	if (agc || sweeping) {
		int32_t const numChunks = (numSamples + kSubBlock - 1) / kSubBlock;
		float const invChunks = 1.f / static_cast<float>(numChunks);
		float const startG = currentG_;
		int32_t done = 0;
		for (int32_t chunk = 1; done < numSamples; chunk++) {
			int32_t const n = std::min(kSubBlock, numSamples - done);
			if (sweeping) {
				currentG_ = startG + ((targetG_ - startG) * (static_cast<float>(chunk) * invChunks));
			}
			else {
				currentG_ = targetG_;
			}
			float kEff = targetK_;
			if (agc) {
				float const peak = statePeak(s);
				if (wantsSelfOsc(targetTopology_, targetK_) && peak < 1e-7f) {
					s = vsetq_lane_f32(1e-4f, s, 0);
				}
				kEff = computeAgcK(peak);
			}
			configureMatrices(targetTopology_, currentG_, kEff);
			if (hasDrive) {
				processBlock<true>(buffer + (done * stride), n, stride, s);
			}
			else {
				processBlock<false>(buffer + (done * stride), n, stride, s);
			}
			done += n;
		}
		currentG_ = targetG_;
	}
	else {
		if (hasParams_ && currentG_ != targetG_) {
			currentG_ = targetG_;
			configureMatrices(targetTopology_, currentG_, targetK_);
		}
		if (hasDrive) {
			processBlock<true>(buffer, numSamples, stride, s);
		}
		else {
			processBlock<false>(buffer, numSamples, stride, s);
		}
	}
	state_ = sane(s);
}

void MatrixLadder::processStereo(q31_t* buffer, int32_t numFrames) {
	if (numFrames <= 0) {
		return;
	}
	float32x4_t sl = state_;
	float32x4_t sr = stateR_;
	bool const agc = hasParams_ && needsAgc();
	float const maxG = std::max(targetG_, currentG_);
	bool const sweeping = hasParams_ && (numFrames > kSubBlock) && (std::abs(targetG_ - currentG_) > (0.03f * maxG));
	bool const hasDrive = drive_ > 0.f;

	if (agc || sweeping) {
		int32_t const numChunks = (numFrames + kSubBlock - 1) / kSubBlock;
		float const invChunks = 1.f / static_cast<float>(numChunks);
		float const startG = currentG_;
		int32_t done = 0;
		for (int32_t chunk = 1; done < numFrames; chunk++) {
			int32_t const n = std::min(kSubBlock, numFrames - done);
			if (sweeping) {
				currentG_ = startG + ((targetG_ - startG) * (static_cast<float>(chunk) * invChunks));
			}
			else {
				currentG_ = targetG_;
			}
			float kEff = targetK_;
			if (agc) {
				float const peakL = statePeak(sl);
				float const peakR = statePeak(sr);
				if (wantsSelfOsc(targetTopology_, targetK_)) {
					if (peakL < 1e-7f) {
						sl = vsetq_lane_f32(1e-4f, sl, 0);
					}
					if (peakR < 1e-7f) {
						sr = vsetq_lane_f32(1e-4f, sr, 0);
					}
				}
				kEff = computeAgcK(std::max(peakL, peakR));
			}
			configureMatrices(targetTopology_, currentG_, kEff);
			if (hasDrive) {
				processStereoBlock<true>(buffer + (done * 2), n, sl, sr);
			}
			else {
				processStereoBlock<false>(buffer + (done * 2), n, sl, sr);
			}
			done += n;
		}
		currentG_ = targetG_;
	}
	else {
		if (hasParams_ && currentG_ != targetG_) {
			currentG_ = targetG_;
			configureMatrices(targetTopology_, currentG_, targetK_);
		}
		if (hasDrive) {
			processStereoBlock<true>(buffer, numFrames, sl, sr);
		}
		else {
			processStereoBlock<false>(buffer, numFrames, sl, sr);
		}
	}
	state_ = sane(sl);
	stateR_ = sane(sr);
}

void MatrixLadder::processTree(q31_t* buffer, int32_t numSamples, int32_t stride) {
	float32x4_t s = state_;
	singleSteps<false>(a_, b_, c_, d_, s, buffer, numSamples, stride);
	state_ = sane(s);
}

} // namespace deluge::dsp::filter
