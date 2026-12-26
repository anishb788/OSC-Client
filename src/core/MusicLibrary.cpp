// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/MusicLibrary.h"

#include <algorithm>
#include <utility>

#include "core/Log.h"

namespace musiclib {
namespace {
std::string lowered(const std::string& s) {
	std::string t = s;
	for (char& c : t) c = (char)std::tolower((unsigned char)c);
	return t;
}
} // namespace

bool isTrackName(const std::string& name) {
	if (name.size() < 5 || name[0] == '.') return false;
	const std::string ext = lowered(name.substr(name.size() - 4));
	return ext == ".mp3" || ext == ".ogg";
}

std::vector<std::string> buildList(const std::vector<std::string>& legacy, std::vector<std::string> musicFiles, size_t* found) {
	musicFiles.erase(std::remove_if(musicFiles.begin(), musicFiles.end(), [](const std::string& n) { return !isTrackName(n); }), musicFiles.end());
	std::sort(musicFiles.begin(), musicFiles.end(), [](const std::string& a, const std::string& b) {
		const std::string la = lowered(a), lb = lowered(b);
		return la != lb ? la < lb : a < b;
	});
	std::vector<std::string> list = legacy;
	for (const std::string& n : musicFiles) list.push_back("music/" + n);
	if (found) *found = list.size();
	if (list.size() > kMaxTracks) list.resize(kMaxTracks);
	return list;
}

int findTrack(const std::vector<std::string>& list, const std::string& stored) {
	const std::string want = lowered(stored);
	for (size_t i = 0; i < list.size(); i++)
		if (lowered(list[i]) == want) return (int)i;
	return -1;
}

std::string shownTrack(const std::vector<std::string>& list, const std::string& preferred, const std::string& fallback) {
	if (list.empty()) return "";
	int i = findTrack(list, preferred);
	if (i < 0) i = findTrack(list, fallback);
	return list[(size_t)std::max(i, 0)];
}

void Playlist::reset(int count, uint32_t seed) {
	bad_.assign((size_t)count, false);
	played_.assign((size_t)count, false);
	forgetHistory();
	backed_ = false;
	current_ = -1;
	rng_.seed(seed);
}

void Playlist::setMode(PlayMode m) {
	if (m == PlayMode::Shuffle && mode_ != PlayMode::Shuffle) {
		std::fill(played_.begin(), played_.end(), false);
		if (current_ >= 0) played_[(size_t)current_] = true;
	}
	mode_ = m;
}

int Playlist::playable() const { return (int)std::count(bad_.begin(), bad_.end(), false); }

void Playlist::select(int i) {
	backed_ = false;
	current_ = i;
	played_[(size_t)i] = true;
}

int Playlist::random(const std::vector<int>& from) {
	if (from.empty()) return -1;
	return from[std::uniform_int_distribution<size_t>(0, from.size() - 1)(rng_)];
}

int Playlist::randomPick() {
	std::vector<int> good;
	for (size_t i = 0; i < bad_.size(); i++)
		if (!bad_[i]) good.push_back((int)i);
	return random(good);
}

// The first playable track after the current one, wrapping; the current one itself when it is the only one.
int Playlist::following() const {
	const int n = (int)bad_.size();
	for (int step = 1; step <= n; step++) {
		const int i = (std::max(current_, -1) + step) % n;
		if (!bad_[(size_t)i]) return i;
	}
	return -1;
}

void Playlist::adopted(int i) {
	if (!backed_ && heard_ >= 0 && i != heard_) {
		history_.push_back(heard_);
		if (history_.size() > kHistory) history_.erase(history_.begin());
	}
	heard_ = i;
}

int Playlist::preceding() const {
	const int n = (int)bad_.size();
	for (int step = 1; step <= n; step++) {
		const int i = ((std::max(current_, 0) - step) % n + n) % n;
		if (!bad_[(size_t)i]) return i;
	}
	return -1;
}

int Playlist::back() {
	int i = -1;
	// Moved on but nothing new loaded yet: the track before is the one still loaded.
	if (mode_ == PlayMode::Shuffle && !backed_ && heard_ >= 0 && heard_ != current_ && !bad_[(size_t)heard_]) i = heard_;
	while (mode_ == PlayMode::Shuffle && i < 0 && !history_.empty()) {
		const int h = history_.back();
		history_.pop_back();
		if (!bad_[(size_t)h] && h != current_) i = h;
	}
	if (i < 0) i = preceding();
	if (i >= 0) {
		current_ = i; // not select(): going back adds nothing to the history
		backed_ = true;
		played_[(size_t)i] = true;
	}
	return i;
}

int Playlist::shuffled() {
	std::vector<int> left;
	for (size_t i = 0; i < bad_.size(); i++)
		if (!bad_[i] && !played_[i]) left.push_back((int)i);
	if (left.empty()) { // everything has played: a new round, not starting with the track that just ended
		std::fill(played_.begin(), played_.end(), false);
		for (size_t i = 0; i < bad_.size(); i++)
			if (!bad_[i] && (int)i != current_) left.push_back((int)i);
	}
	const int pick = random(left);
	return pick >= 0 ? pick : following();
}

int Playlist::take(int i) {
	if (i >= 0) select(i);
	return i;
}

int Playlist::skip() { return take(mode_ == PlayMode::Shuffle ? shuffled() : following()); }

int Playlist::afterEnd() {
	if (mode_ == PlayMode::One && current_ >= 0 && !bad_[(size_t)current_]) return current_;
	return skip();
}

void Jukebox::reset(std::vector<std::string> tracks, PlayMode mode, uint32_t seed, std::string selected) {
	tracks_ = std::move(tracks);
	selected_ = std::move(selected);
	list_.reset((int)tracks_.size(), seed);
	list_.setMode(mode);
	loaded_ = loading_ = -1;
	startFailures_ = 0;
}

void Jukebox::begin(int first) {
	list_.select(first);
	loading_ = first;
}

// Loads the wanted track unless it is the loaded one. While a load is in flight nothing is started: loadDone() looks again.
void Jukebox::request(uint32_t now) {
	const int i = list_.current();
	if (loading_ >= 0 || i < 0 || i == loaded_) return;
	if (deck_.startLoad(i)) {
		loading_ = i;
		startFailures_ = 0;
		return;
	}
	failedAt_ = now;
	if (startFailures_ > kRetries) return; // already on the slow retries, said once
	if (++startFailures_ <= kRetries)
		LOG("Background music: %s could not be loaded, trying again in %u ms (%d of %d)", tracks_[(size_t)i].c_str(), (unsigned)kRetryMs, startFailures_, kRetries);
	else
		LOG("Background music: %s still cannot be loaded, trying again every %u s", tracks_[(size_t)i].c_str(), (unsigned)(kSlowRetryMs / 1000));
}

void Jukebox::tick(uint32_t now) {
	if (startFailures_ == 0 || now - failedAt_ < (startFailures_ > kRetries ? kSlowRetryMs : kRetryMs)) return;
	if (list_.current() == loaded_) startFailures_ = 0; // the wanted track is there after all
	else request(now);
}

void Jukebox::release() {
	deck_.release();
	loaded_ = -1;
}

void Jukebox::loadDone(bool ok, uint32_t now) {
	const int i = loading_;
	if (i < 0) return;
	loading_ = -1;
	if (i != list_.current()) { // the choice changed while it loaded
		deck_.discard();
		request(now);
		return;
	}
	if (!ok) {
		deck_.discard();
		drop(i, now);
		return;
	}
	release();
	loaded_ = i;
	list_.adopted(i);
	deck_.adopt(i);
}

// Never picks it again. If it was the wanted one the next is loaded; with none left, this says so once and nothing more happens.
void Jukebox::drop(int i, uint32_t now) {
	const bool chosen = findTrack(tracks_, selected_) == i;
	list_.markBad(i);
	LOG("Background music: cannot play %s, skipping it", tracks_[(size_t)i].c_str());
	if (list_.current() == i) {
		const int n = backward_ ? list_.back() : list_.skip();
		if (n < 0) {
			startFailures_ = 0;
			LOG("Background music: no track can be played");
			return;
		}
		if (chosen) { // what cannot be played is not saved: the choice moves with the skip
			selected_ = tracks_[(size_t)n];
			LOG("Background music: the chosen track is now %s", selected_.c_str());
		}
	}
	request(now);
}

void Jukebox::playFailed(uint32_t now) {
	const int i = loaded_;
	if (i < 0) return;
	release();
	drop(i, now);
}

void Jukebox::trackEnded(uint32_t now) {
	// Another track is wanted or on its way already: only make room for it.
	if (loading_ >= 0 || list_.current() != loaded_) {
		release();
		request(now);
		return;
	}
	backward_ = false;
	const int n = list_.afterEnd();
	if (n < 0) return;
	if (n == loaded_) {
		deck_.replay();
		return;
	}
	LOG("Background music: track ended, loading %s", tracks_[(size_t)n].c_str());
	release(); // freed before the next is read: one track in memory
	request(now);
}

void Jukebox::resetChoice(uint32_t now) {
	selected_.clear();
	backward_ = false;
	for (int i = 0; i < (int)tracks_.size(); i++) {
		if (list_.isBad(i)) continue;
		list_.select(i);
		list_.forgetHistory();
		if (i == loaded_) list_.adopted(i); // it carries on: nothing will be adopted
		request(now);
		return;
	}
}

void Jukebox::previous(uint32_t now) {
	const int n = list_.back();
	if (n < 0) return;
	backward_ = true;
	selected_ = tracks_[(size_t)n];
	LOG("Background music: previous track: %s", selected_.c_str());
	request(now);
}

void Jukebox::dropStale() {
	if (loaded_ >= 0 && list_.current() != loaded_) release();
}

void Jukebox::next(uint32_t now) {
	backward_ = false;
	const int n = list_.skip();
	if (n < 0) return;
	selected_ = tracks_[(size_t)n];
	LOG("Background music: next track: %s", selected_.c_str());
	request(now);
}

bool Jukebox::choose(const std::string& name, uint32_t now) {
	const int i = findTrack(tracks_, name);
	if (i < 0 || list_.isBad(i)) return false;
	selected_ = tracks_[(size_t)i];
	backward_ = false;
	list_.select(i);
	LOG("Background music: track chosen: %s", selected_.c_str());
	request(now);
	return true;
}
} // namespace musiclib
