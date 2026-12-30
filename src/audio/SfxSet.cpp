// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/SfxSet.h"

#include <initializer_list>

namespace audio::sfxset {
namespace {
using synth::Noise;
using synth::Patch;
using synth::Tone;

// The gains, one per sound, in full-scale units. Each was found once (M5 H15b) so that the sound's RMS equalled that of the version 0.5.0 sound
// with the same role; on top of that the user chose, listening on the TV (M5 H15c): Back +4.0 dB, Error +3.4 dB, Page +2.1 dB, Hover +1.6 dB.
constexpr float kHoverGain = 0.0433630645f;
constexpr float kSelectGain = 0.102326848f;
constexpr float kBackGain = 0.151421368f;
constexpr float kPageGain = 0.0864052474f;
constexpr float kErrorGain = 0.133618906f;
constexpr float kHomeGain = 0.121183634f;
constexpr float kKeyGain = 0.141104579f;

// A steady tone: `odd3` and `odd5` are the weights of x3 and x5 (the hollow, woody colour of the set). `attack` in seconds, then full until `hold`,
// then e^-(decay * seconds).
Tone tone(float hz, float level, float attack, float hold, float decay, double odd3 = 0, double odd5 = 0) {
	Tone t;
	t.f0 = t.f1 = hz;
	t.harmonics[2] = odd3;
	t.harmonics[4] = odd5;
	t.level = level;
	t.env.attack = attack;
	t.env.hold = hold;
	t.env.decay = decay;
	return t;
}

// The same with a long quiet ring under it: `share` of the level dies at `ringDecay` instead.
Tone ringing(Tone t, float share, float ringDecay) {
	t.env.tail = share;
	t.env.tailDecay = ringDecay;
	return t;
}

Tone at(float start, Tone t) {
	t.start = start;
	return t;
}

Noise noise(float seconds, float level, float lowHz, float highHz, float decay, uint32_t seed) {
	Noise n;
	n.seconds = seconds;
	n.level = level;
	n.lowHz = lowHz;
	n.highHz = highHz;
	n.seed = seed;
	n.env.decay = decay;
	return n;
}

Patch make(float seconds, int fadeOutMs, float gain, std::initializer_list<Tone> tones, std::initializer_list<Noise> noises = {}) {
	Patch p;
	p.seconds = seconds;
	p.fadeOutMs = fadeOutMs;
	p.tones = tones;
	p.noises = noises;
	p.gain = gain;
	return p;
}

// A soft, rounded blip at A5, the quietest and shortest of the set.
Patch hover() { return make(0.045f, 8, kHoverGain, {tone(880, 1, 0.006f, 0.010f, 90, 0.08)}); }

// A soft woody G5 (x3, x5): full for 150 ms, then a long quiet tail to 900 ms.
Patch select() { return make(0.90f, 80, kSelectGain, {ringing(tone(784, 1, 0.005f, 0.15f, 16, 0.22, 0.07), 0.24f, 3.2f)}); }

// A pure low D4 with a soft attack and a smooth decay.
Patch back() { return make(0.27f, 40, kBackGain, {tone(293.7f, 1, 0.015f, 0.030f, 13)}); }

// A light step up, D5 to F#5.
Patch page() {
	const auto note = [](float start, float hz, float level) {
		Tone t = at(start, tone(hz, level, 0.004f, 0.008f, 65, 0.16));
		t.seconds = 0.070f;
		return t;
	};
	return make(0.120f, 15, kPageGain, {note(0, 587.3f, 0.8f), note(0.050f, 740, 1)});
}

// Two low knocks on one pitch (G3), each with a second, detuned note that beats against it (slightly rough).
Patch error() {
	Patch p = make(0.32f, 30, kErrorGain, {});
	const auto knock = [&p](float start, float seconds) {
		Tone t = at(start, tone(196, 1, 0.012f, 0.050f, 22, 0.22, 0.22 / 4));
		t.seconds = seconds;
		p.tones.push_back(t);
		t.f0 = t.f1 = 196 + 13;
		t.level = 0.45f;
		p.tones.push_back(t);
	};
	knock(0, 0.11f);
	knock(0.140f, 0.18f);
	return p;
}

// The HOME menu chime: A5, then E6 240 ms later, both ringing to 875 ms.
Patch home() {
	return make(0.875f, 90, kHomeGain, {tone(880, 1, 0.005f, 0.02f, 4.5f), at(0.240f, tone(1320, 0.9f, 0.005f, 0.02f, 4.5f))});
}

// A keyboard key: a sharp transient, a body of unrelated tones (so that it is a knock, not a note) and a short hissing tail; all of it again
// 10 ms later (the key bottoming out).
Patch key() {
	Patch p = make(0.075f, 8, kKeyGain, {tone(710, 0.60f, 0.0005f, 0, 75), tone(1090, 0.50f, 0.0005f, 0, 85), tone(1430, 0.35f, 0.0005f, 0, 95)},
	               {noise(0.004f, 0.90f, 1500, 0, 600, 11), noise(0, 0.25f, 5500, 0, 34, 12)});
	p.hitAt = 0.010f;
	p.hitLevel = 0.75f;
	return p;
}
} // namespace

synth::Patch patch(Sfx s) {
	switch (s) {
	case Sfx::Hover: return hover();
	case Sfx::Select: return select();
	case Sfx::Back: return back();
	case Sfx::Page: return page();
	case Sfx::Error: return error();
	case Sfx::Home: return home();
	case Sfx::Key: return key();
	case Sfx::Count: break;
	}
	return {};
}
} // namespace audio::sfxset
