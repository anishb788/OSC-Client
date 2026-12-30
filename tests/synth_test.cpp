// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15a / H15c: audio/Synth (envelopes, sweeps, noise, the second hit, loudness) and audio/SfxSet, the live sounds: their lengths, loudness,
// pitches, and Key's transient and tail.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "Check.h"
#include "audio/SfxSet.h"
#include "audio/Synth.h"

using audio::Sfx;
using Pcm = std::vector<int16_t>;

static bool close(float a, float b, float tolerance) { return std::fabs(a - b) <= tolerance; }

// ---- the live set (audio/SfxSet): the user's picks from the H15b candidates ----
static Pcm live(Sfx s) { return synth::render(audio::sfxset::patch(s)); }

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

// The strongest frequency of [from, to), to 1 Hz.
static double pitch(const Pcm& pcm, float from, float to) {
	int best = 100;
	double most = 0;
	for (int hz = 100; hz <= 4000; hz++) {
		const double e = power(pcm, from, to, hz);
		if (e > most) most = e, best = hz;
	}
	return best;
}

static float rmsDb(const Pcm& pcm, float from, float to) {
	const Pcm part(pcm.begin() + (long)(from * synth::kRate), pcm.begin() + (long)std::min((size_t)(to * synth::kRate), pcm.size()));
	return synth::loudness(part).rmsDb;
}

// FNV-1a (64 bit) over the samples, low byte first.
static uint64_t fnv1a(const Pcm& pcm) {
	uint64_t h = 14695981039346656037ull;
	for (int16_t v : pcm) {
		const uint16_t u = (uint16_t)v;
		h = (h ^ (u & 0xff)) * 1099511628211ull;
		h = (h ^ (u >> 8)) * 1099511628211ull;
	}
	return h;
}

// Lengths (and so the memory on the console, 4 bytes a sample), the baked gains, the loudness they give and a hash of every sample as rendered on
// the PC. The hash catches any change to a sound that the other checks would let through. After a deliberate change of a sound, or one of the
// compiler's float arithmetic or libm, pin the new value (the failing run prints it).
static void testLiveSet() {
	const struct {
		Sfx sound;
		size_t samples;
		float gain, rmsDb, peakDb;
		uint64_t hash;
	} set[] = {
	    {Sfx::Hover, 2160, 0.0433630645f, -35.77f, -27.98f, 0xb3a6b43b602e4d3full},
	    {Sfx::Select, 43200, 0.102326848f, -29.10f, -21.21f, 0xc5d143a45c89d67dull},
	    {Sfx::Back, 12960, 0.151421368f, -25.95f, -16.40f, 0xb35d7afdfe6ca57eull},
	    {Sfx::Page, 5760, 0.0864052474f, -31.39f, -22.26f, 0xd3aa046efba5ba75ull},
	    {Sfx::Error, 15360, 0.133618906f, -24.06f, -15.93f, 0xa45be305ae5e051dull},
	    {Sfx::Home, 42000, 0.121183634f, -27.09f, -16.41f, 0x342b95d181c9c3f9ull},
	    {Sfx::Key, 3600, 0.141104579f, -29.10f, -14.85f, 0x97157df48f24b2c3ull},
	};
	static_assert(sizeof set / sizeof set[0] == (size_t)Sfx::Count);
	size_t bytes = 0;
	for (const auto& e : set) {
		const Pcm pcm = live(e.sound);
		const synth::Loudness l = synth::loudness(pcm);
		bytes += pcm.size() * 4;
		CHECK(pcm.size() == e.samples);
		CHECK(audio::sfxset::patch(e.sound).gain == e.gain);
		CHECK(close(l.rmsDb, e.rmsDb, 0.05f) && close(l.peakDb, e.peakDb, 0.05f));
		CHECK(l.peakDb < -0.5f); // nothing clipped
		CHECK(pcm == live(e.sound)); // the same every time, the noise included
		if (fnv1a(pcm) != e.hash) std::printf("  sound %d: hash is now 0x%016llx\n", (int)e.sound, (unsigned long long)fnv1a(pcm));
		CHECK(fnv1a(pcm) == e.hash);
		// No click at the ends. Key starts on its noise transient: that snap is the point.
		CHECK(std::abs((int)pcm.back()) < 100 && std::abs((int)pcm.front()) < (e.sound == Sfx::Key ? 6000 : 500));
	}
	CHECK(bytes == 500160);
}

static void testPitches() {
	CHECK(close((float)pitch(live(Sfx::Hover), 0, 0.045f), 880, 8));
	CHECK(close((float)pitch(live(Sfx::Back), 0.02f, 0.22f), 294, 3)); // D4
	const Pcm page = live(Sfx::Page);
	CHECK(close((float)pitch(page, 0, 0.050f), 587, 12) && close((float)pitch(page, 0.070f, 0.120f), 740, 12)); // D5, F#5
	const Pcm error = live(Sfx::Error);
	for (float from : {0.0f, 0.140f}) { // two knocks on one low pitch, each beating
		const double f = pitch(error, from, from + 0.11f);
		CHECK(f >= 190 && f <= 212);
	}
	const Pcm home = live(Sfx::Home); // A5, and 240 ms later E6 a fifth above it
	CHECK(close((float)pitch(home, 0.02f, 0.22f), 880, 8) && close((float)pitch(home, 0.26f, 0.46f), 1320, 10));
	CHECK(power(home, 0.245f, 0.260f, 1320) > 50 * power(home, 0.222f, 0.237f, 1320));
}

// Select: a G5 with odd harmonics only, full past 100 ms, then a quiet ring that is still there near the end.
static void testSelect() {
	const Pcm pcm = live(Sfx::Select);
	const double f = 784;
	CHECK(close((float)pitch(pcm, 0.01f, 0.11f), (float)f, 3));
	const double one = power(pcm, 0.01f, 0.11f, f), two = power(pcm, 0.01f, 0.11f, 2 * f), three = power(pcm, 0.01f, 0.11f, 3 * f),
	             four = power(pcm, 0.01f, 0.11f, 4 * f), five = power(pcm, 0.01f, 0.11f, 5 * f);
	CHECK(three > one * 0.005 && three < one * 0.25);
	CHECK(five > one * 0.0005 && five < three);
	CHECK(two < three * 0.01 && four < five * 0.1);
	CHECK(rmsDb(pcm, 0.01f, 0.05f) - rmsDb(pcm, 0.10f, 0.14f) < 2.0f);
	CHECK(rmsDb(pcm, 0.01f, 0.05f) - rmsDb(pcm, 0.70f, 0.80f) > 14.0f);
	CHECK(rmsDb(pcm, 0.70f, 0.80f) > -55.0f);
}

// Key: its own sound (no longer Select's): a burst of noise, a second hit at 10 ms, and a short hissing tail.
static void testKey() {
	const Pcm pcm = live(Sfx::Key);
	CHECK(pcm != live(Sfx::Select));
	const Energy tail = energy(pcm, 0.040f, 10.0f, 4000), all = energy(pcm, 0, 10.0f, 4000);
	const double share = tail.above / tail.all;
	std::printf("  key: above 4 kHz %.2f after 40 ms, %.2f over all of it\n", share, all.above / all.all);
	CHECK(share >= 0.22 && share <= 0.45);  // about a third
	CHECK(all.above / all.all < share);     // the body is below; the hiss is what is left
	CHECK(rmsDb(pcm, 0, 0.020f) > rmsDb(pcm, 0.040f, 0.060f) + 10); // a sharp start, a quiet tail
	// The snap: far stronger above 4 kHz in the first 4 ms than what follows before the second hit (the tail's hiss alone is about as strong in both).
	CHECK(energy(pcm, 0, 0.004f, 4000).above > 3 * energy(pcm, 0.005f, 0.009f, 4000).above);
	const synth::Patch p = audio::sfxset::patch(Sfx::Key);
	CHECK(p.hitAt == 0.010f && p.hitLevel == 0.75f);
}

static void testEnvelope() {
	const int len = synth::kRate; // one second
	synth::Envelope e;
	CHECK(synth::envelopeAt(e, 0, len, true) == 1.0f && synth::envelopeAt(e, len - 1, len, false) == 1.0f);
	e.attack = 0.010f; // 480 samples
	for (bool bySamples : {true, false}) {
		CHECK(synth::envelopeAt(e, 0, len, bySamples) == 0.0f);
		CHECK(close(synth::envelopeAt(e, 240, len, bySamples), 0.5f, 1e-4f));
		CHECK(close(synth::envelopeAt(e, 480, len, bySamples), 1.0f, 1e-4f) && synth::envelopeAt(e, 4800, len, bySamples) == 1.0f);
	}
	e.hold = 0.2f;
	e.decay = 10.0f;
	CHECK(synth::envelopeAt(e, 9600, len, true) == 1.0f); // held to 200 ms
	CHECK(close(synth::envelopeAt(e, 9600 + 4800, len, true), std::exp(-1.0f), 1e-4f));
	// The tail: a quick drop into a quiet ring that dies slowly.
	synth::Envelope t;
	t.decay = 50.0f;
	t.tail = 0.2f;
	t.tailDecay = 2.0f;
	CHECK(close(synth::envelopeAt(t, 0, len, false), 1.0f, 1e-4f));
	CHECK(close(synth::envelopeAt(t, 24000, len, false), 0.2f * std::exp(-1.0f), 1e-4f));
	// A rate counted over the length ends at the same level whatever the length is.
	synth::Envelope l;
	l.decay = 5.0f;
	l.clock = synth::Clock::Length;
	CHECK(close(synth::envelopeAt(l, 2400, 4800, true), synth::envelopeAt(l, 24000, len, true), 1e-5f));
}

static synth::Patch tone(float f0, float f1, float seconds, float level) {
	synth::Tone t;
	t.f0 = f0;
	t.f1 = f1;
	t.level = level;
	synth::Patch p;
	p.seconds = seconds;
	p.tones = {t};
	return p;
}

// The frequency over [from, from + seconds), from the zero crossings (two to a period).
static float frequency(const Pcm& pcm, float from, float seconds) {
	const size_t a = (size_t)(from * synth::kRate), b = std::min(pcm.size(), a + (size_t)(seconds * synth::kRate));
	int crossings = 0;
	for (size_t i = a + 1; i < b; i++) crossings += (pcm[i - 1] < 0) != (pcm[i] < 0);
	return (float)crossings * 0.5f / ((float)(b - a) / synth::kRate);
}

static void testTones() {
	const Pcm steady = synth::render(tone(1000, 1000, 1.0f, 0.5f));
	CHECK(steady.size() == 48000);
	CHECK(close(frequency(steady, 0, 1.0f), 1000, 2));
	const Pcm up = synth::render(tone(400, 2000, 1.0f, 0.5f));
	// Over the first and last 50 ms a linear sweep averages the frequency at their middle.
	CHECK(close(frequency(up, 0, 0.05f), 440, 25));
	CHECK(close(frequency(up, 0.95f, 0.05f), 1960, 25));
	const Pcm down = synth::render(tone(2000, 400, 1.0f, 0.5f));
	CHECK(close(frequency(down, 0, 0.05f), 1960, 25) && close(frequency(down, 0.95f, 0.05f), 440, 25));
	// A later note starts where it says; before it there is silence.
	synth::Patch late = tone(1000, 1000, 0.5f, 0.5f);
	late.tones[0].start = 0.25f;
	late.tones[0].seconds = 0.1f;
	const Pcm l = synth::render(late);
	CHECK(std::all_of(l.begin(), l.begin() + 12000, [](int16_t v) { return v == 0; }));
	CHECK(std::all_of(l.begin() + 16800, l.end(), [](int16_t v) { return v == 0; }));
	CHECK(l[12012] > 16000);
	// Odd harmonics only: x3 alone sounds at three times the pitch.
	synth::Patch third = tone(300, 300, 1.0f, 0.5f);
	third.tones[0].harmonics[0] = 0;
	third.tones[0].harmonics[2] = 1;
	CHECK(close(frequency(synth::render(third), 0, 1.0f), 900, 2));
}

static void testNoise() {
	synth::Noise b;
	b.level = 0.5f;
	b.lowHz = 4000;
	b.highHz = 12000;
	b.seed = 1234;
	synth::Patch p;
	p.seconds = 0.5f;
	p.noises = {b};
	const Pcm a = synth::render(p);
	CHECK(a == synth::render(p)); // seeded: the same every time
	p.noises[0].seed = 1235;
	CHECK(a != synth::render(p));
	p.noises[0].seed = 1234;
	CHECK(synth::loudness(a).rmsDb > -30);
	// The band filter: fewer zero crossings without the high frequencies, more without the low ones (white noise is at about 12000 Hz by this count).
	p.noises[0].lowHz = 0;
	p.noises[0].highHz = 0;
	const float white = frequency(synth::render(p), 0, 0.5f);
	p.noises[0].highHz = 500;
	const float dull = frequency(synth::render(p), 0, 0.5f);
	p.noises[0].lowHz = 6000;
	p.noises[0].highHz = 0;
	const float bright = frequency(synth::render(p), 0, 0.5f);
	CHECK(close(white, 12000, 600) && dull < white / 3 && bright > white * 1.1f);
}

static void testSecondHit() {
	synth::Patch p = tone(1000, 1000, 0.1f, 0.5f);
	p.tones[0].seconds = 0.005f; // 240 samples
	p.hitAt = 0.010f;            // 480 samples
	p.hitLevel = 0.5f;
	const Pcm pcm = synth::render(p);
	CHECK(std::all_of(pcm.begin() + 240, pcm.begin() + 480, [](int16_t v) { return v == 0; }));
	bool echo = true;
	for (int i = 0; i < 240; i++) echo = echo && std::abs(pcm[480 + i] - pcm[i] / 2) <= 1;
	CHECK(echo);
	CHECK(std::all_of(pcm.begin() + 720, pcm.end(), [](int16_t v) { return v == 0; })); // one more hit, not a row of them
}

static void testLoudness() {
	const synth::Loudness l = synth::loudness(synth::render(tone(1000, 1000, 1.0f, 0.5f)));
	CHECK(close(l.peakDb, -6.02f, 0.05f));
	CHECK(close(l.rmsDb, -9.03f, 0.05f)); // a sine's RMS is its peak - 3 dB
	CHECK(close(l.seconds, 1.0f, 0.001f));
	synth::Patch padded = tone(1000, 1000, 1.0f, 0.5f);
	padded.tones[0].start = 0.3f;
	padded.tones[0].seconds = 0.2f;
	const synth::Loudness q = synth::loudness(synth::render(padded));
	CHECK(close(q.rmsDb, -9.03f, 0.1f) && close(q.seconds, 0.2f, 0.001f)); // the silence around it is not counted
	const synth::Loudness none = synth::loudness(Pcm(100, 0));
	CHECK(none.rmsDb == synth::kSilentDb && none.peakDb == synth::kSilentDb && none.seconds == 0);
	CHECK(synth::loudness({}).seconds == 0);
}

// The on-screen keyboard's keys play Sfx::Key and not the button's click, and a press never sounds twice (the screen is not linkable
// here, so its source is read).
static void testKeyboardPlaysKey() {
	std::string src;
	if (std::FILE* f = std::fopen("src/screens/SearchScreen.cpp", "rb")) {
		char buf[4096];
		for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) src.append(buf, n);
		std::fclose(f);
	}
	const size_t from = src.find("bool key(Ui& ui");
	CHECK(from != std::string::npos);
	if (from == std::string::npos) return;
	// key() itself is silent: its press's Select is silenced and the caller decides about Key.
	const std::string body = src.substr(from, src.find("\n\t}", from) - from);
	const size_t silence = body.find("ui.silenceNextActivation()"), pill = body.find("pillButton(");
	CHECK(silence != std::string::npos && pill != std::string::npos && silence < pill && body.find("audio::play") == std::string::npos);
	// Every key that is drawn plays Key; a typed key and Space only when append() takes it (else its Error is the only sound).
	int keys = 0;
	for (size_t at = src.find("if (key(ui, "); at != std::string::npos; at = src.find("if (key(ui, ", at + 1)) {
		const std::string line = src.substr(at, src.find('\n', at) - at);
		CHECK(line.find("audio::play(audio::Sfx::Key)") != std::string::npos);
		const size_t add = line.find("append(");
		CHECK(add == std::string::npos || add < line.find("audio::play("));
		keys++;
	}
	CHECK(keys == 5);
	// The Search button: silent press, then Error with nothing to open, else Select (only when the button itself was pressed).
	const size_t go = src.find("bool submit = pillButton("), hush = src.rfind("ui.silenceNextActivation();", go);
	CHECK(go != std::string::npos && hush != std::string::npos && go - hush < 80);
	const size_t err = src.find("audio::play(audio::Sfx::Error)", go), sel = src.find("if (clickedGo) audio::play(audio::Sfx::Select)", go);
	CHECK(err != std::string::npos && sel != std::string::npos && err < sel);
}

int main() {
	testLiveSet();
	testPitches();
	testSelect();
	testKey();
	testEnvelope();
	testTones();
	testNoise();
	testSecondHit();
	testLoudness();
	testKeyboardPlaysKey();
	return checkReport("synth_test");
}
