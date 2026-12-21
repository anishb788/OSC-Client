#pragma once
#include <string>

namespace audio {
enum class Sfx { Hover, Select, Back, Page, Error, Home, Count };

// Opens the mixer, synthesizes UI sounds and starts background music if the
// user supplied bgm.mp3 (or bgm.ogg) in dataDir. `bufferFrames` is SDL_mixer's buffer in sample frames (0 = the default, 1024 = 21 ms
// at 48 kHz): the size of what the mixer callback (decode + mix) produces per call (confirmed on the console: the callback chunk equals the requested frames).
// The Wii audio driver has four fixed 4608-byte device buffers (1152 stereo frames = 24 ms). On hardware (Increment 18 Part 3) a larger buffer gave no benefit
// (2048 about the same or slightly worse by ear, 4096 clearly worse; a likely mechanism is that each refill reads more of the file from the card, not measured);
// the buffer stays at 1024.
// `musicInRam` (the default): read the music file into memory first (at most 16 MB) and decode from there, so the audio thread never waits on the SD card
// behind the install worker's card I/O, which was the cause of the crackle. A file that is too big or cannot be loaded this way plays from the card instead.
// `musicOn` is the saved Music on/off choice (settings.ini). It is kept even when there is no music file, so musicEnabled() stays false
// then, but the caller can keep the stored value (App saves it only if hasMusic()).
void init(const std::string& dataDir, int bufferFrames = 0, bool musicInRam = true, bool musicOn = true);
void shutdown();
void play(Sfx s);

bool hasMusic();
bool musicEnabled();  // the user's Music on/off choice (unaffected by suspension)
void toggleMusic();
// Temporarily silences the music (e.g. while the HOME exit menu is open) without changing the user's
// on/off choice. Cheap to call every frame; only acts when the value changes.
void setMusicSuspended(bool suspended);

#ifdef OPENSHOP_DEBUGTOOLS
// Increment 18 Part 3: prints what the audio thread has done since the last call (or since the start): its LWP priority and the real mixer buffer
// (once), how regularly the mixer callback ran (gaps between callbacks in multiples of the buffer period), the worst gaps with their times, and how long
// the music file's reads took. `tag` says why now. Cheap; main thread only. A gap longer than 3 periods is an underrun suspect (the real slack on hardware turned out to be
// smaller than the 72 ms expected: late gaps of a few ms to 24 ms already clicked, see the Increment 18 Part 3 hardware results).
void logDiag(const char* tag);
// What the mixer is doing right now (logged once before the teardown by App::shutdown; DEBUGTOOLS builds only).
struct ExitState { int sfxPlaying = 0; bool musicPlaying = false; bool musicPaused = false; };
ExitState exitState(); // SFX channels playing, music playing / paused (a paused music still counts as playing)
#endif
} // namespace audio
