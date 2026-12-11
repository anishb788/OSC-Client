#pragma once
#include <string>

namespace audio {
enum class Sfx { Hover, Select, Back, Page, Error, Home, Count };

// Opens the mixer, synthesizes UI sounds and starts background music if the
// user supplied bgm.mp3 (or bgm.ogg) in dataDir. `bufferFrames` is SDL_mixer's buffer in sample frames (0 = the default, 1024 = 21 ms
// at 48 kHz): a larger one rides out a longer stall of the audio thread (M3 Increment 17: while a big archive is extracted), and
// delays sound effects by the same amount.
void init(const std::string& dataDir, int bufferFrames = 0);
void shutdown();
void play(Sfx s);

bool hasMusic();
bool musicEnabled();  // the user's Music on/off choice (unaffected by suspension)
void toggleMusic();
// Temporarily silences the music (e.g. while the HOME exit menu is open) without changing the user's
// on/off choice. Cheap to call every frame; only acts when the value changes.
void setMusicSuspended(bool suspended);

#ifdef OPENSHOP_DEBUGTOOLS
// What the mixer is doing right now (logged once before the teardown by App::shutdown; DEBUGTOOLS builds only).
struct ExitState { int sfxPlaying = 0; bool musicPlaying = false; bool musicPaused = false; };
ExitState exitState(); // SFX channels playing, music playing / paused (a paused music still counts as playing)
#endif
} // namespace audio
