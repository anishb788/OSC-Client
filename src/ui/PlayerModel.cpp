// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/PlayerModel.h"

#include <algorithm>
#include <cmath>

#include "core/Input.h"
#include "core/MusicLibrary.h"
#include "gfx/TextSize.h"
#include "ui/SettingsRows.h"

namespace player {
namespace {
constexpr float kNameTop = 74, kNameH = 56, kListW = 52;
constexpr float kMid = 188; // the centre line of the transport buttons
constexpr float kPlayW = 72, kPlayH = 64, kSkipW = 60, kSkipH = 52, kModeW = 48, kGap = 16;
constexpr float kVolH = 70, kMusicTop = 236, kSfxTop = 320;

VolumeRects volumeRects(float x, float y, float w) {
	VolumeRects v;
	v.card = {x, y, w, kVolH};
	const float cy = v.card.cy();
	v.icon = {x + 16, cy - 13, 26, 26};
	v.label = {x + 52, cy - 16, textsize::box(118, 134), 32};
	v.plus = {x + w - 12 - 36, cy - 18, 36, 36};
	v.value = {v.plus.x - 34, cy - 18, 34, 36};
	v.minus = {v.value.x - 36, cy - 18, 36, 36};
	const float tx = v.label.right() + 8;
	v.track = {tx, cy - 4, std::max(0.0f, v.minus.x - 14 - tx), 8};
	return v;
}
} // namespace

Layout layout(float W, float H) {
	(void)H; // fits the 480 lines both shapes have
	Layout l;
	const float x = settingsrows::columnInset(W), w = W - 2 * x, mid = std::round(W / 2);
	const float nameH = textsize::box(kNameH, 60); // Large text: two lines of the no-music hint
	l.list = {x + w - kListW, kNameTop, kListW, nameH};
	l.name = {x, kNameTop, w - kListW - 8, nameH};
	l.play = {mid - kPlayW / 2, kMid - kPlayH / 2, kPlayW, kPlayH};
	l.prev = {l.play.x - kGap - kSkipW, kMid - kSkipH / 2, kSkipW, kSkipH};
	l.next = {l.play.right() + kGap, kMid - kSkipH / 2, kSkipW, kSkipH};
	l.mode = {l.next.right() + 18, kMid - kSkipH / 2, kModeW, kSkipH};
	l.modeLabel = {l.mode.right() + 6, l.mode.y, std::max(0.0f, x + w - l.mode.right() - 6), kSkipH};
	l.music = volumeRects(x, kMusicTop, w);
	l.sfx = volumeRects(x, kSfxTop, w);
	return l;
}

Rect sliderHit(const VolumeRects& v) { return {v.track.x - 8, v.card.y + 8, v.track.w + 16, v.card.h - 16}; }

float thumbCentre(const Rect& track, int value) {
	return track.x + kThumbW / 2 + (track.w - kThumbW) * (float)musiclib::clampStep(value) / (float)musiclib::kVolumeSteps;
}

int sliderValueAt(const Rect& track, float px) {
	if (track.w <= kThumbW) return 0;
	const float f = (px - track.x - kThumbW / 2) / (track.w - kThumbW);
	return musiclib::clampStep((int)std::lround(f * (float)musiclib::kVolumeSteps));
}

bool enabled(Ctl c, bool hasMusic, int playable) {
	switch (c) {
	case Ctl::None: return false;
	case Ctl::Sfx:
	case Ctl::Back: return true;
	case Ctl::Prev:
	case Ctl::Next: return hasMusic && playable > 1;
	default: return hasMusic;
	}
}

Ctl neighbor(Ctl c, uint32_t dir) {
	struct Row { Ctl left, right, up, down; };
	auto row = [c]() -> Row {
		switch (c) {
		case Ctl::Name: return {Ctl::None, Ctl::List, Ctl::None, Ctl::Play};
		case Ctl::List: return {Ctl::Name, Ctl::None, Ctl::None, Ctl::Mode};
		case Ctl::Prev: return {Ctl::None, Ctl::Play, Ctl::Name, Ctl::Music};
		case Ctl::Play: return {Ctl::Prev, Ctl::Next, Ctl::Name, Ctl::Music};
		case Ctl::Next: return {Ctl::Play, Ctl::Mode, Ctl::Name, Ctl::Music};
		case Ctl::Mode: return {Ctl::Next, Ctl::None, Ctl::List, Ctl::Music};
		case Ctl::Music: return {Ctl::None, Ctl::None, Ctl::Play, Ctl::Sfx};
		case Ctl::Sfx: return {Ctl::None, Ctl::None, Ctl::Music, Ctl::Back};
		case Ctl::Back: return {Ctl::None, Ctl::None, Ctl::Sfx, Ctl::None};
		case Ctl::None: break;
		}
		return {Ctl::None, Ctl::None, Ctl::None, Ctl::None};
	}();
	if (dir & BTN_LEFT) return row.left;
	if (dir & BTN_RIGHT) return row.right;
	if (dir & BTN_UP) return row.up;
	if (dir & BTN_DOWN) return row.down;
	return Ctl::None;
}

bool press(Ctl c, const Hooks& h) {
	const bool has = h.hasMusic && h.hasMusic();
	if (!enabled(c, has, h.playable ? h.playable() : 0)) return false;
	const std::function<void()>* f = nullptr;
	switch (c) {
	case Ctl::Name:
	case Ctl::List: f = &h.openPicker; break;
	case Ctl::Prev: f = &h.previous; break;
	case Ctl::Play: f = &h.togglePlay; break;
	case Ctl::Next: f = &h.next; break;
	default: return false;
	}
	if (*f) (*f)();
	return true;
}

} // namespace player
