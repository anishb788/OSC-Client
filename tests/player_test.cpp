// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 6: the Music screen's model (ui/PlayerModel): layout, controls, which are usable, the D-pad grid and the slider's value mapping.
#include <vector>

#include "Check.h"
#include "core/Input.h"
#include "gfx/TextSize.h"
#include "ui/PlayerModel.h"

using player::Ctl;

static void testLayout() {
	for (float W : {640.0f, 854.0f}) {
		const player::Layout l = player::layout(W, 480);
		const std::vector<Rect> all{l.name, l.list, l.prev, l.play, l.next, l.mode, l.modeLabel, l.music.card, l.sfx.card};
		for (size_t i = 0; i < all.size(); i++) {
			const Rect& a = all[i];
			CHECK(a.x >= 0 && a.right() <= W && a.y >= 56 && a.bottom() <= 480 - 64); // between the bars, nothing scrolls
			for (size_t j = i + 1; j < all.size(); j++) {
				const Rect& b = all[j];
				CHECK(a.right() <= b.x || b.right() <= a.x || a.bottom() <= b.y || b.bottom() <= a.y); // no overlap
			}
		}
		CHECK(l.play.cx() == W / 2 && l.prev.right() < l.play.x && l.play.right() < l.next.x && l.next.right() < l.mode.x);
		CHECK(l.play.w >= l.prev.w && l.play.h >= l.prev.h && l.modeLabel.w >= 80);
		for (const player::VolumeRects& v : {l.music, l.sfx}) {
			CHECK(v.label.right() <= v.track.x && v.track.right() < v.minus.x && v.minus.right() <= v.value.x && v.value.right() <= v.plus.x);
			CHECK(v.plus.right() <= v.card.right() && v.track.w >= 150);
			const Rect hit = player::sliderHit(v);
			CHECK(hit.x < v.track.x && hit.right() > v.track.right() && hit.right() <= v.minus.x && hit.h >= 40 && hit.x >= v.label.right() - 1);
		}
	}
}

static void testSlider() {
	const Rect track{229, 270, 228, 8};
	for (int v = 0; v <= 10; v++) CHECK(player::sliderValueAt(track, player::thumbCentre(track, v)) == v);
	CHECK(player::thumbCentre(track, 0) == track.x + player::kThumbW / 2);
	CHECK(player::thumbCentre(track, 10) == track.right() - player::kThumbW / 2);
	CHECK(player::sliderValueAt(track, -1000) == 0 && player::sliderValueAt(track, 5000) == 10);
	const float step = (track.w - player::kThumbW) / 10;
	CHECK(player::sliderValueAt(track, player::thumbCentre(track, 3) + step * 0.4f) == 3);
	CHECK(player::sliderValueAt(track, player::thumbCentre(track, 3) + step * 0.6f) == 4);
	CHECK(player::sliderValueAt({0, 0, 4, 8}, 100) == 0); // a track too short to move in
}

static void testControls() {
	bool has = true, on = true;
	int playable = 3, toggles = 0, prevs = 0, nexts = 0, opens = 0;
	const player::Hooks h{[&] { return has; }, [&] { return playable; }, [&] { toggles++; on = !on; },
	                      [&] { prevs++; },     [&] { nexts++; },        [&] { opens++; }};
	// Play / stop is the music on / off switch.
	CHECK(player::press(Ctl::Play, h) && !on && toggles == 1);
	CHECK(player::press(Ctl::Play, h) && on && toggles == 2);
	CHECK(player::press(Ctl::Prev, h) && player::press(Ctl::Next, h) && prevs == 1 && nexts == 1);
	CHECK(player::press(Ctl::Name, h) && player::press(Ctl::List, h) && opens == 2);
	CHECK(!player::press(Ctl::Mode, h) && !player::press(Ctl::Sfx, h) && !player::press(Ctl::None, h)); // theirs go through the row models
	playable = 1;
	CHECK(!player::press(Ctl::Prev, h) && !player::press(Ctl::Next, h) && prevs == 1 && nexts == 1);
	CHECK(player::press(Ctl::Play, h) && player::press(Ctl::Name, h));
	has = false;
	playable = 0;
	for (Ctl c : {Ctl::Name, Ctl::List, Ctl::Prev, Ctl::Play, Ctl::Next, Ctl::Mode, Ctl::Music}) {
		CHECK(!player::enabled(c, has, playable));
		CHECK(!player::press(c, h));
	}
	CHECK(player::enabled(Ctl::Sfx, has, playable) && player::enabled(Ctl::Back, has, playable));
	CHECK(toggles == 3 && opens == 3);
	CHECK(!player::press(Ctl::Play, {})); // missing hooks never crash
}

static void testGrid() {
	using player::neighbor;
	CHECK(neighbor(Ctl::Play, BTN_LEFT) == Ctl::Prev && neighbor(Ctl::Play, BTN_RIGHT) == Ctl::Next);
	CHECK(neighbor(Ctl::Next, BTN_RIGHT) == Ctl::Mode && neighbor(Ctl::Mode, BTN_LEFT) == Ctl::Next && neighbor(Ctl::Prev, BTN_LEFT) == Ctl::None);
	CHECK(neighbor(Ctl::Name, BTN_RIGHT) == Ctl::List && neighbor(Ctl::Name, BTN_DOWN) == Ctl::Play && neighbor(Ctl::Play, BTN_UP) == Ctl::Name);
	CHECK(neighbor(Ctl::List, BTN_DOWN) == Ctl::Mode && neighbor(Ctl::Mode, BTN_UP) == Ctl::List);
	CHECK(neighbor(Ctl::Play, BTN_DOWN) == Ctl::Music && neighbor(Ctl::Music, BTN_DOWN) == Ctl::Sfx && neighbor(Ctl::Sfx, BTN_DOWN) == Ctl::Back);
	CHECK(neighbor(Ctl::Back, BTN_UP) == Ctl::Sfx && neighbor(Ctl::Sfx, BTN_UP) == Ctl::Music && neighbor(Ctl::Music, BTN_UP) == Ctl::Play);
	// Left / right on a volume row lead nowhere: they change the value.
	for (Ctl c : {Ctl::Music, Ctl::Sfx}) CHECK(neighbor(c, BTN_LEFT) == Ctl::None && neighbor(c, BTN_RIGHT) == Ctl::None);
	// Every control can be reached from play / stop.
	std::vector<Ctl> seen{Ctl::Play};
	for (size_t i = 0; i < seen.size(); i++)
		for (uint32_t d : {(uint32_t)BTN_LEFT, (uint32_t)BTN_RIGHT, (uint32_t)BTN_UP, (uint32_t)BTN_DOWN}) {
			const Ctl to = neighbor(seen[i], d);
			bool known = to == Ctl::None;
			for (Ctl c : seen) known = known || c == to;
			if (!known) seen.push_back(to);
		}
	CHECK(seen.size() == 9);
}

int main() {
	// M4 Increment 9: the layout rules hold with Large text too (a wider column at 4:3, a taller name box, wider volume labels).
	textsize::setScale(textsize::kLargeScale);
	testLayout();
	testSlider();
	textsize::setScale(1.0f);
	testLayout();
	testSlider();
	testControls();
	testGrid();
	return checkReport("player_test");
}
