// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15b: the candidate sounds (audio/SfxCandidates): how many, how long, how loud next to today's, the pitches of Back and HOME, Key's noise
// burst and high-frequency tail, Select's odd harmonics, and that they come out the same every time.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "Check.h"
#include "audio/SfxCandidates.h"
#include "audio/SfxSet.h"

using audio::Sfx;
using Pcm = std::vector<int16_t>;
constexpr int kSounds = (int)Sfx::Count;

static Pcm make(Sfx s, int c) { return synth::render(audio::sfxcand::patch(s, c)); }
static float msLong(const Pcm& p) { return (float)p.size() * 1000.0f / synth::kRate; }

// The power of [from, to) (seconds) at one frequency (Goertzel).
static double power(const Pcm& pcm, float from, float to, double hz) {
	const size_t a = (size_t)(from * synth::kRate), b = std::min(pcm.size(), (size_t)(to * synth::kRate));
	const double k = 2.0 * std::cos(2.0 * M_PI * hz / synth::kRate);
	double s1 = 0, s2 = 0;
	for (size_t i = a; i < b; i++) {
		const double s0 = pcm[i] + k * s1 - s2;
		s2 = s1;
		s1 = s0;
	}
	return s1 * s1 + s2 * s2 - k * s1 * s2;
}

// The energy of [from, to) (seconds) above `hz`, and all of it (every bin of a DFT of that stretch).
struct Energy {
	double above = 0, all = 0;
};
static Energy energy(const Pcm& pcm, float from, float to, double hz) {
	const size_t a = std::min(pcm.size(), (size_t)(from * synth::kRate)), b = std::min(pcm.size(), (size_t)(to * synth::kRate)), n = b - a;
	Energy out;
	for (size_t bin = 1; bin < n / 2; bin++) {
		const double f = (double)bin * synth::kRate / (double)n;
		const double e = power(pcm, from, to, f);
		out.all += e;
		if (f > hz) out.above += e;
	}
	return out;
}

static double shareAbove(const Pcm& pcm, float from, double hz) {
	const Energy e = energy(pcm, from, 10.0f, hz);
	return e.all > 0 ? e.above / e.all : 0;
}

// The strongest frequency of [from, to), to 1 Hz, between lo and hi.
static double pitch(const Pcm& pcm, float from, float to, int lo = 100, int hi = 4000) {
	int best = lo;
	double most = 0;
	for (int hz = lo; hz <= hi; hz++) {
		const double e = power(pcm, from, to, hz);
		if (e > most) most = e, best = hz;
	}
	return best;
}

static float rmsDb(const Pcm& pcm, float from, float to) {
	const Pcm part(pcm.begin() + (long)(from * synth::kRate), pcm.begin() + (long)std::min((size_t)(to * synth::kRate), pcm.size()));
	return synth::loudness(part).rmsDb;
}

static void testSet() {
	for (int s = 0; s < kSounds; s++) {
		const Sfx sfx = (Sfx)s;
		const int count = audio::sfxcand::count(sfx);
		CHECK(count >= 3 && count <= 4); // today's and 2 or 3 new ones
		const Pcm today = make(sfx, 0);
		CHECK(today == synth::render(audio::sfxset::patch(sfx))); // candidate 0 is the live sound, untouched
		CHECK(make(sfx, -1) == today && make(sfx, count) == today);
		const float target = synth::loudness(today).rmsDb;
		for (int c = 1; c < count; c++) {
			const Pcm pcm = make(sfx, c);
			const synth::Loudness l = synth::loudness(pcm);
			CHECK(pcm != today);
			CHECK(!pcm.empty() && msLong(pcm) <= 1000.0f);
			CHECK(std::fabs(l.rmsDb - target) <= 0.1f);
			CHECK(l.peakDb < -0.5f);                                       // the matching never pushes it into clipping
			// No click at the ends. Key starts on its noise transient: that snap is the point.
			CHECK(std::abs((int)pcm.back()) < 100 && std::abs((int)pcm.front()) < (sfx == Sfx::Key ? 6000 : 500));
			CHECK(pcm == make(sfx, c));                                    // the same every time, the noise included
			CHECK(audio::sfxcand::note(sfx, c)[0] != 0);
		}
	}
}

static void testLengths() {
	const auto between = [](Sfx s, float lo, float hi) {
		for (int c = 1; c < audio::sfxcand::count(s); c++) {
			const float ms = msLong(make(s, c));
			CHECK(ms >= lo && ms <= hi);
		}
	};
	between(Sfx::Key, 70, 80);
	between(Sfx::Hover, 15, 50);
	between(Sfx::Page, 60, 130);
	between(Sfx::Back, 230, 300);
	between(Sfx::Error, 250, 400);
	between(Sfx::Select, 500, 950);
	between(Sfx::Home, 850, 900);
	// Hover is the quietest and the shortest.
	for (int c = 1; c < audio::sfxcand::count(Sfx::Hover); c++)
		for (int s = 0; s < kSounds; s++)
			if ((Sfx)s != Sfx::Hover) CHECK(make(Sfx::Hover, c).size() < make((Sfx)s, c).size());
}

// Back is a low D4; the third one bends down into it.
static void testBack() {
	for (int c = 1; c < audio::sfxcand::count(Sfx::Back); c++) {
		const Pcm pcm = make(Sfx::Back, c);
		const double early = pitch(pcm, 0.02f, 0.10f), late = pitch(pcm, 0.14f, 0.22f);
		std::printf("  back %d: %.0f Hz, then %.0f Hz\n", c, early, late);
		CHECK(late >= 280 && late <= 305);
		if (c < 3) CHECK(early >= 285 && early <= 302);
		else CHECK(early >= 310 && early <= 340 && early > late + 15);
	}
}

// HOME: A5 (880 Hz), and 240 ms later E6 (1320 Hz) a fifth above it.
static void testHome() {
	for (int c = 1; c < audio::sfxcand::count(Sfx::Home); c++) {
		const Pcm pcm = make(Sfx::Home, c);
		const double first = pitch(pcm, 0.02f, 0.22f), second = pitch(pcm, 0.26f, 0.46f);
		std::printf("  home %d: %.0f Hz, then %.0f Hz\n", c, first, second);
		CHECK(first >= 872 && first <= 888);
		CHECK(second >= 1310 && second <= 1330);
		// Not there just before 240 ms, there just after.
		CHECK(power(pcm, 0.245f, 0.260f, 1320) > 50 * power(pcm, 0.222f, 0.237f, 1320));
	}
}

static void testKey() {
	for (int c = 1; c < audio::sfxcand::count(Sfx::Key); c++) {
		const Pcm pcm = make(Sfx::Key, c);
		const double tail = shareAbove(pcm, 0.040f, 4000), body = shareAbove(pcm, 0, 4000);
		std::printf("  key %d: above 4 kHz %.2f after 40 ms, %.2f over all of it\n", c, tail, body);
		CHECK(tail >= 0.22 && tail <= 0.45); // about a third
		CHECK(body < tail);                  // the body is below; the hiss is what is left
		CHECK(rmsDb(pcm, 0, 0.020f) > rmsDb(pcm, 0.040f, 0.060f) + 10); // a sharp start, a quiet tail
		const synth::Patch p = audio::sfxcand::patch(Sfx::Key, c);
		CHECK(p.hitAt >= 0.008f && p.hitAt <= 0.012f && p.hitLevel > 0.5f); // the second hit
	}
	// Key 1's snap: a burst of noise in the first 4 ms, far stronger above 4 kHz than what follows it before the second hit (the tail's hiss
	// alone is about as strong in both).
	const Pcm clack = make(Sfx::Key, 1);
	const double burst = energy(clack, 0, 0.004f, 4000).above, after = energy(clack, 0.005f, 0.009f, 4000).above;
	std::printf("  key 1: above 4 kHz, first 4 ms %.1f times 5-9 ms\n", burst / after);
	CHECK(burst > 3 * after);
}

static void testSelect() {
	for (int c = 1; c < audio::sfxcand::count(Sfx::Select); c++) {
		const Pcm pcm = make(Sfx::Select, c);
		const double f = audio::sfxcand::patch(Sfx::Select, c).tones[0].f0;
		CHECK(f >= 750 && f <= 850);
		const double one = power(pcm, 0.01f, 0.11f, f), two = power(pcm, 0.01f, 0.11f, 2 * f), three = power(pcm, 0.01f, 0.11f, 3 * f),
		             four = power(pcm, 0.01f, 0.11f, 4 * f), five = power(pcm, 0.01f, 0.11f, 5 * f);
		CHECK(three > one * 0.005 && three < one * 0.25); // hollow: x3 and x5 under the fundamental ...
		CHECK(five > one * 0.0005 && five < three);
		CHECK(two < three * 0.01 && four < five * 0.1); // ... and no even ones
		const float end = msLong(pcm) / 1000.0f;
		CHECK(rmsDb(pcm, 0.01f, 0.05f) - rmsDb(pcm, 0.10f, 0.14f) < 2.0f);           // full past 100 ms
		CHECK(rmsDb(pcm, 0.01f, 0.05f) - rmsDb(pcm, end - 0.2f, end - 0.1f) > 14.0f); // then a quiet ring ...
		CHECK(rmsDb(pcm, end - 0.2f, end - 0.1f) > -55.0f);                          // ... that is still there near the end
	}
}

int main() {
	testSet();
	testLengths();
	testBack();
	testHome();
	testKey();
	testSelect();
	return checkReport("sfx_candidates_test");
}
