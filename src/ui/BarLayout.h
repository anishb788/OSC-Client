// SPDX-License-Identifier: GPL-3.0-or-later
// Where the hints that name a button sit (M5 H6c): the bottom bar's boxes and Loading's cancel line. Pure, so the host tests check the screens' own
// numbers (widget_test, testGlyphHintsFit).
#pragma once
#include "core/Types.h"

namespace barlayout {

inline constexpr float kItemTop = 12, kItemH = 40;   // a bottom-bar item, from the bar's top edge
inline constexpr float kDetailHintW = 260;           // Detail's scroll hint
inline constexpr float kSearchHintW = 300;           // Search's "+ searches"
inline constexpr float kScrollHintW = 320;           // Help's and Licenses' scroll hint

// A hint box `w` wide against the right margin.
inline Rect rightHint(float screenW, float screenH, float margin, float bottomBarH, float w) {
	return {screenW - margin - w, screenH - bottomBarH + kItemTop, w, kItemH};
}

// Home: the music hint (`hintW` wide; 0 = none) against the right margin, and the room it leaves the credit, right of the Exit pill.
inline Rect homeMusicHint(float screenW, float screenH, float margin, float bottomBarH, float hintW) {
	return {screenW - margin - hintW - 2, screenH - bottomBarH + kItemTop, hintW + 2, kItemH};
}
inline Rect homeCredit(float screenW, float screenH, float margin, float bottomBarH, float hintW) {
	const float left = margin + 136, right = hintW > 0 ? screenW - margin - hintW - 16 : screenW - margin - 136;
	return {left, screenH - bottomBarH + kItemTop, right - left, kItemH};
}

// Loading during a Refresh: the info chip's slot under the spinner, then the cancel line. The catalog's credit keeps the screen's foot.
inline float loadingChipY(float screenH) { return screenH * 0.52f + 90; }
inline float loadingCancelY(float screenH) { return loadingChipY(screenH) + 32 + 14; }
inline float loadingCreditY(float screenH) { return screenH - 48; }

} // namespace barlayout
