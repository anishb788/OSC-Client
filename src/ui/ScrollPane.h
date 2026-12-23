// SPDX-License-Identifier: GPL-3.0-or-later
// Scrolling of a text card (M4 Increment 4d), shared by the Credits and Licenses screens: the target offset moved by D-pad Up / Down (two lines), + / -
// (a page less one and a half lines) and the wheel (three lines), clamped, eased toward, and a scroll bar. The pure part (`moved`) is host-tested.
// Help (4c) has its own copy of the same rules; it was left as it was.
#pragma once
#include <algorithm>
#include <cmath>

#include "core/Input.h"
#include "core/Types.h"
#include "gfx/Gfx.h"
#include "gfx/Theme.h"
#include "ui/Ui.h"

namespace scrollpane {

// Clear space a screen leaves before the scroll bar: it lays its text out this much narrower than the text area.
inline constexpr float kScrollGap = 8;

// The new target offset. `nav` is the D-pad direction nobody used (Ui::unhandledNav), `pressed` the buttons pressed this frame, `wheel` the wheel steps
// (positive = away from the user = up). `dpad` is false while a pointer is in use on a card that is not focused, if the caller wants to ignore Up / Down.
inline float moved(float target, float maxScroll, float viewH, float lineH, uint32_t nav, uint32_t pressed, int wheel, bool dpad = true) {
	if (maxScroll <= 0) return 0;
	const float page = std::max(lineH, viewH - lineH * 1.5f);
	if (dpad && (nav & BTN_UP)) target -= lineH * 2;
	if (dpad && (nav & BTN_DOWN)) target += lineH * 2;
	if (pressed & BTN_PLUS) target += page;
	if (pressed & BTN_MINUS) target -= page;
	if (wheel) target -= lineH * 3 * (float)wheel;
	return std::clamp(target, 0.0f, maxScroll);
}

struct State {
	float shown = 0, target = 0;
	// One frame: moves the target by this frame's input and eases `shown` toward it. Returns the whole-pixel offset to draw at.
	float update(Ui& ui, float maxScroll, float viewH, float lineH, bool dpad = true) {
		target = moved(std::clamp(target, 0.0f, std::max(0.0f, maxScroll)), maxScroll, viewH, lineH, ui.unhandledNav(),
		               (ui.pressed(BTN_PLUS) ? BTN_PLUS : 0u) | (ui.pressed(BTN_MINUS) ? BTN_MINUS : 0u), ui.wheel(), dpad);
		shown = approach(shown, target, 18.0f, ui.dt);
		if (std::abs(shown - target) < 0.3f) shown = target;
		return std::round(shown);
	}
	void reset() { shown = target = 0; }
};

// The bar on the card's right edge: `contentH` is the height the whole text has (or is expected to have), `viewH` the visible part, `scroll` the offset.
inline void drawBar(Ui& ui, const Rect& card, float scroll, float viewH, float contentH) {
	const float maxScroll = contentH - viewH;
	if (maxScroll <= 0) return;
	const float trackY = card.y + 14, trackH = card.h - 28;
	const float thumbH = std::max(16.0f, trackH * viewH / contentH);
	const float thumbY = trackY + (trackH - thumbH) * std::clamp(scroll / maxScroll, 0.0f, 1.0f);
	ui.g.fillRoundRect({card.right() - 11, trackY, 4, trackH}, 2, theme::border.withAlpha(0.6f));
	ui.g.fillRoundRect({card.right() - 11, thumbY, 4, thumbH}, 2, theme::accent);
}

} // namespace scrollpane
