// SPDX-License-Identifier: GPL-3.0-or-later
// The two buffers music tracks are read into on the Wii (M4 15 review): at most one track is loaded and one more is loading, so two slots are
// all there ever is. A slot is reserved the first time it is needed, at one size for all (the largest track that may be loaded), and kept:
// freeing a track makes its slot free for the next one. So nothing is returned to the system, nothing fragments and nothing accumulates.
// Pure (the caller supplies the reservation), so the host tests drive it. Only one thread takes at a time; another may give meanwhile.
#pragma once
#include <atomic>
#include <cstddef>

namespace musiclib {

class TrackSlots {
public:
	static constexpr int kSlots = 2;
	using Reserve = void* (*)(size_t bytes); // null = no room

	explicit TrackSlots(Reserve reserve) : reserve_(reserve) {}
	// The size every slot gets. Set it before the first take().
	void setSlotSize(size_t bytes) { size_ = bytes; }
	size_t slotSize() const { return size_; }

	// A free slot for `bytes`: one already reserved if there is one, else a new one. Null when `bytes` is 0 or more than the slot size, both slots
	// are taken, or the reservation fails (it is tried again the next time).
	unsigned char* take(size_t bytes) {
		if (bytes == 0 || bytes > size_) return nullptr;
		for (int i = 0; i < kSlots; i++)
			if (block_[i].load() && !busy_[i].exchange(true)) return block_[i].load();
		for (int i = 0; i < kSlots; i++) {
			if (block_[i].load()) continue;
			unsigned char* p = static_cast<unsigned char*>(reserve_(size_));
			if (!p) return nullptr;
			busy_[i].store(true);
			block_[i].store(p);
			return p;
		}
		return nullptr;
	}
	// `p` came from take() (null is ignored).
	void give(const unsigned char* p) {
		for (int i = 0; p && i < kSlots; i++)
			if (block_[i].load() == p) busy_[i].store(false);
	}
	int reserved() const {
		int n = 0;
		for (const auto& b : block_) n += b.load() != nullptr;
		return n;
	}

private:
	Reserve reserve_;
	size_t size_ = 0;
	std::atomic<unsigned char*> block_[kSlots]{};
	std::atomic<bool> busy_[kSlots]{};
};

} // namespace musiclib
