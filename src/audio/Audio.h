#pragma once
#include <string>
#include <vector>

#include "core/MusicLibrary.h"

namespace audio {
enum class Sfx { Hover, Select, Back, Page, Error, Home, Key, Count }; // Key: the on-screen keyboard's keys (M5 H15a)

// The saved audio choices (settings.ini).
struct Config {
	bool musicOn = true;
	int musicVolume = musiclib::kVolumeSteps; // 0..10
	int sfxVolume = musiclib::kVolumeSteps;   // 0..10
	std::string musicTrack;                   // a path under dataDir as listTracks() gives it; empty = none chosen
	musiclib::PlayMode playMode = musiclib::PlayMode::InOrder;
};

// Opens the mixer, synthesizes UI sounds and starts background music if the user supplied any: bgm.mp3 / bgm.ogg in dataDir, then the
// .mp3 / .ogg files in dataDir/music (musiclib::buildList). The first track is loaded here, before the first frame; every later one is
// loaded on a loader thread (see update). `bufferFrames` is SDL_mixer's buffer in sample frames (0 = the default, 1024 = 21 ms
// at 48 kHz): the size of what the mixer callback (decode + mix) produces per call (confirmed on the console: the callback chunk equals the requested frames).
// The Wii audio driver has four fixed 4608-byte device buffers (1152 stereo frames = 24 ms). On hardware (Increment 18 Part 3) a larger buffer gave no benefit
// (2048 about the same or slightly worse by ear, 4096 clearly worse; a likely mechanism is that each refill reads more of the file from the card, not measured);
// the buffer stays at 1024.
// `musicInRam` (the default): read the music file into memory first (at most 16 MB) and decode from there, so the audio thread never waits on the SD card
// behind the install worker's card I/O, which was the cause of the crackle. A file that is too big or cannot be loaded this way plays from the card instead.
// `config.musicOn` is kept even when there is no music file, so musicEnabled() stays false then, but the caller can keep the stored value
// (App saves it only if hasMusic()). A stored track that is not in the list falls back to the first one.
void init(const std::string& dataDir, int bufferFrames = 0, bool musicInRam = true, const Config& config = {});
void shutdown();
void play(Sfx s); // when every sound channel is busy the oldest sound is halted for this one (M5 H15c)
// Main thread, once per frame: starts the next track when one has ended and switches to a track the loader thread has finished loading.
void update();

// Volumes in steps of 0..10, applied at once.
void setMusicVolume(int step);
void setSfxVolume(int step);
int musicVolume();
int sfxVolume();
const std::vector<std::string>& listTracks(); // as found at start-up, paths relative to dataDir
// Both load the track on the loader thread; the one playing carries on until it is ready. They make the track the chosen one.
bool setTrack(const std::string& name); // false if it is not a playable entry of listTracks()
void nextTrack();
void previousTrack(); // makes it the chosen one, like nextTrack
void resetTrack();    // no track is chosen any more (selectedTrack() is ""); the first one is wanted
int playableTracks();
void setPlayMode(musiclib::PlayMode mode);
musiclib::PlayMode playMode();
std::string nowPlaying();    // the loaded track's entry in listTracks(), or ""
std::string wantedTrack();   // the one playing or about to (it changes as soon as next / previous / a choice is made), or ""
std::string selectedTrack(); // what to save as musicTrack: the last setTrack / nextTrack, else the value init was given (even if that file is gone)

bool hasMusic();      // at least one track
bool musicEnabled();  // the user's Music on/off choice (unaffected by suspension)
void toggleMusic();
void setMusicEnabled(bool on); // the same choice, set outright; kept even with no music file
// Temporarily silences the music (e.g. while the HOME menu or the exit question is open) without changing the user's
// on/off choice. Cheap to call every frame; only acts when the value changes.
void setMusicSuspended(bool suspended);

#ifdef OPENSHOP_DEBUGTOOLS
// Increment 18 Part 3: prints what the audio thread has done since the last call (or since the start): its LWP priority and the real mixer buffer
// (once), how regularly the mixer callback ran (gaps between callbacks in multiples of the buffer period), the worst gaps with their times, and how long
// the music file's reads took. `tag` says why now. Cheap; main thread only. A gap longer than 3 periods is an underrun suspect (the real slack on hardware turned out to be
// smaller than the 72 ms expected: late gaps of a few ms to 24 ms already clicked, see the Increment 18 Part 3 hardware results).
void logDiag(const char* tag);
// For the sound-test screen: play() that says whether the sound could be started, and a sound's chunk size (0 when there is none). The channel and
// halt counts are for the overlap log.
bool playChecked(Sfx s);
size_t soundBytes(Sfx s);
int sfxChannelsBusy();
int sfxChannels();
unsigned sfxHalted(); // sounds halted to make room since the start
// What the mixer is doing right now (logged once before the teardown by App::shutdown; DEBUGTOOLS builds only).
struct ExitState { int sfxPlaying = 0; bool musicPlaying = false; bool musicPaused = false; };
ExitState exitState(); // SFX channels playing, music playing / paused (a paused music still counts as playing)
#endif
} // namespace audio
