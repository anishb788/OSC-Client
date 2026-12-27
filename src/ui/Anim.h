// SPDX-License-Identifier: GPL-3.0-or-later
// The curves of the animations (M4 Increments 17 and 18): pure functions of time, host-tested. The timings are theme::anim's.
#pragma once
#include <algorithm>

#include "core/Types.h"
#include "gfx/Theme.h"

namespace anim {

// How far through `sec` seconds, 0..1.
inline float progress(float since, float sec) { return sec <= 0 ? 1.0f : std::clamp(since / sec, 0.0f, 1.0f); }

// Item `index` of a screen that appeared `since` seconds ago: below its place and faint, then exactly in it (DrawMod{}).
inline DrawMod entrance(float since, int index) {
	namespace t = theme::anim;
	const float e = easeOutCubic(progress(since - t::kEntranceStaggerSec * (float)index, t::kEntranceSec));
	if (e >= 1.0f) return {};
	return {0.0f, (1.0f - e) * t::kEntranceRise, e};
}

// A page change `since` seconds ago; `dir` +1 = to the next page (both pages move left), -1 = to the previous one.
struct PageSlide {
	DrawMod out, in; // the page that is leaving and the one that is arriving
	bool done = true;
};
inline PageSlide pageSlide(float since, int dir) {
	namespace t = theme::anim;
	const float p = progress(since, t::kSlideSec);
	if (p >= 1.0f || dir == 0) return {};
	const float e = easeOutCubic(p), d = dir > 0 ? 1.0f : -1.0f;
	PageSlide s;
	s.done = false;
	s.out = {-d * t::kSlideTravel * e, 0.0f, 1.0f - progress(p, t::kSlideOutEnd)};
	s.in = {d * t::kSlideTravel * (1.0f - e), 0.0f, progress(p - t::kSlideInStart, 1.0f - t::kSlideInStart)};
	return s;
}

// The slide's direction for a page turned `since` seconds after the turn before it: 0 (a cut) while that one's slide would still be running.
inline int turnDir(float since, int dir) { return since < theme::anim::kSlideSec ? 0 : dir; }

// How squashed a pill is `since` seconds after its press: 1 at once, 0 from kPressSec on.
inline float squash(float since) {
	const float p = progress(since, theme::anim::kPressSec);
	return since < 0 || p >= 1.0f ? 0.0f : 1.0f - easeOutCubic(p);
}

} // namespace anim
