// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The calling thread's libogc (LWP) priority, for the audio log (Increment 18 Part 3, DEBUGTOOLS builds). 0 = lowest, 127 = highest. Found in the
// disassembly (devkitppc image, libogc 3.2.1 thread.o / lwpc_thread.o / newlib_syscalls.o, libSDL2.a SDL_ogcaudio.o / SDL_audio.o), and CONFIRMED by the
// console log on a Wii (2026-12-17): main thread 64; new SDL / pthread threads 0 (the pthread create path passes kernel priority 127); SDL's audio thread 80 (OGCAUDIO_ThreadInit
// calls LWP_SetThreadPriority(self, 80), its address is stored into the driver's impl table by OGCAUDIO_Init and SDL_RunAudio calls the table entry
// before its loop; that the entry is the ThreadInit slot rests on the SDL 2.28 struct layout, not checked against a header, but the 80 measured on a Wii confirms it). libogc 3.2.1 keeps no accessor,
// so this reads the thread record the way the disassembly says the kernel does: SPRG2 = the running thread's record, base priority u16 at +718 (written by
// KThreadSetPrio), current / effective one (raised while a mutex owner inherits from a waiting higher thread) u16 at +716, KThreadInit giving the main thread
// 63 in both. The kernel counts the other way round (0 = highest) and LWP_SetThreadPriority stores ~prio & 127, so LWP priority = 127 - kernel priority.
// The offsets are libogc 3.2.1's, confirmed on hardware (priorities 80 / 64 / 0 read back), with sanity checks kept anyway: the result is -1 / -1 on the PC or when the record does not look right.
#include <cstdint>

namespace threadprio {
struct Priority { int base = -1; int effective = -1; };

inline Priority current() {
	Priority p;
#ifdef __wii__
	uint32_t rec = 0;
	asm volatile("mfspr %0, 274" : "=r"(rec)); // SPRG2
	if (rec < 0x80000000u || (rec & 3) != 0) return p;
	const uint16_t eff = *reinterpret_cast<const volatile uint16_t*>(rec + 716);
	const uint16_t base = *reinterpret_cast<const volatile uint16_t*>(rec + 718);
	if (eff > 127 || base > 127) return p;
	p.base = 127 - (int)base;
	p.effective = 127 - (int)eff;
#endif
	return p;
}
} // namespace threadprio
