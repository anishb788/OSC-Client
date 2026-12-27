// SPDX-License-Identifier: GPL-3.0-or-later
// How App::push / pop change the screen (M4 Increment 17), and the fade's one step. Pure, host-tested.
#pragma once
#include "gfx/Theme.h"

// Fade: out to white, swap, back in (the default). Cut: the new screen is there in the next frame.
enum class Transition { Fade, Cut };

namespace transition {

// `level` 0..1 (1 = white), `dir` +1 = going to white, -1 = coming back, 0 = none. One frame of `dt` seconds; true on the frame the
// screens must be swapped. `dir` is still +1 then, so that push / pop stay refused during the swap; call swapped() after it.
inline bool step(float& level, int& dir, Transition type, float dt) {
	if (dir == 0) return false;
	if (dir == 1 && type == Transition::Cut) {
		level = 0;
		return true;
	}
	level += dir * dt * theme::anim::kScreenFadeRate;
	if (dir == 1 && level >= 1) {
		level = 1;
		return true;
	}
	if (dir == -1 && level <= 0) {
		level = 0;
		dir = 0;
	}
	return false;
}

// After the swap step() asked for: the fade comes back in, a cut is over.
inline void swapped(int& dir, Transition type) { dir = type == Transition::Cut ? 0 : -1; }

} // namespace transition
