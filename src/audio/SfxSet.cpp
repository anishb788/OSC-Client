// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/SfxSet.h"

namespace audio::sfxset {
namespace {
// A short sine "blip" gliding f0 -> f1 with a fast attack and an exponential decay over its length, with a quiet octave on top.
synth::Patch blip(float f0, float f1, float seconds, float gain) {
	synth::Tone t;
	t.f0 = f0;
	t.f1 = f1;
	t.harmonics[0] = 0.8f; // float values: the weights the samples have always had
	t.harmonics[1] = 0.2f;
	t.env.attack = 0.004f;
	t.env.decay = 5.0f;
	t.env.clock = synth::Clock::Length;
	synth::Patch p;
	p.seconds = seconds;
	p.tones = {t};
	p.gain = gain;
	return p;
}

// The HOME menu chime (original, not a sample of anything): two soft bell-like notes a fifth apart, the second starting 70 ms after the first,
// each with a couple of quiet overtones and a gentle decay.
synth::Patch chime(float gain) {
	synth::Patch p;
	p.seconds = 0.55f;
	p.gain = gain;
	p.fadeOutMs = 10; // the decay has not quite reached zero at the end: no click when it stops
	const struct { float freq, start; } notes[] = {{1046.5f, 0.0f}, {1568.0f, 0.07f}}; // C6, G6
	for (const auto& note : notes) {
		synth::Tone t;
		t.start = note.start;
		t.f0 = t.f1 = note.freq;
		t.harmonics[0] = 0.75;
		t.harmonics[1] = 0.18;
		t.harmonics[2] = 0.07;
		t.level = 0.5f;
		t.env.attack = 0.003f;
		t.env.decay = 7.0f;
		p.tones.push_back(t);
	}
	return p;
}
} // namespace

int candidates(Sfx) { return 1; }

synth::Patch patch(Sfx s, int /*candidate*/) {
	switch (s) {
	case Sfx::Hover: return blip(1900, 2100, 0.035f, 0.10f);
	case Sfx::Select:
	case Sfx::Key: // the keyboard's own sound comes with H15c; until then it is Select's
		return blip(880, 1320, 0.09f, 0.22f);
	case Sfx::Back: return blip(1100, 700, 0.09f, 0.20f);
	case Sfx::Page: return blip(1250, 1500, 0.06f, 0.14f);
	case Sfx::Error: return blip(320, 260, 0.16f, 0.25f);
	case Sfx::Home: return chime(0.32f);
	case Sfx::Count: break;
	}
	return {};
}
} // namespace audio::sfxset
