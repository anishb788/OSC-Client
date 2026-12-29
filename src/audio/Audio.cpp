#include "audio/Audio.h"

#include <SDL.h>
#include <SDL_mixer.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <new>
#include <utility>
#include <vector>

#ifdef __wii__
#include <sys/stat.h>
#endif

#include "audio/SfxCandidates.h"
#include "audio/SfxSet.h"
#include "core/AudioInfo.h"
#include "core/FileUtil.h"
#include "core/Log.h"
#include "core/PerfPhase.h"
#include "core/ThreadPriority.h"
#ifdef __wii__
#include "core/TrackSlots.h"
#include "platform/Mem2.h"
#endif
#ifdef OPENSHOP_DEBUGTOOLS
#include "third_party/md5/md5.h"
#endif

namespace audio {
namespace {
// One loaded track: SDL_mixer's decoder and, unless it plays from the card, the file in memory, which must outlive the decoder.
// Moving it keeps the buffer where it is.
struct Track {
	Mix_Music* music = nullptr;
	std::vector<uint8_t> data; // the file's bytes, when they are on the heap
#ifdef __wii__
	unsigned char* slot = nullptr; // or their MEM2 slot
#endif
};

bool gOpen = false;
bool gMusicOn = true;
bool gMusicStarted = false; // Mix_PlayMusic has been called for the loaded track (a silent start leaves it false until music is switched on)
bool gSuspended = false;
bool gPlayFailed = false; // Mix_PlayMusic refused the loaded track: update() drops it
Mix_Chunk* gSfx[(int)Sfx::Count] = {};

Track gCur; // the loaded track (main thread only, like everything here that is not atomic)
int gMusicStep = musiclib::kVolumeSteps, gSfxStep = musiclib::kVolumeSteps;
bool gInRam = true;
std::string gDataDir;
std::atomic<bool> gTrackEnded{false}; // the only thing the finished hook (audio thread) touches

// The loader thread: at most one, loading at most one track besides gCur. The main thread sets it up, then reads `result` only after `done`.
struct Loader {
	SDL_Thread* thread = nullptr;
	std::atomic<bool> done{false}, cancel{false};
	std::string path;
	bool inRam = true;
	Track result;
} gLoad;
constexpr size_t kLoaderStack = 128 * 1024; // the MP3 and Vorbis decoders' set-up uses tens of KB of stack
constexpr size_t kReadSlice = 256 * 1024;   // a load checks for cancel (shutdown) between slices

constexpr int kMusicVolume = MIX_MAX_VOLUME * 55 / 100;

// Converts mono S16 at synth::kRate into the mixer's format.
Mix_Chunk* makeChunk(const std::vector<int16_t>& pcm) {
	int freq = 0, channels = 0;
	Uint16 format = 0;
	if (Mix_QuerySpec(&freq, &format, &channels) == 0) {
		LOG("Audio: Mix_QuerySpec: %s", Mix_GetError());
		return nullptr;
	}
	SDL_AudioCVT cvt;
	if (SDL_BuildAudioCVT(&cvt, AUDIO_S16SYS, 1, synth::kRate, format, (Uint8)channels, freq) < 0) return nullptr;
	cvt.len = (int)(pcm.size() * sizeof(Sint16));
	cvt.buf = (Uint8*)SDL_malloc(cvt.len * cvt.len_mult);
	if (!cvt.buf) return nullptr;
	SDL_memcpy(cvt.buf, pcm.data(), cvt.len);
	if (cvt.needed) SDL_ConvertAudio(&cvt);
	Mix_Chunk* c = Mix_QuickLoad_RAW(cvt.buf, cvt.needed ? cvt.len_cvt : cvt.len);
	if (c) c->allocated = 1; // let Mix_FreeChunk free the buffer
	else SDL_free(cvt.buf);
	return c;
}

#ifdef OPENSHOP_DEBUGTOOLS
// M5 H15a: the sound-test screen's chunks, and the md5 of each live one (logged at start, to compare two builds' sounds on the console).
std::vector<Mix_Chunk*> gCandidates[(int)Sfx::Count];
void applyCandidateVolume() {
	for (auto& list : gCandidates)
		for (Mix_Chunk* c : list)
			if (c) Mix_VolumeChunk(c, musiclib::mixerVolume(gSfxStep, MIX_MAX_VOLUME));
}
Mix_Chunk* candidateChunk(Sfx s, int candidate) {
	const auto& list = gCandidates[(int)s];
	return gOpen && candidate >= 0 && candidate < (int)list.size() ? list[(size_t)candidate] : nullptr;
}
std::string chunkMd5(const Mix_Chunk& c) {
	MD5_CTX ctx;
	unsigned char digest[16];
	MD5_Init(&ctx);
	MD5_Update(&ctx, c.abuf, c.alen);
	MD5_Final(digest, &ctx);
	char hex[33];
	for (int i = 0; i < 16; i++) std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
	return hex;
}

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

#ifdef __wii__
// On the Wii a track is read into MEM2, into one of two slots (core/TrackSlots.h). A slot is only reserved if that leaves the heap this much of MEM2.
constexpr size_t kHeapKeepsFree = 8u << 20;
void* reserveSlot(size_t bytes) {
	void* p = mem2::reserve(bytes, kHeapKeepsFree);
	if (p) LOG("Background music: reserved %zu KB of MEM2 for a track buffer", bytes / 1024);
	return p;
}
musiclib::TrackSlots gSlots{reserveSlot};
#endif

// Room for the track's bytes: a MEM2 slot on the Wii, the heap elsewhere and when no slot can be had. Null = no memory for it at all.
uint8_t* trackBuffer(Track& t, size_t size, const std::string& path) {
#ifdef __wii__
	t.slot = gSlots.take(size);
	if (t.slot) return t.slot;
	LOG("Background music: no MEM2 room for %zu KB of %s; using the heap", size / 1024, path.c_str());
#else
	(void)path;
#endif
	try {
		t.data.reserve(size);
		t.data.resize(size);
	} catch (const std::bad_alloc&) {
		return nullptr;
	}
	return t.data.data();
}

// Only after the music that decodes from it has been freed.
void freeBuffer(Track& t) {
	std::vector<uint8_t>().swap(t.data);
#ifdef __wii__
	gSlots.give(t.slot);
	t.slot = nullptr;
#endif
}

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

// Loads one track. By default (inRam; musicram=0 turns it off) the whole file is read first (at most kMaxMusicRam) and SDL_mixer
// decodes from that copy, so the audio thread never reads the card; on any failure (too big, no memory, a short read, SDL_mixer refusing the copy) the copy is
// released, the reason is logged and the file is played from the card. An empty result: the file cannot be played (or `cancel` was set).
// Runs on the loader thread (on the main thread only for the first track, before the first frame); touches no state but the Track it returns.
Track loadTrack(const std::string& path, bool inRam, const std::atomic<bool>* cancel, const char* where) {
	perfphase::IoScope perfIo("track read", path); // counts only on the main thread: a perf=1 file-call line naming this would be a fault
	Track t;
	if (!inRam) {
		t.music = loadFromFile(path);
		return t;
	}
	const uint32_t t0 = SDL_GetTicks();
	SDL_RWops* rw = SDL_RWFromFile(path.c_str(), "rb");
	if (!rw) return t;
	const Sint64 size = SDL_RWsize(rw);
	bool ok = size > 0 && size <= kMaxMusicRam;
	if (!ok) LOG("Background music: %s is %lld bytes (limit for loading into memory: %lld); playing from the card instead", path.c_str(), (long long)size, (long long)kMaxMusicRam);
	uint8_t* buf = nullptr;
	if (ok) {
		buf = trackBuffer(t, (size_t)size, path);
		if (buf) {
			size_t got = 0;
			while (got < (size_t)size) {
				if (cancel && cancel->load()) break;
				const size_t n = SDL_RWread(rw, buf + got, 1, std::min(kReadSlice, (size_t)size - got));
				if (n == 0) break;
				got += n;
			}
			ok = got == (size_t)size;
			if (!ok && !(cancel && cancel->load())) LOG("Background music: short read of %s into memory after %u ms; playing from the card instead", path.c_str(), (unsigned)(SDL_GetTicks() - t0));
		} else {
			ok = false;
			LOG("Background music: no memory for %lld bytes of %s (after %u ms); playing from the card instead", (long long)size, path.c_str(), (unsigned)(SDL_GetTicks() - t0));
		}
	}
	SDL_RWclose(rw);
	if (cancel && cancel->load()) {
		freeBuffer(t);
		return Track{};
	}
	if (ok) {
		LOG("Background music: %s is in memory (%zu KB, read in %u ms on the %s); the audio thread does not read the card", path.c_str(), (size_t)size / 1024, (unsigned)(SDL_GetTicks() - t0), where);
#ifdef OPENSHOP_DEBUGTOOLS
		logMusicInfo(buf, (size_t)size);
#endif
		t.music = Mix_LoadMUSType_RW(SDL_RWFromConstMem(buf, (int)size), typeFromName(path), 1);
		if (t.music) return t;
		LOG("Background music: SDL_mixer could not load the in-memory copy of %s (%s) after %u ms; releasing it and playing from the card", path.c_str(), Mix_GetError(), (unsigned)(SDL_GetTicks() - t0));
	}
	freeBuffer(t);
	t.music = loadFromFile(path);
	return t;
}

void freeTrack(Track& t) {
	if (t.music) Mix_FreeMusic(t.music); // before the buffer it decodes from
	t.music = nullptr;
	freeBuffer(t);
}

// Audio thread. No SDL_mixer call, lock or log here: update() does the rest.
void onMusicFinished() { gTrackEnded.store(true); }

int loaderMain(void*) {
	gLoad.result = loadTrack(gLoad.path, gLoad.inRam, &gLoad.cancel, "loader thread");
	gLoad.done.store(true, std::memory_order_release);
	return 0;
}

// Stops the loaded track (Mix_HaltMusic runs the finished hook, so the flag is cleared afterwards).
void stopLoaded() {
	if (gMusicStarted) Mix_HaltMusic();
	gMusicStarted = false;
	gPlayFailed = false; // it was about the play now being stopped or replaced
	gTrackEnded.store(false);
}

void playLoaded(); // needs the jukebox, below

// From the top, if it should be heard; else it starts when music is switched on.
void restartLoaded() {
	stopLoaded();
	if (gCur.music && gMusicOn && !gSuspended) playLoaded();
}

// The Jukebox (core/MusicLibrary) says what is loaded when; this does it.
class MixerDeck : public musiclib::Deck {
public:
	bool startLoad(int index) override;
	void release() override {
		stopLoaded();
		freeTrack(gCur);
	}
	void adopt(int index) override;
	void discard() override { freeTrack(gLoad.result); }
	void replay() override { restartLoaded(); }
} gDeck;
musiclib::Jukebox gBox{gDeck};

bool MixerDeck::startLoad(int index) {
	gLoad.path = gDataDir + "/" + gBox.tracks()[(size_t)index];
	gLoad.inRam = gInRam;
	gLoad.done.store(false);
	gLoad.cancel.store(false);
#if SDL_VERSION_ATLEAST(2, 0, 9)
	gLoad.thread = SDL_CreateThreadWithStackSize(loaderMain, "music-loader", kLoaderStack, nullptr);
#else
	gLoad.thread = SDL_CreateThread(loaderMain, "music-loader", nullptr);
#endif
	if (!gLoad.thread) LOG("Background music: cannot start the loader thread: %s", SDL_GetError());
	return gLoad.thread != nullptr;
}

void MixerDeck::adopt(int index) {
	gCur = std::exchange(gLoad.result, Track{});
	LOG("Background music: %s/%s", gDataDir.c_str(), gBox.tracks()[(size_t)index].c_str());
	if (gMusicOn) restartLoaded(); // suspended: starts when the menu closes
	else LOG("Background music: music is off, not started until it is switched on");
}

// Starts the loaded track from its beginning.
void playLoaded() {
	if (Mix_PlayMusic(gCur.music, gBox.loopsForever() ? -1 : 1) != 0) {
		LOG("Background music: Mix_PlayMusic: %s", Mix_GetError());
		gPlayFailed = true; // no hook will run for it; not acted on here, inside a Jukebox call
		return;
	}
	gMusicStarted = true;
}

// Applies the combined state: music plays only when the user wants it and nothing suspends it.
void applyMusicState() {
	if (!gCur.music) return; // nothing loaded (yet): the load applies the state when it arrives
	// The Mix_ calls take SDL's audio device lock, which the audio thread holds while its callback runs: perf=1 times the wait (a main-thread stall candidate).
	perfphase::LockWait wait("Mix_ pause/resume call (audio lock + call)");
	if (gMusicOn && !gSuspended) {
		if (!gMusicStarted) playLoaded(); // first switch-on after a silent start
		else Mix_ResumeMusic();
	} else if (gMusicStarted) {
		Mix_PauseMusic();
	}
	wait.acquired();
}

// The bgm files and the music folder. Start-up only (main thread).
std::vector<std::string> scanTracks() {
	std::vector<std::string> legacy, files;
	for (const char* name : {"bgm.mp3", "bgm.ogg"}) {
		if (SDL_RWops* rw = SDL_RWFromFile((gDataDir + "/" + name).c_str(), "rb")) {
			SDL_RWclose(rw);
			legacy.push_back(name);
		}
	}
	std::vector<DirItem> items;
	if (listDirTyped(gDataDir + "/music", items))
		for (DirItem& d : items)
			if (d.kind != EntryKind::Dir) files.push_back(std::move(d.name));
	size_t found = 0;
	std::vector<std::string> tracks = musiclib::buildList(legacy, std::move(files), &found);
	if (found > tracks.size()) LOG("Background music: %zu tracks found, only the first %zu are used", found, tracks.size());
	LOG("Background music: %zu track(s)", tracks.size());
	return tracks;
}
} // namespace

void init(const std::string& dataDir, int bufferFrames, bool musicInRam, const Config& config) {
	gDataDir = dataDir;
	gInRam = musicInRam;
	gMusicOn = config.musicOn;
	gMusicStep = musiclib::clampStep(config.musicVolume);
	gSfxStep = musiclib::clampStep(config.sfxVolume);
	gBox.reset({}, config.playMode, 0, config.musicTrack); // keeps the saved choices even if the mixer does not open
	const int wantInit = MIX_INIT_MP3 | MIX_INIT_OGG;
	const int gotInit = Mix_Init(wantInit);
	if ((gotInit & wantInit) != wantInit)
		LOG("Mix_Init: no %s%s support: %s", gotInit & MIX_INIT_MP3 ? "" : "MP3 ", gotInit & MIX_INIT_OGG ? "" : "Ogg", Mix_GetError());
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

	// Every chunk is made once, here (never while music plays).
	{
		size_t bytes[(int)Sfx::Count] = {}, total = 0;
		for (int i = 0; i < (int)Sfx::Count; i++) {
			gSfx[i] = makeChunk(synth::render(sfxset::patch((Sfx)i)));
			total += bytes[i] = gSfx[i] ? gSfx[i]->alen : 0;
		}
		static_assert((int)Sfx::Count == 7, "the log line below names every sound");
		LOG("Audio: sound chunks in bytes: hover %zu, select %zu, back %zu, page %zu, error %zu, home %zu, key %zu (total %zu)", bytes[0], bytes[1], bytes[2], bytes[3],
		    bytes[4], bytes[5], bytes[6], total);
	}
#ifdef OPENSHOP_DEBUGTOOLS
	size_t candidateTotal = 0;
	int candidateCount = 0;
	const uint32_t candidateStart = SDL_GetTicks();
	for (int i = 0; i < (int)Sfx::Count; i++) {
		if (gSfx[i]) LOG("Audio: sound chunk %d md5 %s", i, chunkMd5(*gSfx[i]).c_str());
		gCandidates[i] = {gSfx[i]}; // candidate 0 is the live chunk; the others are only for the sound-test screen
		for (int c = 1; c < sfxcand::count((Sfx)i); c++) {
			Mix_Chunk* chunk = makeChunk(synth::render(sfxcand::patch((Sfx)i, c)));
			gCandidates[i].push_back(chunk);
			if (chunk) candidateTotal += chunk->alen, candidateCount++;
		}
	}
	LOG("Audio: %d candidate sounds for the sound test, %zu bytes, made in %u ms", candidateCount, candidateTotal, (unsigned)(SDL_GetTicks() - candidateStart));
#endif

	for (Mix_Chunk* c : gSfx)
		if (c) Mix_VolumeChunk(c, musiclib::mixerVolume(gSfxStep, MIX_MAX_VOLUME));
#ifdef OPENSHOP_DEBUGTOOLS
	applyCandidateVolume();
#endif
	Mix_VolumeMusic(musiclib::mixerVolume(gMusicStep, kMusicVolume));
	LOG("Audio: music volume %d/10, sound volume %d/10, play mode %s", gMusicStep, gSfxStep, musiclib::playModeName(config.playMode));
	Mix_HookMusicFinished(onMusicFinished);

	std::vector<std::string> tracks = scanTracks();
	if (tracks.empty()) {
		LOG("No background music (put bgm.mp3 in %s)", dataDir.c_str());
		return;
	}
#ifdef __wii__
	// Both slots are made big enough for the largest track that can be held in memory.
	if (gInRam) {
		const uint32_t t0 = SDL_GetTicks();
		size_t largest = 0;
		for (const std::string& name : tracks) {
			struct stat st{};
			if (::stat((dataDir + "/" + name).c_str(), &st) == 0 && st.st_size > 0 && st.st_size <= kMaxMusicRam) largest = std::max(largest, (size_t)st.st_size);
		}
		gSlots.setSlotSize(largest);
		LOG("Background music: the largest track to hold in memory is %zu KB (sizes read in %u ms)", largest / 1024, (unsigned)(SDL_GetTicks() - t0));
	}
#endif
	gBox.reset(std::move(tracks), config.playMode, (uint32_t)SDL_GetPerformanceCounter(), config.musicTrack);
	const std::string& saved = config.musicTrack;
	int first = saved.empty() ? -1 : musiclib::findTrack(gBox.tracks(), saved);
	if (first < 0) {
		if (!saved.empty()) LOG("Background music: the saved track %s is gone, using %s", saved.c_str(), gBox.tracks()[0].c_str());
		first = saved.empty() && config.playMode == musiclib::PlayMode::Shuffle ? gBox.randomPick() : 0;
	}
	gBox.begin(first);
	// The first track is read here, before the first frame; a failure hands over to the loader thread.
	gLoad.result = loadTrack(gDataDir + "/" + gBox.tracks()[(size_t)first], gInRam, nullptr, "main thread, before the first frame");
	gBox.loadDone(gLoad.result.music != nullptr, SDL_GetTicks());
}

void shutdown() {
	if (!gOpen) return;
	if (gLoad.thread) {
		gLoad.cancel.store(true);
		SDL_WaitThread(gLoad.thread, nullptr);
		gLoad.thread = nullptr;
		freeTrack(gLoad.result);
	}
	Mix_HookMusicFinished(nullptr);
	gDeck.release();
	gBox.reset({}, gBox.mode(), 0, gBox.selected());
#ifdef OPENSHOP_DEBUGTOOLS
	for (auto& list : gCandidates) {
		for (size_t i = 1; i < list.size(); i++)
			if (list[i]) Mix_FreeChunk(list[i]); // [0] is gSfx's
		list.clear();
	}
#endif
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

void update() {
	if (!gOpen) return;
	if (gLoad.thread && gLoad.done.load(std::memory_order_acquire)) {
		SDL_WaitThread(gLoad.thread, nullptr);
		gLoad.thread = nullptr;
		gBox.loadDone(gLoad.result.music != nullptr, SDL_GetTicks());
	}
	if (std::exchange(gPlayFailed, false)) gBox.playFailed(SDL_GetTicks());
	if (gTrackEnded.exchange(false)) gBox.trackEnded(SDL_GetTicks());
	gBox.tick(SDL_GetTicks());
}

void setMusicVolume(int step) {
	gMusicStep = musiclib::clampStep(step);
	if (!gOpen) return;
	Mix_VolumeMusic(musiclib::mixerVolume(gMusicStep, kMusicVolume));
	LOG("Audio: music volume %d/10 (mixer %d of %d)", gMusicStep, musiclib::mixerVolume(gMusicStep, kMusicVolume), MIX_MAX_VOLUME);
}

void setSfxVolume(int step) {
	gSfxStep = musiclib::clampStep(step);
	if (!gOpen) return;
	for (Mix_Chunk* c : gSfx)
		if (c) Mix_VolumeChunk(c, musiclib::mixerVolume(gSfxStep, MIX_MAX_VOLUME));
#ifdef OPENSHOP_DEBUGTOOLS
	applyCandidateVolume();
#endif
	LOG("Audio: sound volume %d/10", gSfxStep);
}

int musicVolume() { return gMusicStep; }
int sfxVolume() { return gSfxStep; }
const std::vector<std::string>& listTracks() { return gBox.tracks(); }

namespace {
// With the music off the track being left is freed at once, so switching it on never sounds it (the new one starts when it has loaded).
void dropStaleIfOff() {
	if (!gMusicOn) gBox.dropStale();
}
} // namespace

bool setTrack(const std::string& name) {
	if (!gOpen || !gBox.choose(name, SDL_GetTicks())) return false;
	dropStaleIfOff();
	return true;
}

void nextTrack() {
	if (!hasMusic()) return;
	gBox.next(SDL_GetTicks());
	dropStaleIfOff();
}

void previousTrack() {
	if (!hasMusic()) return;
	gBox.previous(SDL_GetTicks());
	dropStaleIfOff();
}

void setPlayMode(musiclib::PlayMode mode) {
	if (mode == gBox.mode()) return;
	gBox.setMode(mode); // the track and its position stay: it decides what follows when this one ends
	LOG("Background music: play mode %s", musiclib::playModeName(mode));
}

void resetTrack() {
	gBox.resetChoice(SDL_GetTicks());
	dropStaleIfOff();
}
std::string wantedTrack() { return gBox.wanted() >= 0 ? gBox.tracks()[(size_t)gBox.wanted()] : std::string(); }
int playableTracks() { return gOpen ? gBox.playable() : 0; }

musiclib::PlayMode playMode() { return gBox.mode(); }
std::string nowPlaying() { return gBox.loaded() >= 0 ? gBox.tracks()[(size_t)gBox.loaded()] : std::string(); }
std::string selectedTrack() { return gBox.selected(); }

bool hasMusic() { return gOpen && gBox.playable() > 0; }
bool musicEnabled() { return hasMusic() && gMusicOn; }

void toggleMusic() {
	if (!hasMusic()) return;
	gMusicOn = !gMusicOn;
	applyMusicState();
}

void setMusicEnabled(bool on) {
	if (gMusicOn == on) return;
	gMusicOn = on;
	if (hasMusic()) applyMusicState();
}

void setMusicSuspended(bool suspended) {
	if (suspended == gSuspended) return;
	gSuspended = suspended;
	if (hasMusic()) {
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

bool playCandidate(Sfx s, int candidate) {
	Mix_Chunk* c = candidateChunk(s, candidate);
	return c && Mix_PlayChannel(-1, c, 0) >= 0; // -1: every channel is busy, the sound is not heard
}
int sfxChannelsBusy() { return gOpen ? Mix_Playing(-1) : 0; }
int sfxChannels() { return gOpen ? Mix_AllocateChannels(-1) : 0; }

size_t candidateBytes(Sfx s, int candidate) {
	const Mix_Chunk* c = candidateChunk(s, candidate);
	return c ? c->alen : 0;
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
