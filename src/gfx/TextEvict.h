#pragma once
// The eviction decision of the text texture cache, separate from SDL so a host test can drive it without a font.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace textevict {

struct Candidate {
	uint32_t lastUsed;   // the frame counter value when the string was last drawn or looked up
	size_t bytes;
};

// `frame` is the counter AFTER this frame's increment, so a string drawn this frame has lastUsed == frame - 1. Those are
// never evicted (they are on screen right now), so the cache can stay over budget when everything in it is in use.
inline bool evictable(uint32_t lastUsed, uint32_t frame) { return lastUsed + 1 < frame; }

// Age sweep (Increment 18 Part 4). A string nobody has drawn for kAgeOutFrames frames (30 s at 60 fps) is dropped, whatever the size of the cache: before this the
// sweep only ran once the cache held 400 textures, so a screen that keeps showing NEW strings (the debug build's on-screen log makes one per log line) grew to
// 400 wide textures (about 8 MB) before anything was freed. 30 s, not 3 s: a first version used 180 frames and going back to Home after 5 s on a detail page rebuilt
// about 30 textures in one frame (about 60 ms on the console, a new hitch); with 30 s a normal browse keeps its screens' text, and the idle growth is still bounded
// (at the debug screen's 3 new textures per 2 s that is about 45 textures, about 1.5 MB, instead of 400). The sweep runs every kSweepEveryFrames frames (a pass over
// the cache is cheap but pointless every frame), and every frame while the cache is over its soft count limit; the 8 MB byte budget stays the hard cap.
constexpr uint32_t kAgeOutFrames = 1800;
constexpr uint32_t kSweepEveryFrames = 60;
inline bool agedOut(uint32_t lastUsed, uint32_t frame) { return frame - lastUsed > kAgeOutFrames; }
inline bool sweepDue(uint32_t frame, size_t entries, size_t softLimit) { return entries >= softLimit || frame % kSweepEveryFrames == 0; }

// Which entries to drop, as indices into `all`, least recently used first, until what is left is at most `target` bytes
// (`total` is the sum of all bytes). Does nothing, and in particular sorts nothing, when `total` is within `budget` or
// when no entry is older than the last frame: the caller runs this every frame, and an over-budget cache full of
// on-screen text must not cost a sort per frame.
inline std::vector<size_t> choose(const std::vector<Candidate>& all, size_t total, size_t budget, size_t target, uint32_t frame) {
	std::vector<size_t> victims;
	if (total <= budget) return victims;
	for (size_t i = 0; i < all.size(); i++)
		if (evictable(all[i].lastUsed, frame)) victims.push_back(i);
	if (victims.empty()) return victims;
	std::sort(victims.begin(), victims.end(), [&](size_t a, size_t b) {
		return all[a].lastUsed != all[b].lastUsed ? all[a].lastUsed < all[b].lastUsed : a < b;
	});
	size_t left = total, n = 0;
	while (n < victims.size() && left > target) left -= std::min(left, all[victims[n++]].bytes);
	victims.resize(n);
	return victims;
}

}  // namespace textevict
