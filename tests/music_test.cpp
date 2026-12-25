// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 5: core/MusicLibrary: the track list (order, filtering, the 200 cap), the play modes and the volume steps.
#include <set>
#include <string>
#include <vector>

#include "Check.h"
#include "core/MusicLibrary.h"

using musiclib::PlayMode;
using Names = std::vector<std::string>;

static void testList() {
	CHECK(musiclib::isTrackName("a.mp3") && musiclib::isTrackName("B.OGG") && musiclib::isTrackName("x y.Mp3"));
	CHECK(!musiclib::isTrackName("a.wav") && !musiclib::isTrackName(".mp3") && !musiclib::isTrackName("._a.mp3") && !musiclib::isTrackName("README.txt") &&
	      !musiclib::isTrackName("mp3"));
	size_t found = 0;
	const Names l = musiclib::buildList({"bgm.mp3", "bgm.ogg"}, {"c.ogg", "README.txt", "B.mp3", "a.MP3"}, &found);
	CHECK(l == Names({"bgm.mp3", "bgm.ogg", "music/a.MP3", "music/B.mp3", "music/c.ogg"}) && found == 5); // legacy first, then ignoring case
	CHECK(musiclib::buildList({"bgm.mp3"}, {}) == Names({"bgm.mp3"}));
	CHECK(musiclib::buildList({}, {}).empty());

	Names many;
	for (int i = 299; i >= 0; i--) many.push_back("t" + std::to_string(1000 + i) + ".ogg");
	const Names capped = musiclib::buildList({}, many, &found);
	CHECK(capped.size() == 200 && found == 300 && capped.front() == "music/t1000.ogg" && capped.back() == "music/t1199.ogg");
	const Names withLegacy = musiclib::buildList({"bgm.mp3"}, many);
	CHECK(withLegacy.size() == 200 && withLegacy.front() == "bgm.mp3" && withLegacy.back() == "music/t1198.ogg"); // the cap counts the bgm file

	CHECK(musiclib::findTrack(l, "music/b.MP3") == 3 && musiclib::findTrack(l, "BGM.ogg") == 1);
	CHECK(musiclib::findTrack(l, "music/gone.ogg") == -1 && musiclib::findTrack(l, "a.MP3") == -1);
}

static musiclib::Playlist playlist(int n, PlayMode mode, uint32_t seed = 1) {
	musiclib::Playlist p;
	p.reset(n, seed);
	p.setMode(mode);
	p.select(0);
	return p;
}

static void testModes() {
	auto in = playlist(3, PlayMode::InOrder);
	CHECK(in.afterEnd() == 1 && in.afterEnd() == 2 && in.afterEnd() == 0 && in.afterEnd() == 1); // wraps

	auto one = playlist(3, PlayMode::One);
	CHECK(one.afterEnd() == 0 && one.afterEnd() == 0);
	CHECK(one.skip() == 1 && one.afterEnd() == 1); // "Next track" still moves on, and that one then loops

	for (uint32_t seed = 1; seed <= 200; seed++) {
		auto sh = playlist(3, PlayMode::Shuffle, seed);
		std::vector<int> order = {0};
		for (int i = 0; i < 11; i++) order.push_back(sh.afterEnd());
		for (size_t round = 0; round < order.size(); round += 3) // each round of three plays every track
			CHECK(std::set<int>(order.begin() + round, order.begin() + round + 3).size() == 3);
		for (size_t i = 1; i < order.size(); i++) CHECK(order[i] != order[i - 1]); // also across rounds
	}

	// switching to Shuffle starts a round in which the current track has played
	auto sw = playlist(3, PlayMode::InOrder);
	sw.afterEnd();
	sw.afterEnd(); // 2 is current, 0..2 have played
	sw.setMode(PlayMode::Shuffle);
	const int a = sw.afterEnd(), b = sw.afterEnd();
	CHECK(std::set<int>({2, a, b}).size() == 3);

	auto solo = playlist(1, PlayMode::Shuffle);
	CHECK(solo.afterEnd() == 0 && solo.skip() == 0);
}

static void testBad() {
	for (PlayMode m : {PlayMode::One, PlayMode::InOrder, PlayMode::Shuffle}) {
		auto p = playlist(3, m);
		p.markBad(0);
		CHECK(p.playable() == 2);
		for (int i = 0; i < 6; i++) CHECK(p.afterEnd() > 0);
		p.markBad(1);
		p.markBad(2);
		CHECK(p.playable() == 0 && p.afterEnd() == -1 && p.skip() == -1 && p.randomPick() == -1);
	}
	auto p = playlist(3, PlayMode::InOrder);
	p.markBad(1);
	CHECK(p.afterEnd() == 2);
	musiclib::Playlist empty;
	empty.reset(0, 1);
	CHECK(empty.playable() == 0 && empty.current() == -1 && empty.afterEnd() == -1 && empty.skip() == -1);
}

// A Deck that records what it was asked, as one letter and the index: L load, R release (only with a track), A adopt, D discard, P replay.
struct FakeDeck : musiclib::Deck {
	std::string calls;
	bool canStart = true, held = false;
	bool startLoad(int i) override {
		calls += (canStart ? "L" : "x") + std::to_string(i) + " ";
		return canStart;
	}
	void release() override {
		if (held) calls += "R ";
		held = false;
	}
	void adopt(int i) override {
		CHECK(!held); // never two tracks playing
		held = true;
		calls += "A" + std::to_string(i) + " ";
	}
	void discard() override { calls += "D "; }
	void replay() override { calls += "P "; }
	std::string take() {
		std::string c = calls;
		calls.clear();
		return c;
	}
};

static const Names kThree = {"music/a.ogg", "music/b.ogg", "music/c.ogg"};

// Three tracks, the first one loaded.
struct Box {
	FakeDeck deck;
	musiclib::Jukebox box{deck};
	explicit Box(PlayMode mode = PlayMode::InOrder, const std::string& saved = "") {
		box.reset(kThree, mode, 1, saved);
		box.begin(0);
		box.loadDone(true, 0);
		deck.take();
	}
};

static void testJukebox() {
	{ // a track ends: freed, the next loaded, adopted
		Box b;
		b.box.trackEnded(0);
		CHECK(b.deck.take() == "R L1 " && b.box.loaded() == -1 && b.box.loading() == 1);
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "A1 " && b.box.loaded() == 1 && b.box.selected().empty()); // advancing is not a choice
	}
	{ // a quick second Next: the first load is stale
		Box b;
		b.box.next(0);
		b.box.next(0);
		CHECK(b.deck.take() == "L1 " && b.box.loaded() == 0 && b.box.selected() == "music/c.ogg");
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "D L2 " && b.box.loaded() == 0); // the old one plays on
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "R A2 ");
	}
	{ // back to the playing track while another loads: the load is dropped, nothing restarts
		Box b;
		b.box.next(0);
		CHECK(b.box.choose("music/A.ogg", 0));
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "L1 D " && b.box.loaded() == 0 && b.box.loading() == -1);
	}
	{ // the playing track ends while a load runs
		Box b;
		b.box.next(0);
		b.box.trackEnded(0);
		CHECK(b.deck.take() == "L1 R " && b.box.selected() == "music/b.ogg");
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "A1 ");
	}
	{ // ... while a stale load runs, the choice being the track that ended
		Box b;
		b.box.next(0);
		b.box.choose("music/a.ogg", 0);
		b.box.trackEnded(0);
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "L1 R D L0 ");
	}
	{ // a chosen track that cannot be played: skipped, and the saved choice moves with it
		Box b;
		CHECK(b.box.choose("music/b.ogg", 0));
		b.box.loadDone(false, 0);
		CHECK(b.deck.take() == "L1 D L2 " && b.box.selected() == "music/c.ogg" && b.box.playable() == 2);
		CHECK(!b.box.choose("music/b.ogg", 0));
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "R A2 ");
	}
	{ // a failed load that was not the chosen one leaves the choice alone
		Box b(PlayMode::InOrder, "music/a.ogg");
		b.box.trackEnded(0);
		b.box.loadDone(false, 0);
		CHECK(b.deck.take() == "R L1 D L2 " && b.box.selected() == "music/a.ogg");
	}
	{ // the saved track at start-up cannot be played
		FakeDeck deck;
		musiclib::Jukebox box(deck);
		box.reset(kThree, PlayMode::InOrder, 1, "MUSIC/B.ogg");
		box.begin(1);
		box.loadDone(false, 0);
		CHECK(deck.take() == "D L2 " && box.selected() == "music/c.ogg");
	}
	{ // nothing playable
		FakeDeck deck;
		musiclib::Jukebox box(deck);
		box.reset({"bgm.mp3"}, PlayMode::InOrder, 1, "bgm.mp3");
		box.begin(0);
		box.loadDone(false, 0);
		box.tick(100000);
		box.next(100000);
		CHECK(deck.take() == "D " && box.playable() == 0 && box.selected() == "bgm.mp3");
	}
	{ // One replays; leaving One changes only what follows. Only a lone track loops in the mixer.
		Box b(PlayMode::One);
		CHECK(!b.box.loopsForever());
		b.box.trackEnded(0);
		CHECK(b.deck.take() == "P ");
		b.box.setMode(PlayMode::InOrder);
		CHECK(b.deck.take().empty() && b.box.loaded() == 0);
		b.box.trackEnded(0);
		CHECK(b.deck.take() == "R L1 ");
	}
	{ // the load cannot be started: retried after a delay, then it works
		Box b;
		b.deck.canStart = false;
		b.box.trackEnded(1000);
		CHECK(b.deck.take() == "R x1 " && b.box.loaded() == -1 && b.box.loading() == -1);
		b.box.tick(1000 + musiclib::Jukebox::kRetryMs - 1);
		CHECK(b.deck.take().empty());
		b.deck.canStart = true;
		b.box.tick(1000 + musiclib::Jukebox::kRetryMs);
		CHECK(b.deck.take() == "L1 ");
		b.box.loadDone(true, 3000);
		b.box.tick(100000);
		CHECK(b.deck.take() == "A1 ");
	}
	{ // ... after kRetries quick retries it goes on slowly, also once the playing track has ended, and recovers
		Box b;
		b.deck.canStart = false;
		b.box.next(0); // the old track plays on
		uint32_t t = 0;
		for (int i = 0; i < musiclib::Jukebox::kRetries; i++) b.box.tick(t += musiclib::Jukebox::kRetryMs);
		std::string want;
		for (int i = 0; i <= musiclib::Jukebox::kRetries; i++) want += "x1 ";
		CHECK(b.deck.take() == want && b.box.loaded() == 0);
		for (int frame = 1; frame <= 100; frame++) b.box.tick(t + (uint32_t)frame * 16);
		CHECK(b.deck.take().empty()); // never every frame
		b.box.trackEnded(t += 2000);
		CHECK(b.deck.take() == "R x1 " && b.box.loaded() == -1);
		b.box.tick(t + musiclib::Jukebox::kSlowRetryMs - 1);
		CHECK(b.deck.take().empty());
		b.box.tick(t += musiclib::Jukebox::kSlowRetryMs);
		b.box.tick(t + 16);
		CHECK(b.deck.take() == "x1 ");
		b.deck.canStart = true;
		b.box.tick(t + musiclib::Jukebox::kSlowRetryMs);
		b.box.loadDone(true, t);
		CHECK(b.deck.take() == "L1 A1 ");
	}
	{ // the loaded track will not start: dropped and the next loaded; One mode does not retry it
		Box b(PlayMode::One, "music/a.ogg");
		b.box.playFailed(0);
		CHECK(b.deck.take() == "R L1 " && b.box.playable() == 2 && b.box.selected() == "music/b.ogg");
		b.box.loadDone(true, 0);
		b.box.playFailed(0);
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "A1 R L2 A2 ");
		b.box.playFailed(0); // the last one
		for (uint32_t t = 0; t < 100000; t += 500) {
			b.box.tick(t);
			b.box.playFailed(t);
			b.box.next(t);
		}
		CHECK(b.deck.take() == "R " && b.box.playable() == 0 && b.box.loaded() == -1 && b.box.loading() == -1);
	}
	{ // ... while another load is in flight: only dropped, that load goes on
		Box b;
		b.box.next(0);
		b.box.playFailed(0);
		CHECK(b.deck.take() == "L1 R " && b.box.playable() == 2 && b.box.selected() == "music/b.ogg");
		b.box.loadDone(true, 0);
		CHECK(b.deck.take() == "A1 ");
	}
	{ // a failed start while a track plays: it plays on, and when it ends the wanted one is not passed over
		Box b;
		b.deck.canStart = false;
		b.box.next(0);
		b.deck.canStart = true;
		b.box.trackEnded(10);
		CHECK(b.deck.take() == "x1 R L1 ");
	}
}

static void testValues() {
	CHECK(musiclib::mixerVolume(10, 70) == 70 && musiclib::mixerVolume(10, 128) == 128); // step 10 is the level before volumes existed
	CHECK(musiclib::mixerVolume(0, 70) == 0 && musiclib::mixerVolume(5, 70) == 35 && musiclib::mixerVolume(11, 70) == 70 && musiclib::mixerVolume(-1, 70) == 0);
	for (PlayMode m : {PlayMode::One, PlayMode::InOrder, PlayMode::Shuffle}) CHECK(musiclib::parsePlayMode(musiclib::playModeName(m)) == m);
	CHECK(musiclib::parsePlayMode(" InOrder ") == PlayMode::InOrder && !musiclib::parsePlayMode("loop"));
}

int main() {
	testList();
	testModes();
	testBad();
	testJukebox();
	testValues();
	return checkReport("music_test");
}
