// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef OPENSHOP_DEBUGTOOLS
#include "audio/SfxCandidates.h"

#include <cmath>
#include <initializer_list>

#include "audio/SfxSet.h"

namespace audio::sfxcand {
namespace {
using synth::Noise;
using synth::Patch;
using synth::Tone;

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

Patch make(float seconds, int fadeOutMs, std::initializer_list<Tone> tones, std::initializer_list<Noise> noises = {}) {
	Patch p;
	p.seconds = seconds;
	p.fadeOutMs = fadeOutMs;
	p.tones = tones;
	p.noises = noises;
	p.gain = 0.25f; // only a starting point: matched() sets it
	return p;
}

// A second hit of the whole sound: the key bottoming out.
Patch twoHits(Patch p, float after, float level) {
	p.hitAt = after;
	p.hitLevel = level;
	return p;
}

// The new candidates of each sound, in the order of audio::Sfx.
constexpr int kSounds = (int)Sfx::Count;
constexpr int kNew = 3;

const char* const kNotes[kSounds][kNew] = {
    {"soft hollow blip at C6, 30 ms", "lower and rounder (A5), 45 ms, the softest colour", "tiny high tick (G6), 22 ms"},
    {"soft woody G5 (x3, x5), full 150 ms, long quiet tail to 900 ms", "hollower and a touch higher (G#5), the bright part fades first, 900 ms",
     "shorter and lighter (G5), ends at 550 ms"},
    {"pure low D4, 15 ms attack, smooth 270 ms decay", "D4 with a little hollow colour (easier to hear on small speakers), 270 ms",
     "a short downward bend into D4, 240 ms"},
    {"light step up, E5 to A5", "lower, softer step, D5 to F#5", "one smooth hollow glide upwards, 80 ms"},
    {"low two-step down (A3 to F3), slightly rough", "hollow two-step down (B3 to G3), smooth", "two low knocks on one pitch (G3), slightly rough"},
    {"clear A5 then E6 (240 ms later), both ring to 875 ms", "the same fifth with the hollow, woody colour", "bell-like: brighter strikes that soften as they ring"},
    {"clack: mid body, sharp start, second hit at 10 ms, noisy tail", "thock: lower, darker body, softer start", "click: brighter and lighter, more snap"},
};

Patch hover(int n) {
	switch (n) {
	case 1: return make(0.030f, 6, {tone(1046.5f, 1, 0.003f, 0.006f, 120, 0.18)});
	case 2: return make(0.045f, 8, {tone(880, 1, 0.006f, 0.010f, 90, 0.08)});
	default: return make(0.022f, 5, {tone(1568, 1, 0.002f, 0.004f, 170, 0.12)});
	}
}

Patch select(int n) {
	switch (n) {
	case 1: return make(0.90f, 80, {ringing(tone(784, 1, 0.005f, 0.15f, 16, 0.22, 0.07), 0.24f, 3.2f)});
	case 2: // the overtones as tones of their own, so that they can fade before the fundamental does
		return make(0.90f, 80, {ringing(tone(830.6f, 1, 0.005f, 0.17f, 18), 0.20f, 3.5f), tone(2491.8f, 0.34f, 0.005f, 0.06f, 11),
		                        tone(4153, 0.13f, 0.005f, 0.02f, 25)});
	default: return make(0.55f, 60, {ringing(tone(784, 1, 0.005f, 0.14f, 22, 0.20, 0.05), 0.22f, 5.5f)});
	}
}

Patch back(int n) {
	switch (n) {
	case 1: return make(0.27f, 40, {tone(293.7f, 1, 0.015f, 0.030f, 13)});
	case 2: return make(0.27f, 40, {tone(293.7f, 1, 0.015f, 0.030f, 13, 0.14, 0.04)});
	default: {
		Tone t = tone(340, 1, 0.012f, 0, 0, 0.08);
		t.f1 = 280;
		t.env.decay = 3.5f; // over the length (a gliding tone)
		t.env.clock = synth::Clock::Length;
		return make(0.24f, 50, {t});
	}
	}
}

Patch home(int n) {
	const float second = 0.240f;
	switch (n) {
	case 1: return make(0.875f, 90, {tone(880, 1, 0.005f, 0.02f, 4.5f), at(second, tone(1320, 0.9f, 0.005f, 0.02f, 4.5f))});
	case 2: return make(0.875f, 90, {tone(880, 1, 0.006f, 0.03f, 4.8f, 0.18, 0.05), at(second, tone(1320, 0.85f, 0.006f, 0.03f, 4.8f, 0.14, 0.03))});
	default:
		return make(0.875f, 90, {tone(880, 1, 0.003f, 0, 4.5f), tone(1760, 0.22f, 0.003f, 0, 11), tone(2640, 0.12f, 0.003f, 0, 16),
		                         at(second, tone(1320, 0.9f, 0.003f, 0, 4.5f)), at(second, tone(2640, 0.18f, 0.003f, 0, 11)),
		                         at(second, tone(3960, 0.08f, 0.003f, 0, 16))});
	}
}

Patch page(int n) {
	const auto note = [](float start, float seconds, float hz, float level) {
		Tone t = at(start, tone(hz, level, 0.004f, 0.008f, 65, 0.16));
		t.seconds = seconds;
		return t;
	};
	switch (n) {
	case 1: return make(0.100f, 12, {note(0, 0.060f, 659.3f, 0.8f), note(0.040f, 0.060f, 880, 1)});
	case 2: return make(0.120f, 15, {note(0, 0.070f, 587.3f, 0.8f), note(0.050f, 0.070f, 740, 1)});
	default: {
		Tone t = tone(660, 1, 0.008f, 0, 0, 0.14);
		t.f1 = 990;
		t.env.decay = 3.0f;
		t.env.clock = synth::Clock::Length;
		return make(0.080f, 20, {t});
	}
	}
}

Patch error(int n) {
	// One step: a hollow low note; `rough` adds a second, slightly detuned one that beats against it.
	const auto step = [](Patch& p, float start, float seconds, float hz, float rough, double odd3) {
		Tone t = at(start, tone(hz, 1, 0.012f, 0.050f, 22, odd3, odd3 / 4));
		t.seconds = seconds;
		p.tones.push_back(t);
		if (rough > 0) {
			Tone beat = t;
			beat.f0 = beat.f1 = hz + rough;
			beat.level = 0.45f;
			p.tones.push_back(beat);
		}
	};
	Patch p = make(0.32f, 30, {});
	switch (n) {
	case 1:
		step(p, 0, 0.14f, 220, 11, 0.16);
		step(p, 0.130f, 0.19f, 174.6f, 11, 0.16);
		break;
	case 2:
		step(p, 0, 0.14f, 246.9f, 0, 0.30);
		step(p, 0.130f, 0.19f, 196, 0, 0.30);
		break;
	default:
		step(p, 0, 0.11f, 196, 13, 0.22);
		step(p, 0.140f, 0.18f, 196, 13, 0.22);
		break;
	}
	return p;
}

// Key: a sharp transient, a body of unrelated tones (so that it is a knock, not a note) and a short hissing tail; all of it again 10 ms later.
Patch key(int n) {
	switch (n) {
	case 1:
		return twoHits(make(0.075f, 8, {tone(710, 0.60f, 0.0005f, 0, 75), tone(1090, 0.50f, 0.0005f, 0, 85), tone(1430, 0.35f, 0.0005f, 0, 95)},
		                    {noise(0.004f, 0.90f, 1500, 0, 600, 11), noise(0, 0.25f, 5500, 0, 34, 12)}),
		               0.010f, 0.75f);
	case 2:
		return twoHits(make(0.080f, 10, {tone(655, 0.80f, 0.001f, 0, 65), tone(905, 0.50f, 0.001f, 0, 75), tone(1275, 0.20f, 0.001f, 0, 95)},
		                    {noise(0.005f, 0.55f, 900, 6000, 500, 21), noise(0, 0.36f, 5000, 0, 32, 22)}),
		               0.011f, 0.85f);
	default:
		return twoHits(make(0.070f, 8, {tone(980, 0.45f, 0.0003f, 0, 95), tone(1480, 0.40f, 0.0003f, 0, 110), tone(2210, 0.18f, 0.0003f, 0, 140)},
		                    {noise(0.0035f, 1.0f, 3000, 0, 650, 31), noise(0, 0.10f, 6000, 0, 40, 32)}),
		               0.009f, 0.65f);
	}
}

Patch unmatched(Sfx s, int n) {
	switch (s) {
	case Sfx::Hover: return hover(n);
	case Sfx::Select: return select(n);
	case Sfx::Back: return back(n);
	case Sfx::Page: return page(n);
	case Sfx::Error: return error(n);
	case Sfx::Home: return home(n);
	case Sfx::Key: return key(n);
	case Sfx::Count: break;
	}
	return {};
}

// The gain that gives `p` the RMS of `s` as it is today. Measured twice: the audible part, which the RMS is taken over, moves a little with the gain.
float matched(Sfx s, Patch p) {
	const float target = synth::loudness(synth::render(sfxset::patch(s))).rmsDb;
	for (int pass = 0; pass < 2; pass++) p.gain *= std::pow(10.0f, (target - synth::loudness(synth::render(p)).rmsDb) / 20.0f);
	return p.gain;
}
} // namespace

int count(Sfx s) { return s == Sfx::Count ? 0 : 1 + kNew; }

synth::Patch patch(Sfx s, int candidate) {
	if (candidate < 1 || candidate >= count(s)) return sfxset::patch(s);
	static float gains[kSounds][kNew] = {}; // found once (two renders each); 0 = not yet. Main thread only.
	Patch p = unmatched(s, candidate);
	float& gain = gains[(int)s][candidate - 1];
	if (gain == 0) gain = matched(s, p);
	p.gain = gain;
	return p;
}

const char* note(Sfx s, int candidate) {
	if (candidate < 1 || candidate >= count(s)) return "today's sound, to compare with";
	return kNotes[(int)s][candidate - 1];
}
} // namespace audio::sfxcand
#endif
