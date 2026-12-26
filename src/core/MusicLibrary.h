#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// The pure part of the music library (M4 Increment 5): which files are tracks and in what order, which one plays next, when the next one is
// loaded and the volume steps. No SDL, so the host tests link it. audio/Audio.cpp does the loading and playing (the Deck).
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace musiclib {
constexpr size_t kMaxTracks = 200; // the list is cut here (legacy bgm files included)
constexpr int kVolumeSteps = 10;   // volumes are 0..10; 10 (the default) is the loudest, the level OpenShop has always played at

enum class PlayMode : unsigned char { One, InOrder, Shuffle };

// The spelling settings.ini uses.
inline const char* playModeName(PlayMode m) { return m == PlayMode::One ? "one" : m == PlayMode::Shuffle ? "shuffle" : "inorder"; }
inline std::optional<PlayMode> parsePlayMode(const std::string& v) {
	std::string t;
	for (char c : v)
		if (!std::isspace((unsigned char)c)) t += (char)std::tolower((unsigned char)c);
	if (t == "one") return PlayMode::One;
	if (t == "inorder") return PlayMode::InOrder;
	if (t == "shuffle") return PlayMode::Shuffle;
	return std::nullopt;
}

inline int clampStep(int step) { return step < 0 ? 0 : step > kVolumeSteps ? kVolumeSteps : step; }
// The mixer volume of a step, where `full` is what step 10 means.
inline int mixerVolume(int step, int full) { return full * clampStep(step) / kVolumeSteps; }

// True for a name ending in .mp3 or .ogg (any case) that does not start with '.' (hidden files, such as the "._name" ones macOS leaves).
bool isTrackName(const std::string& name);
// The track list, as paths relative to the data folder: `legacy` (the bgm files present, in the order given), then "music/<name>" for every
// track name in `musicFiles`, sorted ignoring case. Cut at kMaxTracks; `*found` (if given) gets the count before the cut.
std::vector<std::string> buildList(const std::vector<std::string>& legacy, std::vector<std::string> musicFiles, size_t* found = nullptr);
// The index of `stored` in `list` ignoring case (FAT does too), or -1.
int findTrack(const std::vector<std::string>& list, const std::string& stored);
// One track to name, as the list spells it: `preferred` if it is listed, else `fallback`, else the first ("" with no list).
std::string shownTrack(const std::vector<std::string>& list, const std::string& preferred, const std::string& fallback);

// Which track of `count` is wanted now, and which one follows. A track that failed to load is marked bad and never picked again.
class Playlist {
public:
	void reset(int count, uint32_t seed);
	void setMode(PlayMode m); // switching to Shuffle starts a new round
	PlayMode mode() const { return mode_; }
	int current() const { return current_; }
	int playable() const;
	bool isBad(int i) const { return bad_[(size_t)i]; }
	void markBad(int i) { bad_[(size_t)i] = true; }
	void select(int i); // make `i` current (it counts as played in this Shuffle round)
	// `i` has been loaded and is the track now: the one it replaces goes into the history, unless `i` was reached with back(). Only tracks that
	// got this far are ever in the history, not those merely passed over by quick presses.
	void adopted(int i);
	// "Previous track": in Shuffle the one loaded before (the last adopted one while another is still on its way, then the history, newest first),
	// and with no history left, and in the other modes, the playable one before in name order. Returns the new current track, or -1 when none can be played.
	int back();
	void forgetHistory() { history_.clear(); heard_ = -1; }
	int randomPick();   // any playable track, or -1
	// The current track has ended: One keeps it, In order takes the following one (wrapping), Shuffle one not yet played in this round.
	// Returns the new current track, or -1 when none can be played.
	int afterEnd();
	// "Next track": the same, except that One moves on like In order.
	int skip();

private:
	static constexpr size_t kHistory = 200;
	std::vector<bool> bad_, played_;
	std::vector<int> history_;
	int current_ = -1;
	int heard_ = -1;      // the last adopted track
	bool backed_ = false; // current_ was reached with back()
	PlayMode mode_ = PlayMode::InOrder;
	std::minstd_rand rng_;
	int following() const;
	int preceding() const;
	int shuffled();
	int random(const std::vector<int>& from);
	int take(int i);
};

// What the Jukebox asks of the audio layer. At most one load is in flight and at most one track is loaded.
class Deck {
public:
	virtual ~Deck() = default;
	virtual bool startLoad(int index) = 0; // false if the load could not be started (no loader thread)
	virtual void release() = 0;            // stop and free the loaded track, if any
	virtual void adopt(int index) = 0;     // the finished load becomes the loaded track (release() has run)
	virtual void discard() = 0;            // free a finished load that is not wanted
	virtual void replay() = 0;             // the loaded track from its beginning, if it should be heard
};

// Decides what is loaded when: follows the choices, the ends of tracks and the results of loads. `now` is a millisecond clock.
class Jukebox {
public:
	static constexpr uint32_t kRetryMs = 1500; // between attempts when a load cannot be started
	static constexpr int kRetries = 5;
	static constexpr uint32_t kSlowRetryMs = 30000; // between attempts after those

	explicit Jukebox(Deck& deck) : deck_(deck) {}
	// Forgets everything. `selected` is the saved choice, kept as given until a choice or a track that cannot be played replaces it.
	void reset(std::vector<std::string> tracks, PlayMode mode, uint32_t seed, std::string selected);
	// The start: wants `first` and counts it as loading; the caller loads it itself and reports with loadDone().
	void begin(int first);
	void loadDone(bool ok, uint32_t now);
	void trackEnded(uint32_t now);
	void playFailed(uint32_t now);                       // the loaded track would not start: dropped like one that failed to load
	void next(uint32_t now);                             // "Next track"
	void previous(uint32_t now);                         // "Previous track" (Playlist::back)
	// Frees the loaded track if another is wanted: used while the music is off, so that switching it on never sounds the old one.
	void dropStale();
	bool choose(const std::string& name, uint32_t now);  // false if it is not a playable track
	void resetChoice(uint32_t now);                      // no track is chosen any more; the first playable one is wanted
	void tick(uint32_t now);                             // once per frame: retries a load that could not be started, soon at first, then slowly
	void setMode(PlayMode m) { list_.setMode(m); }

	PlayMode mode() const { return list_.mode(); }
	int randomPick() { return list_.randomPick(); }
	int playable() const { return list_.playable(); }
	// Only a lone track loops inside the mixer. Every other one plays once, so that a change of play mode never has to restart it.
	bool loopsForever() const { return list_.playable() <= 1; }
	int wanted() const { return list_.current(); } // the track that is (or is to be) playing, or -1
	int loaded() const { return loaded_; }   // index of the loaded track, or -1
	int loading() const { return loading_; } // index of the track being loaded, or -1
	const std::vector<std::string>& tracks() const { return tracks_; }
	const std::string& selected() const { return selected_; }

private:
	Deck& deck_;
	Playlist list_;
	std::vector<std::string> tracks_;
	std::string selected_;
	int loaded_ = -1, loading_ = -1;
	bool backward_ = false; // the wanted track was reached with "Previous": a track that fails is skipped that way too
	int startFailures_ = 0; // consecutive loads that could not be started
	uint32_t failedAt_ = 0;
	void request(uint32_t now);
	void release();
	void drop(int i, uint32_t now); // `i` cannot be played
};
} // namespace musiclib
