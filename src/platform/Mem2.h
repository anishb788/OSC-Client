// SPDX-License-Identifier: GPL-3.0-or-later
// Buffers for large files kept in memory (M4 15: the fallback font and the music tracks). On the Wii it lives in MEM2, so MEM1 (24 MB, shared with the code,
// the framebuffers and the textures) is left alone. On the PC it is ordinary memory. Header only: the host tests link Text without Platform.cpp.
#pragma once
#include <cstddef>

#ifdef __wii__
#include <ogc/irq.h>
#include <ogc/system.h>
#else
#include <new>
#include <vector>
#endif

namespace mem2 {

#ifdef __wii__
inline size_t gReserved = 0; // bytes taken from the top of the MEM2 arena (changed with interrupts off)
inline size_t reservedBytes() { return gReserved; }

// Takes `bytes` (rounded up to 32) off the top of the MEM2 arena for good; null when that would leave under `keepFree` of it. libogc's sbrk reads
// the arena's top on every call, so the heap, which grows from the bottom, stays below the block. Any thread (sbrk runs with interrupts off too).
inline void* reserve(size_t bytes, size_t keepFree = 1u << 20) {
	bytes = (bytes + 31) & ~size_t(31);
	const u32 level = IRQ_Disable(); // another thread's malloc may be moving the arena's bottom
	const u32 lo = (u32)SYS_GetArena2Lo(), hi = (u32)SYS_GetArena2Hi() & ~31u;
	void* block = nullptr;
	if (hi > lo && hi - lo >= bytes + keepFree) {
		block = (void*)(hi - bytes);
		SYS_SetArena2Hi(block);
		gReserved += bytes;
	}
	IRQ_Restore(level);
	return block;
}
#else
inline size_t reservedBytes() { return 0; }
#endif

// One file's worth of memory. On the Wii the reservation is kept by clear() and used again by a later resize() that fits in it.
class Buffer {
public:
	// Room for n bytes (contents undefined); false when there is none, and the buffer is then empty.
	bool resize(size_t n) {
		size_ = 0;
#ifdef __wii__
		if (n > capacity_) {
			void* block = reserve(n);
			if (!block) return false;
			data_ = (unsigned char*)block;
			capacity_ = n;
		}
#else
		try {
			data_.resize(n);
		} catch (const std::bad_alloc&) {
			return false;
		}
#endif
		size_ = n;
		return true;
	}
	void clear() {
		size_ = 0;
#ifndef __wii__
		std::vector<unsigned char>().swap(data_);
#endif
	}
	unsigned char* data() {
#ifdef __wii__
		return data_;
#else
		return data_.data();
#endif
	}
	size_t size() const { return size_; }
	bool empty() const { return size_ == 0; }

private:
#ifdef __wii__
	unsigned char* data_ = nullptr;
	size_t capacity_ = 0;
#else
	std::vector<unsigned char> data_;
#endif
	size_t size_ = 0;
};

} // namespace mem2
