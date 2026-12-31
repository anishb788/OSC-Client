// SPDX-License-Identifier: GPL-3.0-or-later
// The pointer hand's tilt with the Remote's roll (M5 H7b): the smoothing of the angle and the turned quad. Pure, host-tested.
// Angles are in degrees, positive = clockwise on screen (the Remote twisted to the right).
#pragma once
#include <array>
#include <cmath>

#include "gfx/Theme.h" // theme::anim::kTilt*: the tuning (every timing lives there)

namespace tilt {
// Into [-180, 180].
inline float wrap(float deg) { return std::remainder(deg, 360.0f); }

class Filter {
public:
	// One frame. With no orientation (`valid` false: no Remote data, the PC) the angle is held: a frame without accelerometer data does not twitch the hand.
	float update(float rollDeg, bool valid, float dt) {
		if (!valid || !std::isfinite(rollDeg)) return angle_;
		if (std::fabs(wrap(rollDeg - target_)) > theme::anim::kTiltDeadBandDeg) target_ = std::fabs(wrap(rollDeg)) < theme::anim::kTiltUprightDeg ? 0.0f : wrap(rollDeg);
		// The short way round, by the share of the gap that `dt` closes, so the frame rate does not change the motion.
		angle_ = wrap(angle_ + wrap(target_ - angle_) * (1.0f - std::exp(-std::fmax(dt, 0.0f) / theme::anim::kTiltSec)));
		if (target_ == 0.0f && std::fabs(angle_) < theme::anim::kTiltRestDeg) angle_ = 0.0f;
		return angle_;
	}
	float angle() const { return angle_; }

private:
	float angle_ = 0, target_ = 0;
};

struct Corner { float x, y, u, v; }; // output pixels, and the place in the texture (0..1)

// A w x h image turned `deg` about its hotspot, the hotspot at layout point (px, py): top left, top right, bottom right, bottom left. Turned in layout
// px and only then squeezed by `sx`, so the image keeps its shape on a 16:9 TV. (dx, dy) shifts the result in layout px after the turn (the shadow: it
// falls the same way at every angle).
inline std::array<Corner, 4> quad(int w, int h, int hotX, int hotY, float px, float py, float dx, float dy, float deg, float sx) {
	const float a = deg * 0.017453292f, co = std::cos(a), si = std::sin(a);
	const auto corner = [&](int cx, int cy) {
		const float x = (float)(cx - hotX), y = (float)(cy - hotY);
		return Corner{(px + x * co - y * si + dx) * sx, py + x * si + y * co + dy, cx ? 1.0f : 0.0f, cy ? 1.0f : 0.0f};
	};
	return {corner(0, 0), corner(w, 0), corner(w, h), corner(0, h)};
}
} // namespace tilt
