// SPDX-License-Identifier: GPL-3.0-or-later
// Scrolling of a text card (M4 Increment 4d), shared by the Credits, Licenses, Help and Detail screens (and the debug network test): the target offset
// moved by D-pad Up / Down (two lines), + / - (a page less one and a half lines) and the wheel (three lines; neither step is more than a page), clamped,
// eased toward, and a scroll bar. Settings uses only State's barInput() and ease(), and drawBar(): its rows have their own D-pad and wheel steps.
// M5 H5a: the bar is a control. It is thin until the pointer is over it, then widens; A held on the thumb drags it, and A on the track pages one view towards
// the click. M5 H5c: B held on the card and moved scrolls it until release (Ui::dragArea). The pure parts (`moved`, `barGeom`, `dragScroll`, `pageToward`) are host-tested.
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

// The bar: its drawn width at rest and under the pointer, the width the pointer can hit (centred on it), and where its centre is.
inline constexpr float kBarW = 3, kBarWideW = 10, kBarHitW = 28;
inline constexpr float kBarFromRight = 9;   // the bar's centre, in from the card's right edge
inline constexpr float kTrackPad = 14;      // the track's ends, in from the card's top and bottom (less in a very short card)
inline constexpr float kMinThumb = 16;
inline constexpr float kThumbSlack = 6;     // A this close above or below the thumb still grabs it; also how far the hit area passes the track's ends

// One view towards a click or a + / - press: the view less one and a half lines, at least one line.
inline float pageStep(float viewH, float lineH) { return std::max(lineH, viewH - lineH * 1.5f); }

// The new target offset. `nav` is the D-pad direction nobody used (Ui::unhandledNav), `pressed` the buttons pressed this frame, `wheel` the wheel steps
// (positive = away from the user = up). `dpad` is false while a pointer is in use on a card that is not focused, if the caller wants to ignore Up / Down.
inline float moved(float target, float maxScroll, float viewH, float lineH, uint32_t nav, uint32_t pressed, int wheel, bool dpad = true) {
	if (maxScroll <= 0) return 0;
	const float page = pageStep(viewH, lineH);
	const float step = std::min(lineH * 2, page); // never past what was not yet shown (Detail's one-line panel)
	if (dpad && (nav & BTN_UP)) target -= step;
	if (dpad && (nav & BTN_DOWN)) target += step;
	if (pressed & BTN_PLUS) target += page;
	if (pressed & BTN_MINUS) target -= page;
	if (wheel) target -= std::min(lineH * 3, page) * (float)wheel;
	return std::clamp(target, 0.0f, maxScroll);
}

struct Bar {
	Rect track, thumb, hit;   // `hit` is the pointer's target: wider than the drawn bar, the same at rest and widened
	float maxScroll = 0;      // 0 = nothing scrolls: no bar, the rects are empty
	bool shows() const { return maxScroll > 0; }
};

// `card` is the card the bar sits on the right edge of, `contentH` the height the whole content has (or is expected to have), `viewH` the visible part,
// `scroll` the offset, `width` the drawn width.
inline Bar barGeom(const Rect& card, float scroll, float viewH, float contentH, float width = kBarW) {
	Bar b;
	if (contentH - viewH <= 0) return b;
	b.maxScroll = contentH - viewH;
	const float pad = std::min(kTrackPad, card.h / 8), cx = card.right() - kBarFromRight, x = std::floor(cx - width / 2);
	b.track = {x, card.y + pad, width, card.h - 2 * pad};
	const float thumbH = std::min(b.track.h, std::max(kMinThumb, b.track.h * viewH / contentH));
	b.thumb = {x, b.track.y + (b.track.h - thumbH) * std::clamp(scroll / b.maxScroll, 0.0f, 1.0f), width, thumbH};
	b.hit = {cx - kBarHitW / 2, b.track.y - kThumbSlack, kBarHitW, b.track.h + 2 * kThumbSlack};
	return b;
}

// The part of the card left of the bar's hit area: what a card that is itself an item gives the pointer, so the two never overlap.
inline Rect besideBar(const Rect& card) { return {card.x, card.y, card.w - kBarFromRight - kBarHitW / 2, card.h}; }

inline bool onThumb(const Bar& b, float py) { return py >= b.thumb.y - kThumbSlack && py < b.thumb.bottom() + kThumbSlack; }

// The offset while the thumb is dragged: `grabDy` is how far below the thumb's top the pointer took hold of it.
inline float dragScroll(const Bar& b, float py, float grabDy) {
	const float travel = b.track.h - b.thumb.h;
	if (travel <= 0) return 0;
	return std::clamp((py - grabDy - b.track.y) / travel, 0.0f, 1.0f) * b.maxScroll;
}

// The target after A on the track at `py`: one page towards it.
inline float pageToward(const Bar& b, float target, float py, float page) {
	return std::clamp(target + (py < b.thumb.y ? -page : page), 0.0f, b.maxScroll);
}

struct State {
	float shown = 0, target = 0;
	float grabDy = 0; // while the thumb is held
	// The bar's input, and the card's B scroll (Ui::dragArea), for a frame: call before update() (which clamps to what has been laid out). `contentH` and `viewH` as for drawBar.
	void barInput(Ui& ui, Id id, const Rect& card, float viewH, float contentH, float page) {
		const Bar b = barGeom(card, shown, viewH, contentH);
		if (!b.shows()) return;
		// B scroll (M5 H5c): B held anywhere on the card scrolls it, faster the further the pointer is from the press point.
		if (const std::optional<float> by = ui.dragArea(id, card)) shown = target = std::clamp(shown + *by, 0.0f, b.maxScroll);
		ui.pointerOnlyNext();       // the D-pad scrolls without it
		ui.silenceNextActivation(); // scrolling is silent, as with the wheel, + / - and the D-pad
		if (ui.item(id, b.hit) && ui.pointerMode() && ui.in.pointerValid) {
			if (onThumb(b, ui.in.py)) {
				grabDy = ui.in.py - b.thumb.y;
				ui.grab(id);
			} else {
				target = pageToward(b, target, ui.in.py, page);
			}
		}
		if (ui.grabbed(id) && ui.in.pointerValid) shown = target = dragScroll(b, ui.in.py, grabDy); // the content follows the pointer at once
	}
	// Eases `shown` toward `target`.
	void ease(float dt) {
		shown = approach(shown, target, theme::anim::kScrollRate, dt);
		if (std::abs(shown - target) < 0.3f) shown = target;
	}
	// One frame: moves the target by this frame's input and eases `shown` toward it. Returns the whole-pixel offset to draw at. + / - and the wheel
	// do nothing during a B scroll, which alone moves the content.
	float update(Ui& ui, float maxScroll, float viewH, float lineH, bool dpad = true) {
		const float limit = std::max(0.0f, maxScroll);
		const bool free = !ui.dragging();
		target = moved(std::clamp(target, 0.0f, limit), maxScroll, viewH, lineH, ui.unhandledNav(),
		               (free && ui.pressed(BTN_PLUS) ? BTN_PLUS : 0u) | (free && ui.pressed(BTN_MINUS) ? BTN_MINUS : 0u), free ? ui.wheel() : 0, dpad);
		shown = std::clamp(shown, 0.0f, limit);
		ease(ui.dt);
		return std::round(shown);
	}
	void reset() { shown = target = 0; }
};

// The bar on the card's right edge. At rest a thin track and thumb; under the pointer, or held, both widen and the thumb takes the glossy button look.
inline void drawBar(Ui& ui, Id id, const Rect& card, float scroll, float viewH, float contentH) {
	const Bar rest = barGeom(card, scroll, viewH, contentH);
	if (!rest.shows()) return;
	const bool held = ui.grabbed(id);
	const bool over = held || (!ui.dragging() && ui.onTop() && ui.pointerMode() && ui.in.pointerValid && rest.hit.contains(ui.in.px, ui.in.py));
	const float wide = ui.ease(id, over ? 1.0f : 0.0f, theme::anim::kScrollBarRate);
	const Bar b = barGeom(card, scroll, viewH, contentH, kBarW + (kBarWideW - kBarW) * wide);
	ui.g.fillRoundRect(b.track, b.track.w / 2, theme::border.withAlpha(0.6f));
	if (wide < 0.01f) {
		ui.g.fillRoundRect(b.thumb, b.thumb.w / 2, theme::accent);
		return;
	}
	// An upright button: outline, body, and the shine down its left side.
	const theme::Gloss& gloss = held ? theme::glossSelected : theme::glossPrimary;
	ui.g.fillRoundRect(b.thumb, b.thumb.w / 2, lerp(theme::accent, gloss.border, wide));
	const Rect body = b.thumb.inset(1.5f * wide);
	ui.g.fillRoundRect(body, body.w / 2, held ? gloss.mid : theme::accent);
	const Rect shine{body.x + 1, body.y + 2, body.w * 0.4f, body.h - 4};
	ui.g.fillRoundRect(shine, shine.w / 2, theme::white.withAlpha(0.5f * wide));
}

} // namespace scrollpane
