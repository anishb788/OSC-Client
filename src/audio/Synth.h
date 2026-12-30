// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15a: the UI sound synthesizer. Pure (no SDL, host-tested by tests/synth_test.cpp): a Patch describes one sound, render() makes it as mono
// signed 16-bit samples at the mixer rate. Every sound is made here from numbers of our own; nothing is sampled.
//
// The arithmetic of render() is deliberately fixed: the gains in audio/SfxSet.cpp and the levels synth_test pins were measured with it. On the Wii
// the compiler fuses multiply-adds, so a reordered expression can move a sample by one step; a DEBUGTOOLS build logs each chunk's md5 at start
// ("Audio: sound chunk <n> md5 <hex>", n in the order of audio::Sfx) to compare two builds' sounds on the console.
#pragma once
#include <cstdint>
#include <vector>

namespace synth {
inline constexpr int kRate = 48000;
inline constexpr int kHarmonics = 5; // x1 .. x5 of a tone's pitch

// What the decay rates of an Envelope count: seconds, or the whole length of the tone / noise (so a rate of 5 ends at e^-5 whatever the length).
enum class Clock { Seconds, Length };

// A linear rise over `attack`, full until `hold`, then an exponential decay. With `tail` > 0 that share of the level dies at `tailDecay` instead
// (a quick drop into a long quiet ring). The decay is counted from the start (or from the end of the hold), not from the end of the attack.
struct Envelope {
	float attack = 0;  // seconds; 0 = at once
	float hold = 0;    // seconds from the start before the decay begins
	float decay = 0;   // e^-(decay * t), t in `clock` units
	float tail = 0;    // 0..1
	float tailDecay = 0;
	Clock clock = Clock::Seconds;
};

// One note: a sine and its overtones, gliding from f0 to f1 (Hz) over its length. A second note or a second hit is another Tone with a `start`.
struct Tone {
	float start = 0;   // seconds into the patch
	float seconds = 0; // 0 = to the end of the patch
	float f0 = 0, f1 = 0;
	double harmonics[kHarmonics] = {1, 0, 0, 0, 0}; // weights of x1 .. x5 (only odd ones: hollow, woody)
	float level = 1;
	Envelope env;
};

// A burst of seeded white noise through a simple band filter (one-pole high-pass at lowHz, one-pole low-pass at highHz; 0 = that side open).
struct Noise {
	float start = 0;
	float seconds = 0; // 0 = to the end of the patch
	float level = 0;
	float lowHz = 0, highHz = 0;
	uint32_t seed = 1; // the same seed gives the same samples
	Envelope env;
};

struct Patch {
	float seconds = 0; // the whole sound's length
	std::vector<Tone> tones;
	std::vector<Noise> noises;
	float hitAt = 0;    // a second hit: the whole mix once more, this many seconds later ...
	float hitLevel = 0; // ... at this level (0 = none)
	float gain = 1;     // applied to the mix; the result is clipped to full scale
	int fadeOutMs = 0;  // a linear fade over the last milliseconds (for a sound whose decay has not reached silence at its end)
};

// The envelope at sample `k` of a tone or noise `len` samples long. `bySamples`: the attack is counted in samples (gliding tones and noise),
// otherwise in seconds (steady tones).
float envelopeAt(const Envelope& e, int k, int len, bool bySamples);

std::vector<int16_t> render(const Patch& p);

// How loud a rendered sound is, over its audible part (from the first to the last sample above -60 dB of full scale), so that one sound can be
// compared with another. Levels are in dB of full scale (0 = the largest sample); a silent buffer gives kSilentDb and 0 seconds.
inline constexpr float kSilentDb = -120;
struct Loudness {
	float rmsDb = kSilentDb;
	float peakDb = kSilentDb;
	float seconds = 0; // the audible part's length
};
Loudness loudness(const std::vector<int16_t>& pcm);
} // namespace synth
