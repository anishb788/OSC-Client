// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15a: audio/Synth (envelopes, sweeps, noise, the second hit, loudness) and audio/SfxSet: today's sounds come out sample for sample as the two
// generators they replaced made them.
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

// ---- the old generators, as they were in Audio.cpp at version 0.5.0 (the reference; do not change them) ----
static Pcm oldBlip(float f0, float f1, float seconds, float gain) {
	constexpr int kSynthRate = 48000;
	int n = (int)(seconds * kSynthRate);
	Pcm out(n);
	double phase = 0;
	for (int i = 0; i < n; i++) {
		float t = (float)i / n;
		float f = f0 + (f1 - f0) * t;
		phase += 2.0 * M_PI * f / kSynthRate;
		float env = std::min(1.0f, i / (0.004f * kSynthRate)) * std::exp(-5.0f * t);
		float s = (float)std::sin(phase) * 0.8f + (float)std::sin(phase * 2) * 0.2f;
		out[i] = (int16_t)(s * env * gain * 32767);
	}
	return out;
}

static Pcm oldChime(float gain) {
	constexpr int kSynthRate = 48000;
	const float seconds = 0.55f;
	const struct { float freq, start; } notes[] = {{1046.5f, 0.0f}, {1568.0f, 0.07f}};
	int n = (int)(seconds * kSynthRate);
	std::vector<float> mix(n, 0.0f);
	for (auto& note : notes) {
		int s0 = (int)(note.start * kSynthRate);
		for (int i = s0; i < n; i++) {
			float t = (float)(i - s0) / kSynthRate;
			float env = std::min(1.0f, t / 0.003f) * std::exp(-7.0f * t);
			double w = 2.0 * M_PI * note.freq * t;
			mix[i] += (float)(std::sin(w) * 0.75 + std::sin(w * 2.0) * 0.18 + std::sin(w * 3.0) * 0.07) * env * 0.5f;
		}
	}
	const int fade = kSynthRate / 100;
	for (int i = 0; i < fade; i++) mix[n - fade + i] *= 1.0f - (float)(i + 1) / fade;
	Pcm out(n);
	for (int i = 0; i < n; i++) out[i] = (int16_t)(std::clamp(mix[i] * gain, -1.0f, 1.0f) * 32767);
	return out;
}

static void expectSame(const char* name, Sfx s, const Pcm& old) {
	const Pcm now = synth::render(audio::sfxset::patch(s));
	int differ = 0, worst = 0;
	for (size_t i = 0; i < std::min(now.size(), old.size()); i++) {
		const int d = std::abs(now[i] - old[i]);
		differ += d != 0;
		worst = std::max(worst, d);
	}
	std::printf("  %-6s %zu samples (was %zu), %d differ, largest difference %d\n", name, now.size(), old.size(), differ, worst);
	CHECK(now == old);
}

static void testTodaysSounds() {
	expectSame("hover", Sfx::Hover, oldBlip(1900, 2100, 0.035f, 0.10f));
	expectSame("select", Sfx::Select, oldBlip(880, 1320, 0.09f, 0.22f));
	expectSame("back", Sfx::Back, oldBlip(1100, 700, 0.09f, 0.20f));
	expectSame("page", Sfx::Page, oldBlip(1250, 1500, 0.06f, 0.14f));
	expectSame("error", Sfx::Error, oldBlip(320, 260, 0.16f, 0.25f));
	expectSame("home", Sfx::Home, oldChime(0.32f));
	expectSame("key", Sfx::Key, oldBlip(880, 1320, 0.09f, 0.22f)); // Select's, until H15c
	for (int i = 0; i < (int)Sfx::Count; i++) CHECK(audio::sfxset::candidates((Sfx)i) == 1);
}

static bool close(float a, float b, float tolerance) { return std::fabs(a - b) <= tolerance; }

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

// The on-screen keyboard's keys play Sfx::Key and not the button's click (the screen is not linkable here, so its source is read).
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
	const std::string body = src.substr(from, src.find("\n\t}", from) - from);
	const size_t silence = body.find("ui.silenceNextActivation()"), pill = body.find("pillButton("), sound = body.find("audio::play(audio::Sfx::Key)");
	CHECK(silence != std::string::npos && pill != std::string::npos && sound != std::string::npos && silence < pill && pill < sound);
}

int main() {
	testTodaysSounds();
	testEnvelope();
	testTones();
	testNoise();
	testSecondHit();
	testLoudness();
	testKeyboardPlaysKey();
	return checkReport("synth_test");
}
