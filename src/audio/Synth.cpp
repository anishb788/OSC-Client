// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/Synth.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace synth {
namespace {
int samples(float seconds) { return (int)(seconds * kRate); }

// The samples [s0, s0 + len) a part with this start and length covers inside a buffer of n.
void span(float start, float seconds, int n, int& s0, int& len) {
	s0 = std::clamp(samples(start), 0, n);
	len = seconds > 0 ? std::min(samples(seconds), n - s0) : n - s0;
}

// The weighted sum of the harmonics at phase x. The second is multiplied first and the fundamental added to it: the order today's samples were
// made in (see the header).
template <typename T>
T harmonicSum(double x, const double (&w)[kHarmonics]) {
	T s = (T)std::sin(x * 2.0) * (T)w[1];
	s += (T)std::sin(x) * (T)w[0];
	for (int h = 2; h < kHarmonics; h++)
		if (w[h] != 0) s += (T)std::sin(x * (double)(h + 1)) * (T)w[h];
	return s;
}

// A gliding tone: the phase is accumulated sample by sample.
void addSweep(std::vector<float>& mix, int s0, int len, const Tone& t) {
	double phase = 0;
	for (int k = 0; k < len; k++) {
		const float pos = (float)k / len;
		const float f = t.f0 + (t.f1 - t.f0) * pos;
		phase += 2.0 * M_PI * f / kRate;
		const float env = envelopeAt(t.env, k, len, true);
		const float s = harmonicSum<float>(phase, t.harmonics);
		mix[s0 + k] += s * env * t.level;
	}
}

// A steady tone: the phase is computed from the time, so it does not drift over a long ring.
void addSteady(std::vector<float>& mix, int s0, int len, const Tone& t) {
	for (int k = 0; k < len; k++) {
		const float sec = (float)k / kRate;
		const float env = envelopeAt(t.env, k, len, false);
		const double w = 2.0 * M_PI * t.f0 * sec;
		mix[s0 + k] += (float)harmonicSum<double>(w, t.harmonics) * env * t.level;
	}
}

void addNoise(std::vector<float>& mix, int s0, int len, const Noise& b) {
	const auto coefficient = [](float hz) { return 1.0f - std::exp(-2.0f * (float)M_PI * hz / kRate); };
	const float low = b.lowHz > 0 ? coefficient(b.lowHz) : 0.0f, high = b.highHz > 0 ? coefficient(b.highHz) : 1.0f;
	uint32_t x = b.seed ? b.seed : 1; // xorshift32 never leaves 0
	float smoothed = 0, rumble = 0;
	for (int k = 0; k < len; k++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		const float white = (float)(x >> 8) / 8388608.0f - 1.0f; // -1 .. 1
		smoothed += high * (white - smoothed);
		rumble += low * (smoothed - rumble); // what is below lowHz (nothing while low is 0)
		mix[s0 + k] += (smoothed - rumble) * envelopeAt(b.env, k, len, true) * b.level;
	}
}
} // namespace

float envelopeAt(const Envelope& e, int k, int len, bool bySamples) {
	float rise = 1.0f;
	if (e.attack > 0) rise = std::min(1.0f, bySamples ? k / (e.attack * kRate) : ((float)k / kRate) / e.attack);
	float t = e.clock == Clock::Length ? (float)k / len : (float)k / kRate;
	if (e.hold > 0) t = std::max(0.0f, t - (e.clock == Clock::Length ? e.hold * kRate / len : e.hold));
	float level = std::exp(-e.decay * t);
	if (e.tail > 0) level = level * (1.0f - e.tail) + e.tail * std::exp(-e.tailDecay * t);
	return rise * level;
}

std::vector<int16_t> render(const Patch& p) {
	const int n = std::max(0, samples(p.seconds));
	std::vector<float> mix(n, 0.0f);
	for (const Tone& t : p.tones) {
		int s0 = 0, len = 0;
		span(t.start, t.seconds, n, s0, len);
		if (t.f0 != t.f1) addSweep(mix, s0, len, t);
		else addSteady(mix, s0, len, t);
	}
	for (const Noise& b : p.noises) {
		int s0 = 0, len = 0;
		span(b.start, b.seconds, n, s0, len);
		addNoise(mix, s0, len, b);
	}
	if (p.hitLevel != 0) {
		const int d = std::max(1, samples(p.hitAt));
		for (int i = n - 1; i >= d; i--) mix[i] += mix[i - d] * p.hitLevel; // from the end, so each sample adds the first hit only
	}
	const int fade = std::min(n, kRate * p.fadeOutMs / 1000);
	for (int i = 0; i < fade; i++) mix[n - fade + i] *= 1.0f - (float)(i + 1) / fade;
	std::vector<int16_t> out(n);
	for (int i = 0; i < n; i++) out[i] = (int16_t)(std::clamp(mix[i] * p.gain, -1.0f, 1.0f) * 32767);
	return out;
}

Loudness loudness(const std::vector<int16_t>& pcm) {
	constexpr int kAudible = 33; // -60 dB of 32767
	size_t first = 0, last = pcm.size();
	while (first < last && std::abs((int)pcm[first]) < kAudible) first++;
	while (last > first && std::abs((int)pcm[last - 1]) < kAudible) last--;
	Loudness out;
	if (first == last) return out;
	double squares = 0;
	int peak = 0;
	for (size_t i = first; i < last; i++) {
		squares += (double)pcm[i] * pcm[i];
		peak = std::max(peak, std::abs((int)pcm[i]));
	}
	const auto db = [](double v) { return (float)(20.0 * std::log10(v / 32767.0)); };
	out.rmsDb = db(std::sqrt(squares / (double)(last - first)));
	out.peakDb = db(peak);
	out.seconds = (float)(last - first) / kRate;
	return out;
}
} // namespace synth
