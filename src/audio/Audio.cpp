#include "audio/Audio.h"

#include <SDL.h>
#include <SDL_mixer.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <new>
#include <vector>

#include "core/AudioInfo.h"
#include "core/Log.h"
#include "core/PerfPhase.h"
#include "core/ThreadPriority.h"

namespace audio {
namespace {
bool gOpen = false;
Mix_Music* gMusic = nullptr;
bool gMusicOn = true;
bool gMusicStarted = false; // Mix_PlayMusic has been called (a silent start leaves it false until music is switched on)
bool gSuspended = false;
Mix_Chunk* gSfx[(int)Sfx::Count] = {};
std::vector<uint8_t> gMusicData; // The music file held in memory (the default), kept alive while SDL_mixer decodes from it

constexpr int kSynthRate = 48000;
constexpr int kMusicVolume = MIX_MAX_VOLUME * 55 / 100;

// A short sine "blip" sweeping f0 -> f1 with a fast attack and exponential decay.
std::vector<Sint16> blip(float f0, float f1, float seconds, float gain) {
	int n = (int)(seconds * kSynthRate);
	std::vector<Sint16> out(n);
	double phase = 0;
	for (int i = 0; i < n; i++) {
		float t = (float)i / n;
		float f = f0 + (f1 - f0) * t;
		phase += 2.0 * M_PI * f / kSynthRate;
		float env = std::min(1.0f, i / (0.004f * kSynthRate)) * std::exp(-5.0f * t);
		float s = (float)std::sin(phase) * 0.8f + (float)std::sin(phase * 2) * 0.2f;
		out[i] = (Sint16)(s * env * gain * 32767);
	}
	return out;
}

// The HOME menu chime (original, not a sample of anything): two soft bell-like notes a fifth apart, the
// second starting 70 ms after the first, each with a couple of quiet overtones and a gentle decay.
std::vector<Sint16> chime(float gain) {
	const float seconds = 0.55f;
	const struct { float freq, start; } notes[] = {{1046.5f, 0.0f}, {1568.0f, 0.07f}}; // C6, G6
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
	// The decay has not quite reached zero at the end; a 10 ms linear fade-out avoids a click when it stops.
	const int fade = kSynthRate / 100;
	for (int i = 0; i < fade; i++) mix[n - fade + i] *= 1.0f - (float)(i + 1) / fade;
	std::vector<Sint16> out(n);
	for (int i = 0; i < n; i++) out[i] = (Sint16)(std::clamp(mix[i] * gain, -1.0f, 1.0f) * 32767);
	return out;
}

// Applies the combined state: music plays only when the user wants it and nothing suspends it.
void applyMusicState() {
	if (!gMusic) return;
	// The Mix_ calls take SDL's audio device lock, which the audio thread holds while its callback runs: perf=1 times the wait (a main-thread stall candidate).
	perfphase::LockWait wait("Mix_ pause/resume call (audio lock + call)");
	if (gMusicOn && !gSuspended) {
		if (!gMusicStarted) { Mix_PlayMusic(gMusic, -1); gMusicStarted = true; } // first switch-on after a silent start
		else Mix_ResumeMusic();
	} else if (gMusicStarted) {
		Mix_PauseMusic();
	}
	wait.acquired();
}

// Converts mono S16 at kSynthRate into the mixer's format.
Mix_Chunk* makeChunk(const std::vector<Sint16>& pcm) {
	int freq = 0, channels = 0;
	Uint16 format = 0;
	Mix_QuerySpec(&freq, &format, &channels);
	SDL_AudioCVT cvt;
	if (SDL_BuildAudioCVT(&cvt, AUDIO_S16SYS, 1, kSynthRate, format, (Uint8)channels, freq) < 0) return nullptr;
	cvt.len = (int)(pcm.size() * sizeof(Sint16));
	cvt.buf = (Uint8*)SDL_malloc(cvt.len * cvt.len_mult);
	SDL_memcpy(cvt.buf, pcm.data(), cvt.len);
	if (cvt.needed) SDL_ConvertAudio(&cvt);
	Mix_Chunk* c = Mix_QuickLoad_RAW(cvt.buf, cvt.needed ? cvt.len_cvt : cvt.len);
	if (c) c->allocated = 1; // let Mix_FreeChunk free the buffer
	return c;
}

#ifdef OPENSHOP_DEBUGTOOLS
// ---- Increment 18 Part 3: measuring the music crackle (DEBUGTOOLS builds only) ----
// Three probes, all written by the audio thread into plain atomics (no logging, locks or allocation there: a log call could wait for the main thread's
// synchronous debug-log write and so CAUSE the stall it is looking for) and printed by logDiag() on the main thread.
//  1. A post-mix callback (Mix_SetPostMix): it runs in the SDL audio thread after every mixed chunk. Its `len` is the chunk size, the time between two
//     calls shows whether the thread kept up, and the first call reads the thread's LWP priority.
//  2. (Wii) A music hook (Mix_HookMusic) that stamps the start of the callback and then calls SDL_mixer's own music mixer, `music_mixer` (a global symbol of
//     libSDL2_mixer.a's music.o, found with nm; the default hook, so nothing changes but the stamp). SDL_mixer's mix_channels calls the music hook first, before
//     it mixes the channels and runs the post-mix function, so post-mix time minus the stamp is the callback BODY: decode + resample + mix. A long body is a
//     decode / resample cost problem; a long gap with a short body is a wait (the audio thread did not get to run, or blocked on a lock / the card).
//  3. A timing wrapper around the music file's SDL_RWops: how long each read the decoder makes takes. A read that stalls behind an SD write by the
//     install worker would show here, and mixer gaps would follow.
#if defined(__wii__)
extern "C" void music_mixer(void* udata, Uint8* stream, int len);
#endif
struct Counts {
	uint32_t calls = 0, gap1 = 0, gap2 = 0, gap3 = 0, gap4 = 0, stalls = 0;
	uint32_t maxGapUs = 0;
	uint32_t bodyCount = 0, bodyMaxUs = 0;
	uint64_t bodySumUs = 0;
	uint32_t reads = 0, readBytes = 0, readMaxUs = 0, read10 = 0, read25 = 0, read50 = 0;
	void add(const Counts& o) {
		calls += o.calls; gap1 += o.gap1; gap2 += o.gap2; gap3 += o.gap3; gap4 += o.gap4; stalls += o.stalls;
		maxGapUs = std::max(maxGapUs, o.maxGapUs);
		bodyCount += o.bodyCount; bodySumUs += o.bodySumUs; bodyMaxUs = std::max(bodyMaxUs, o.bodyMaxUs);
		reads += o.reads; readBytes += o.readBytes; readMaxUs = std::max(readMaxUs, o.readMaxUs); read10 += o.read10; read25 += o.read25; read50 += o.read50;
	}
};
struct Diag {
	// Written by the audio thread:
	std::atomic<uint32_t> calls{0}, gap1{0}, gap2{0}, gap3{0}, gap4{0}; // gap <= 1.25 periods, late by <= 24 ms, <= 72 ms, > 72 ms
	std::atomic<uint32_t> maxGapUs{0};
	std::atomic<uint32_t> lenBytes{0};
	std::atomic<int> prioBase{-1}, prioEff{-1}, prioSeen{0}; // prioSeen is stored last with release ordering and read with acquire: the other three are valid once it is 1
	std::atomic<uint32_t> stallCount{0};
	std::atomic<uint32_t> stallAtMs[8] = {}, stallGapMs[8] = {};
	std::atomic<uint32_t> bodyCount{0}, bodyMaxUs{0};
	std::atomic<uint32_t> bodySumUs{0}; // 32-bit: a 32-bit PPC has no 64-bit atomics; 4294 s of callback time is far more than one report interval
	std::atomic<uint32_t> reads{0}, readBytes{0}, readMaxUs{0}, read10{0}, read25{0}, read50{0};
	uint64_t lastCounter = 0;  // audio thread only
	uint64_t startCounter = 0; // audio thread only: the music hook's stamp for this callback, 0 = none
	// Main thread only:
	uint32_t lastReportMs = 0;
	bool headerLogged = false, hookOn = false;
	Counts window;        // everything since the job window opened ("before job window" report), main thread only
	bool windowOpen = false;
	uint32_t windowStartMs = 0;
	int requestedFrames = 0, devRate = 48000, frameBytes = 4;
} gDiag;

void raiseMax(std::atomic<uint32_t>& a, uint32_t v) {
	uint32_t cur = a.load(std::memory_order_relaxed);
	while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

double usPerCounter() { return 1000000.0 / (double)SDL_GetPerformanceFrequency(); }

#if defined(__wii__)
void musicHook(void* udata, Uint8* stream, int len) {
	gDiag.startCounter = SDL_GetPerformanceCounter();
	music_mixer(udata, stream, len);
}
#endif

void postMix(void*, Uint8*, int len) {
	const uint64_t now = SDL_GetPerformanceCounter();
	Diag& d = gDiag;
	if (!d.prioSeen.load(std::memory_order_acquire)) {
		const threadprio::Priority p = threadprio::current();
		d.prioBase.store(p.base, std::memory_order_relaxed);
		d.prioEff.store(p.effective, std::memory_order_relaxed);
		d.lenBytes.store((uint32_t)len, std::memory_order_relaxed);
		d.lastCounter = now;
		d.startCounter = 0;
		d.prioSeen.store(1, std::memory_order_release);
		return;
	}
	if (d.startCounter != 0) {
		const uint32_t bodyUs = (uint32_t)((double)(now - d.startCounter) * usPerCounter());
		d.bodyCount.fetch_add(1, std::memory_order_relaxed);
		d.bodySumUs.fetch_add(bodyUs, std::memory_order_relaxed);
		raiseMax(d.bodyMaxUs, bodyUs);
		d.startCounter = 0;
	}
	const uint32_t gapUs = (uint32_t)((double)(now - d.lastCounter) * usPerCounter());
	d.lastCounter = now;
	d.calls.fetch_add(1, std::memory_order_relaxed);
	raiseMax(d.maxGapUs, gapUs);
	const double periodUs = (double)len / d.frameBytes * 1000000.0 / d.devRate;
	// Lateness = the gap beyond one chunk period. A callback that is far later than that can leave the device with nothing new (an underrun suspect). The
	// driver was expected to keep about 3 device buffers (3 x 24 ms) queued ahead (from the disassembly), hence the 72 ms line. CORRECTION from the hardware
	// logs (2026-12-17): the real slack is smaller, music reads of about 13 ms while idle already clicked. Read the late <=24 ms counts as well, not only the stalls.
	// "On time" hides burstiness: SDL feeds 4608-byte device buffers from `len`-byte chunks, so callbacks come in uneven bursts; read the stall count.
	const double lateUs = (double)gapUs - periodUs;
	if (gapUs <= periodUs * 1.25) d.gap1.fetch_add(1, std::memory_order_relaxed);
	else if (lateUs <= 24000) d.gap2.fetch_add(1, std::memory_order_relaxed);
	else if (lateUs <= 72000) d.gap3.fetch_add(1, std::memory_order_relaxed);
	else {
		d.gap4.fetch_add(1, std::memory_order_relaxed);
		const uint32_t n = d.stallCount.fetch_add(1, std::memory_order_relaxed);
		if (n < 8) {
			d.stallAtMs[n].store(SDL_GetTicks(), std::memory_order_relaxed);
			d.stallGapMs[n].store(gapUs / 1000, std::memory_order_relaxed);
		}
	}
}

// SDL_RWops that forwards to another one and times the reads.
struct TimedRW {
	SDL_RWops ops;
	SDL_RWops* inner;
};
TimedRW* self(SDL_RWops* c) { return reinterpret_cast<TimedRW*>(c); }
Sint64 trSize(SDL_RWops* c) { return SDL_RWsize(self(c)->inner); }
Sint64 trSeek(SDL_RWops* c, Sint64 off, int whence) { return SDL_RWseek(self(c)->inner, off, whence); }
size_t trRead(SDL_RWops* c, void* p, size_t size, size_t n) {
	const uint64_t t0 = SDL_GetPerformanceCounter();
	const size_t r = SDL_RWread(self(c)->inner, p, size, n);
	const uint32_t us = (uint32_t)((double)(SDL_GetPerformanceCounter() - t0) * usPerCounter());
	Diag& d = gDiag;
	d.reads.fetch_add(1, std::memory_order_relaxed);
	d.readBytes.fetch_add((uint32_t)(r * size), std::memory_order_relaxed);
	raiseMax(d.readMaxUs, us);
	if (us > 10000) d.read10.fetch_add(1, std::memory_order_relaxed);
	if (us > 25000) d.read25.fetch_add(1, std::memory_order_relaxed);
	if (us > 50000) d.read50.fetch_add(1, std::memory_order_relaxed);
	return r;
}
size_t trWrite(SDL_RWops* c, const void* p, size_t size, size_t n) { return SDL_RWwrite(self(c)->inner, p, size, n); }
int trClose(SDL_RWops* c) {
	if (!c) return 0;
	const int r = SDL_RWclose(self(c)->inner);
	SDL_free(c);
	return r;
}
SDL_RWops* wrapTimed(SDL_RWops* inner) {
	TimedRW* w = static_cast<TimedRW*>(SDL_calloc(1, sizeof(TimedRW)));
	if (!w) return inner;
	w->inner = inner;
	w->ops.size = trSize;
	w->ops.seek = trSeek;
	w->ops.read = trRead;
	w->ops.write = trWrite;
	w->ops.close = trClose;
	w->ops.type = SDL_RWOPS_UNKNOWN;
	return &w->ops;
}

void logMusicInfo(const uint8_t* head, size_t got) {
	const audioinfo::Info ai = audioinfo::parse(head, got);
	LOG("Background music: %s, %d Hz, %d channel(s); the device runs at 48000 Hz stereo%s", ai.kind == audioinfo::Info::Kind::Mp3 ? "MP3" : ai.kind == audioinfo::Info::Kind::Ogg ? "Ogg Vorbis" : "unrecognised format",
	    ai.rate, ai.channels, ai.rate != 0 && ai.rate != 48000 ? " -> SDL_mixer resamples it while decoding" : (ai.rate == 48000 ? " -> no resampling" : ""));
}
#endif

// The music type from the file name (bgm.mp3 / bgm.ogg), so every load path tells SDL_mixer the format the same way as Mix_LoadMUS does.
Mix_MusicType typeFromName(const std::string& path) {
	const size_t dot = path.find_last_of('.');
	std::string ext = dot == std::string::npos ? std::string() : path.substr(dot + 1);
	for (char& c : ext) c = (char)std::tolower((unsigned char)c);
	if (ext == "mp3") return MUS_MP3;
	if (ext == "ogg") return MUS_OGG;
	return MUS_NONE; // SDL_mixer sniffs it
}

// Loading the music into memory never reads more than this (the Wii has 64 MB of MEM2 for everything; a music file is a few MB).
constexpr Sint64 kMaxMusicRam = 16 * 1024 * 1024;

Mix_Music* loadFromFile(const std::string& path) {
#ifdef OPENSHOP_DEBUGTOOLS
	// The timing wrapper around the file; the same type-from-extension load as the release path's Mix_LoadMUS.
	SDL_RWops* rw = SDL_RWFromFile(path.c_str(), "rb");
	if (!rw) return nullptr;
	{
		// Peek at the file: the 10-byte ID3 header, then (past the tag, which can be 200 KB of cover art) the first 8 KB, then back to the start.
		uint8_t id3[10] = {};
		const size_t gotId3 = SDL_RWread(rw, id3, 1, sizeof id3);
		const size_t tag = audioinfo::id3Size(id3, gotId3);
		std::vector<uint8_t> head(8192);
		size_t got = 0;
		if (tag == 0) {
			std::copy(id3, id3 + gotId3, head.begin());
			got = gotId3 + SDL_RWread(rw, head.data() + gotId3, 1, head.size() - gotId3);
		} else if (SDL_RWseek(rw, (Sint64)tag, RW_SEEK_SET) >= 0) {
			got = SDL_RWread(rw, head.data(), 1, head.size());
		}
		SDL_RWseek(rw, 0, RW_SEEK_SET);
		logMusicInfo(head.data(), got);
	}
	Mix_Music* m = Mix_LoadMUSType_RW(wrapTimed(rw), typeFromName(path), 1);
	if (!m) LOG("Background music: loading %s failed: %s", path.c_str(), Mix_GetError());
	return m;
#else
	return Mix_LoadMUS(path.c_str());
#endif
}

// Opens the music file as SDL_mixer's source. By default (inRam; musicram=0 turns it off) the whole file is read first (at most kMaxMusicRam) and SDL_mixer
// decodes from that copy, so the audio thread never reads the card; on any failure (too big, no memory, a short read, SDL_mixer refusing the copy) the copy is
// released, the reason is logged and the file is played from the card.
Mix_Music* loadMusic(const std::string& path, bool inRam) {
	if (!inRam) return loadFromFile(path);
	const uint32_t t0 = SDL_GetTicks();
	SDL_RWops* rw = SDL_RWFromFile(path.c_str(), "rb");
	if (!rw) return nullptr;
	const Sint64 size = SDL_RWsize(rw);
	bool ok = size > 0 && size <= kMaxMusicRam;
	if (!ok) LOG("Background music: %s is %lld bytes (limit for loading into memory: %lld); playing from the card instead", path.c_str(), (long long)size, (long long)kMaxMusicRam);
	if (ok) {
		try {
			gMusicData.reserve((size_t)size);
			gMusicData.resize((size_t)size);
			ok = SDL_RWread(rw, gMusicData.data(), 1, (size_t)size) == (size_t)size;
			if (!ok) LOG("Background music: short read of %s into memory after %u ms; playing from the card instead", path.c_str(), (unsigned)(SDL_GetTicks() - t0));
		} catch (const std::bad_alloc&) {
			ok = false;
			LOG("Background music: no memory for %lld bytes of %s (after %u ms); playing from the card instead", (long long)size, path.c_str(), (unsigned)(SDL_GetTicks() - t0));
		}
	}
	SDL_RWclose(rw);
	if (!ok) {
		std::vector<uint8_t>().swap(gMusicData);
		return loadFromFile(path);
	}
	LOG("Background music: %s is in memory (%zu KB, read in %u ms); the audio thread does not read the card", path.c_str(), gMusicData.size() / 1024, (unsigned)(SDL_GetTicks() - t0));
#ifdef OPENSHOP_DEBUGTOOLS
	logMusicInfo(gMusicData.data(), gMusicData.size());
#endif
	Mix_Music* m = Mix_LoadMUSType_RW(SDL_RWFromConstMem(gMusicData.data(), (int)gMusicData.size()), typeFromName(path), 1);
	if (!m) {
		LOG("Background music: SDL_mixer could not load the in-memory copy of %s (%s) after %u ms; releasing it and playing from the card", path.c_str(), Mix_GetError(), (unsigned)(SDL_GetTicks() - t0));
		std::vector<uint8_t>().swap(gMusicData);
		return loadFromFile(path);
	}
	return m;
}
} // namespace

void init(const std::string& dataDir, int bufferFrames, bool musicInRam, bool musicOn) {
	gMusicOn = musicOn;
	Mix_Init(MIX_INIT_MP3 | MIX_INIT_OGG);
	const int chunk = bufferFrames > 0 ? bufferFrames : 1024;
	LOG("Audio: mixer buffer requested: %d sample frames (%d ms at 48 kHz); the size of what the mixer callback produces per call", chunk, chunk * 1000 / 48000);
	if (Mix_OpenAudio(48000, MIX_DEFAULT_FORMAT, 2, chunk) != 0) {
		LOG("Mix_OpenAudio: %s", Mix_GetError());
		return;
	}
	gOpen = true;
	Mix_AllocateChannels(8);
#ifdef OPENSHOP_DEBUGTOOLS
	{
		int freq = 0, channels = 0;
		Uint16 format = 0;
		Mix_QuerySpec(&freq, &format, &channels);
		gDiag.requestedFrames = chunk;
		gDiag.devRate = freq > 0 ? freq : 48000;
		gDiag.frameBytes = std::max(1, channels * (SDL_AUDIO_BITSIZE(format) / 8));
		gDiag.lastReportMs = SDL_GetTicks();
		std::string names;
		for (int i = 0; i < Mix_GetNumMusicDecoders(); i++) names += std::string(" ") + Mix_GetMusicDecoder(i);
		LOG("Audio: device opened at %d Hz, %d channel(s), %d-bit; decoders:%s", freq, channels, SDL_AUDIO_BITSIZE(format), names.c_str());
		const threadprio::Priority mp = threadprio::current();
		LOG("Audio: main thread LWP priority %d (effective %d)", mp.base, mp.effective);
		Mix_SetPostMix(postMix, nullptr);
#if defined(__wii__)
		Mix_HookMusic(musicHook, nullptr); // stamps the callback start, then runs SDL_mixer's own music mixer (see the probes' comment)
		gDiag.hookOn = true;
#endif
	}
#endif

	gSfx[(int)Sfx::Hover] = makeChunk(blip(1900, 2100, 0.035f, 0.10f));
	gSfx[(int)Sfx::Select] = makeChunk(blip(880, 1320, 0.09f, 0.22f));
	gSfx[(int)Sfx::Back] = makeChunk(blip(1100, 700, 0.09f, 0.20f));
	gSfx[(int)Sfx::Page] = makeChunk(blip(1250, 1500, 0.06f, 0.14f));
	gSfx[(int)Sfx::Error] = makeChunk(blip(320, 260, 0.16f, 0.25f));
	gSfx[(int)Sfx::Home] = makeChunk(chime(0.32f));

	for (const char* name : {"bgm.mp3", "bgm.ogg"}) {
		std::string path = dataDir + "/" + name;
		gMusic = loadMusic(path, musicInRam);
		if (gMusic) {
			LOG("Background music: %s", path.c_str());
			Mix_VolumeMusic(kMusicVolume);
			if (gMusicOn) {
				Mix_PlayMusic(gMusic, -1);
				gMusicStarted = true;
			} else {
				LOG("Background music: saved choice is off, not started until music is switched on");
			}
			break;
		}
	}
	if (!gMusic) LOG("No background music (put bgm.mp3 in %s)", dataDir.c_str());
}

void shutdown() {
	if (!gOpen) return;
	Mix_HaltMusic();
	if (gMusic) Mix_FreeMusic(gMusic);
	for (auto*& c : gSfx) { if (c) Mix_FreeChunk(c); c = nullptr; }
	Mix_CloseAudio();
	Mix_Quit();
	gOpen = false;
}

void play(Sfx s) {
	if (Mix_Chunk* c = gOpen ? gSfx[(int)s] : nullptr) {
		perfphase::LockWait wait("Mix_PlayChannel call (audio lock + call)"); // Mix_PlayChannel takes the audio device lock (see applyMusicState)
		Mix_PlayChannel(-1, c, 0);
		wait.acquired();
	}
}

bool hasMusic() { return gMusic != nullptr; }
bool musicEnabled() { return gMusic && gMusicOn; }

void toggleMusic() {
	if (!gMusic) return;
	gMusicOn = !gMusicOn;
	applyMusicState();
}

void setMusicSuspended(bool suspended) {
	if (suspended == gSuspended) return;
	gSuspended = suspended;
	if (gMusic) {
		if (suspended) LOG("Music paused (menu open)");
		else LOG("Menu closed: music %s", gMusicOn ? "resumed" : "stays off (switched off by the user)");
	}
	applyMusicState();
}

#ifdef OPENSHOP_DEBUGTOOLS
namespace {
void printCounts(const char* label, const Counts& c, uint32_t ms, double periodMs, bool hookOn) {
	char body[96] = "callback body: n/a (no music hook)";
	if (hookOn) std::snprintf(body, sizeof body, "callback body avg %.2f ms, worst %.2f ms (n %u)", c.bodyCount ? (double)c.bodySumUs / c.bodyCount / 1000.0 : 0.0, c.bodyMaxUs / 1000.0, c.bodyCount);
	LOG("audio diag [%s] %u ms: %u mixer callbacks, stalls (late > 72 ms) %u, gaps (period %.1f ms): on time %u, late <=24 ms %u, late <=72 ms %u, late >72 ms %u, worst gap %.1f ms; %s; music reads %u (%u KB), worst %.1f ms, >10 ms %u, >25 ms %u, >50 ms %u",
	    label, ms, c.calls, c.stalls, periodMs, c.gap1, c.gap2, c.gap3, c.gap4, c.maxGapUs / 1000.0, body, c.reads, c.readBytes / 1024, c.readMaxUs / 1000.0, c.read10, c.read25, c.read50);
}
} // namespace

void logDiag(const char* tag) {
	if (!gOpen) return;
	Diag& d = gDiag;
	const uint32_t now = SDL_GetTicks();
	if (!d.headerLogged && d.prioSeen.load(std::memory_order_acquire)) {
		d.headerLogged = true;
		const uint32_t len = d.lenBytes.load();
		const uint32_t frames = len / (uint32_t)d.frameBytes;
		LOG("Audio: the mixer callback runs in the SDL audio thread at LWP priority %d (effective %d) as measured now (confirmed on a Wii: 80 for it, 64 for the main thread, 0 for the net / install workers; their own lines print the measured values). Mixer callback chunk %u bytes = %u frames = %u ms (asked for %d frames%s)",
		    d.prioBase.load(), d.prioEff.load(), len, frames, frames * 1000 / (uint32_t)d.devRate, d.requestedFrames,
		    frames != (uint32_t)d.requestedFrames ? ": DIFFERENT from the request" : "");
	}
	Counts c;
	c.calls = d.calls.exchange(0); c.gap1 = d.gap1.exchange(0); c.gap2 = d.gap2.exchange(0); c.gap3 = d.gap3.exchange(0); c.gap4 = d.gap4.exchange(0);
	c.maxGapUs = d.maxGapUs.exchange(0);
	c.bodyCount = d.bodyCount.exchange(0); c.bodySumUs = d.bodySumUs.exchange(0); c.bodyMaxUs = d.bodyMaxUs.exchange(0);
	c.reads = d.reads.exchange(0); c.readBytes = d.readBytes.exchange(0); c.readMaxUs = d.readMaxUs.exchange(0);
	c.read10 = d.read10.exchange(0); c.read25 = d.read25.exchange(0); c.read50 = d.read50.exchange(0);
	const uint32_t stalls = d.stallCount.exchange(0);
	c.stalls = stalls;
	const double periodMs = d.lenBytes.load() ? (double)d.lenBytes.load() / (double)d.frameBytes * 1000.0 / (double)d.devRate : 0.0;
	printCounts(tag, c, now - d.lastReportMs, periodMs, d.hookOn);
	for (uint32_t i = 0; i < std::min<uint32_t>(stalls, 8); i++)
		LOG("audio diag [%s]   stall %u: mixer callback gap %u ms, at t=%u ms", tag, i + 1, d.stallGapMs[i].load(), d.stallAtMs[i].load());
	if (stalls > 8) LOG("audio diag [%s]   ... and %u more stalls", tag, stalls - 8);
	d.lastReportMs = now;
	// Whole-window totals: the periodic lines reset the counters, so the window keeps its own sum from "before job window" to "job window".
	const bool opens = std::strcmp(tag, "before job window") == 0, closes = std::strcmp(tag, "job window") == 0;
	if (opens) { d.window = Counts{}; d.windowOpen = true; d.windowStartMs = now; }
	else if (d.windowOpen) {
		d.window.add(c);
		if (closes) {
			printCounts("job window total", d.window, now - d.windowStartMs, periodMs, d.hookOn);
			d.windowOpen = false;
		}
	}
}

ExitState exitState() {
	ExitState st;
	if (!gOpen) return st;
	st.sfxPlaying = Mix_Playing(-1);
	st.musicPlaying = Mix_PlayingMusic() != 0;
	st.musicPaused = Mix_PausedMusic() != 0;
	return st;
}
#endif
} // namespace audio
