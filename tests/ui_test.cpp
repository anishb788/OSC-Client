// SPDX-License-Identifier: GPL-3.0-or-later
// Host test for Ui's D-pad focus hand-over (M3 Increment 13 review round 2, M2): a dialog button focused with focusForDpad() keeps the focus while a
// Wii Remote pointer rests and jitters inside the 8 px dead zone, and a real move still takes the focus over. Ui.cpp only; Gfx and Text are never used.
// M4 Increments 17 and 18: the animation curves (ui/Anim.h), the screen fade's step (ui/Transition.h), Ui's press squash and moving focus ring,
// and that with Ui::animate off (theme::anim::kAnimations = false) neither happens.
#include <cmath>

#include "Check.h"
#include "audio/Audio.h"
#include "ui/Anim.h"
#include "ui/DetailFocus.h"
#include "ui/DetailLayout.h"
#include "ui/ScrollPane.h"
#include "ui/Transition.h"
#include "ui/Ui.h"

namespace {
int g_sounds = 0; // every sound Ui played (testBDrag)
} // namespace

namespace audio {
void play(Sfx) { g_sounds++; }
} // namespace audio

namespace {
alignas(16) char g_gfxMem[64], g_textMem[64]; // Ui stores the references and never touches them here

struct Fixture {
	Ui ui{*reinterpret_cast<Gfx*>(g_gfxMem), *reinterpret_cast<Text*>(g_textMem)};
	const Id screenItem = makeId("screen:item"), button = makeId("dialog:button");
	const Rect screenR{10, 10, 100, 40}, buttonR{400, 300, 120, 40};

	Input base(float px, float py, bool moved) {
		Input in;
		in.pointerValid = true;
		in.px = px;
		in.py = py;
		in.pointerMoved = moved;
		return in;
	}
	// One frame with a dialog open (modal depth 1): the dialog's button asks for D-pad focus, as App's dialog drawing does.
	void dialogFrame(const Input& in) {
		ui.setModalDepth(1);
		ui.beginFrame(in, 1.0f / 60);
		ui.item(screenItem, screenR); // the screen underneath is registered on layer 0 and blocked
		ui.pushLayer();
		ui.item(button, buttonR);
		ui.focusForDpad(button);
		ui.popLayer();
	}
	// The A press that opened the dialog was a D-pad / button press: usePointer is false while the pointer rests on the screen.
	void openDialogByDpad(float px, float py) {
		ui.setModalDepth(0);
		Input in = base(px, py, false);
		in.repeat = BTN_DOWN;
		ui.beginFrame(in, 1.0f / 60);
		ui.item(screenItem, screenR);
	}
};

void testJitterKeepsDpadFocus() {
	Fixture f;
	f.openDialogByDpad(250, 150);
	CHECK(!f.ui.pointerMode());
	f.dialogFrame(f.base(250, 150, false));
	f.dialogFrame(f.base(250, 150, false));
	CHECK(f.ui.focused(f.button));
	// A pointer that rests but jitters by up to 2 px every frame (pointerMoved set each time) never takes the focus away.
	bool kept = true;
	for (int i = 0; i < 300; i++) {
		const float jx = (i % 4 < 2 ? 2.0f : -2.0f), jy = (i % 3 == 0 ? -2.0f : 2.0f);
		f.dialogFrame(f.base(250 + jx, 150 + jy, true));
		kept = kept && f.ui.focused(f.button) && !f.ui.pointerMode();
	}
	CHECK(kept);
	// A real move (more than 8 px from where the pointer was when the button took the focus) takes over: the pointer is not on the button.
	f.dialogFrame(f.base(262, 150, true));
	CHECK(!f.ui.focused(f.button) && f.ui.pointerMode());
}

void testMoveJustPastDeadZone() {
	Fixture f;
	f.openDialogByDpad(250, 150);
	f.dialogFrame(f.base(250, 150, false));
	f.dialogFrame(f.base(257, 150, true)); // 7 px: still inside
	CHECK(f.ui.focused(f.button));
	f.dialogFrame(f.base(259, 150, true)); // 9 px: out
	CHECK(!f.ui.focused(f.button) && f.ui.pointerMode());
}

void testNoPointerStillAnchorsFar() {
	Fixture f;
	f.openDialogByDpad(250, 150);
	Input in; // no pointer on the screen
	f.dialogFrame(in);
	f.dialogFrame(in);
	CHECK(f.ui.focused(f.button));
	f.dialogFrame(f.base(250, 150, true)); // the pointer appears: its first movement takes the focus (as before)
	CHECK(!f.ui.focused(f.button) && f.ui.pointerMode());
}
// ---- M4 Increments 17 and 18 ------------------------------------------------------------------------------------------

bool rest(const DrawMod& m) { return m.dx == 0 && m.dy == 0 && m.alpha == 1; }

void testEntranceCurve() {
	namespace t = theme::anim;
	for (int i = 0; i < 6; i++) {
		const float start = t::kEntranceStaggerSec * i;
		const DrawMod first = anim::entrance(start, i);
		CHECK(first.alpha == 0 && first.dy == t::kEntranceRise && first.dx == 0);
		CHECK(rest(anim::entrance(start + t::kEntranceSec + 0.001f, i))); // exactly at rest, not nearly
		float alpha = 0, dy = t::kEntranceRise;
		bool monotone = true;
		for (int k = 0; k <= 20; k++) { // no overshoot: only towards the resting place
			const DrawMod m = anim::entrance(start + t::kEntranceSec * k / 20.0f, i);
			monotone = monotone && m.alpha >= alpha && m.dy <= dy && m.dy >= 0 && m.alpha <= 1;
			alpha = m.alpha;
			dy = m.dy;
		}
		CHECK(monotone);
	}
	CHECK(rest(anim::entrance(1e9f, 0))); // "long ago" (a page turned during the entrance)
	// Every row of the longest page is in place within 300 ms.
	CHECK(t::kEntranceStaggerSec * 5 + t::kEntranceSec <= 0.3f);
}

void testPageSlideCurve() {
	namespace t = theme::anim;
	for (int dir : {1, -1}) {
		const anim::PageSlide a = anim::pageSlide(0.0f, dir);
		CHECK(!a.done && a.out.dx == 0 && a.out.alpha == 1 && a.in.alpha == 0 && a.in.dx == dir * t::kSlideTravel);
		bool sane = true;
		for (int k = 1; k < 20; k++) {
			const anim::PageSlide s = anim::pageSlide(t::kSlideSec * k / 20.0f, dir);
			sane = sane && !s.done && s.out.dx * dir <= 0 && s.in.dx * dir >= 0 && s.out.dy == 0 && s.in.dy == 0;
			sane = sane && !(s.out.alpha > 0.5f && s.in.alpha > 0.5f); // two rows of text are never both strong
		}
		CHECK(sane);
		const anim::PageSlide z = anim::pageSlide(t::kSlideSec, dir);
		CHECK(z.done && rest(z.in));
	}
	CHECK(anim::pageSlide(0.0f, 0).done);
}

void testSquashCurve() {
	CHECK(anim::squash(0) == 1);
	CHECK(anim::squash(theme::anim::kPressSec / 2) > 0 && anim::squash(theme::anim::kPressSec / 2) < 0.5f);
	CHECK(anim::squash(theme::anim::kPressSec) == 0 && anim::squash(10) == 0 && anim::squash(-1) == 0);
}

// The fade's step does what App::run did before it: +-7 a second, swap at white.
void testScreenFade() {
	float level = 0, old = 0;
	int dir = 1, oldDir = 1, swaps = 0, frames = 0;
	bool same = true;
	while (dir != 0 && frames < 100) {
		if (transition::step(level, dir, Transition::Fade, 1.0f / 60)) {
			swaps++;
			CHECK(level == 1 && dir == 1); // push / pop are still refused while the caller swaps
			transition::swapped(dir, Transition::Fade);
		}
		old += oldDir * (1.0f / 60) * 7.0f;
		if (oldDir == 1 && old >= 1) { old = 1; oldDir = -1; }
		else if (oldDir == -1 && old <= 0) { old = 0; oldDir = 0; }
		same = same && level == old && dir == oldDir;
		frames++;
	}
	CHECK(same && swaps == 1 && level == 0 && dir == 0);
	level = 0;
	dir = 1;
	CHECK(transition::step(level, dir, Transition::Cut, 1.0f / 60));
	transition::swapped(dir, Transition::Cut);
	CHECK(dir == 0 && level == 0); // the new screen is there, no white
	CHECK(!transition::step(level, dir, Transition::Fade, 1.0f / 60));
}

// Three items in a column, driven by the D-pad and the pointer.
struct Column {
	Ui ui{*reinterpret_cast<Gfx*>(g_gfxMem), *reinterpret_cast<Text*>(g_textMem)};
	const Id id[3] = {makeId("c0"), makeId("c1"), makeId("c2")};
	const Rect r[3] = {{40, 40, 300, 40}, {40, 140, 300, 40}, {60, 240, 100, 40}};
	Rect card[3] = {r[0], r[1], r[2]};       // what is drawn for each (noteRing)
	std::optional<Rect> band[3];            // the scrolled list's clip, when in one
	bool dialog = false;                    // a dialog is drawn during this frame (App opens it while the screen draws)
	int activated = -1;

	explicit Column(bool animate) { ui.animate = animate; }
	void frame(Input in = {}) {
		ui.beginFrame(in, 1.0f / 60);
		activated = -1;
		for (int i = 0; i < 3; i++) {
			if (ui.item(id[i], r[i])) activated = i;
			ui.noteRing(id[i], card[i], i == 2 ? 20.0f : 12.0f, band[i]);
		}
		ui.setDefaultFocus(id[0]);
		if (dialog) {
			ui.pushLayer();
			ui.popLayer();
		}
	}
	void press(uint32_t b) {
		Input in;
		in.pressed = in.repeat = b;
		frame(in);
	}
};

void testRingMoves() {
	Column c(true);
	Ui::Ring ring;
	c.frame();
	c.press(BTN_DOWN); // the D-pad appears: the default is focused, nothing travels
	CHECK(c.ui.focused(c.id[0]) && !c.ui.movingRing(ring));
	for (int i = 0; i < 60; i++) c.frame();
	CHECK(c.ui.hover(c.id[0]) > 0.99f);
	c.press(BTN_DOWN);
	CHECK(c.ui.focused(c.id[1]) && c.ui.movingRing(ring));
	CHECK(ring.r.y > c.r[0].y && ring.r.y < c.r[1].y && ring.alpha > 0.9f); // on its way
	const float early = c.ui.hover(c.id[1]);
	float y = ring.r.y;
	bool forward = true;
	int frames = 1;
	for (; frames < 60; frames++) {
		c.frame();
		if (!c.ui.movingRing(ring)) break;
		forward = forward && ring.r.y >= y && ring.r.y <= c.r[1].y;
		y = ring.r.y;
	}
	CHECK(forward);
	CHECK(frames >= 6 && frames <= 10); // about 140 ms
	CHECK(early < 0.25f);               // the destination's own ring grows with the travelling one (about 0.55 by itself after a frame)
	// Arrived: hover() is exactly what it is without the ring.
	Column off(false);
	off.frame();
	off.press(BTN_DOWN);
	for (int i = 0; i < 60; i++) off.frame();
	off.press(BTN_DOWN);
	CHECK(!off.ui.movingRing(ring));
	for (int i = 0; i < frames; i++) off.frame();
	CHECK(c.ui.hover(c.id[1]) == off.ui.hover(c.id[1]));
	// The shape goes to the destination's too.
	c.press(BTN_DOWN);
	for (int i = 0; i < 6; i++) c.frame();
	CHECK(c.ui.movingRing(ring) && ring.radius > 12 && ring.radius <= 20 && ring.r.w < c.r[1].w);
}

void testRingStops() {
	Column c(true);
	Ui::Ring ring;
	c.frame();
	c.press(BTN_DOWN);
	c.press(BTN_DOWN);
	CHECK(c.ui.movingRing(ring));
	Input p; // the pointer takes over mid-way
	p.pointerValid = p.pointerMoved = true;
	p.px = 500;
	p.py = 400;
	c.frame(p);
	CHECK(!c.ui.movingRing(ring));
	p.px = 100;
	p.py = 260; // hovering with the pointer never starts one
	c.frame(p);
	CHECK(c.ui.focused(c.id[2]) && !c.ui.movingRing(ring));
	c.press(BTN_UP);
	CHECK(c.ui.movingRing(ring));
	c.ui.resetFocusMemory(); // a screen change
	CHECK(!c.ui.movingRing(ring));
}

// A press while the ring is still travelling goes to the item that has the focus, not to where the ring is.
void testConfirmDuringRingMove() {
	Column c(true);
	c.frame();
	c.press(BTN_DOWN);
	c.press(BTN_DOWN);
	c.press(BTN_CONFIRM);
	CHECK(c.activated == 1);
}

// The ring goes around what is drawn, not around the D-pad's rect: a card whose item reaches the screen's bottom (Help, Licenses), a
// row whose item stops short of its pill (My apps).
void testRingShape() {
	Column c(true);
	c.card[1] = {30, 130, 360, 60};
	Ui::Ring ring;
	c.frame();
	c.press(BTN_DOWN);
	c.press(BTN_DOWN);
	float w = 0, h = 0;
	for (int i = 0; i < 20 && c.ui.movingRing(ring); i++) {
		CHECK(ring.r.y <= c.card[1].y && ring.r.w <= c.card[1].w);
		w = ring.r.w;
		h = ring.r.h;
		c.frame();
	}
	CHECK(w > c.r[1].w + 40 && h > c.r[1].h + 10); // it ended on the card
	// And leaves from the card.
	c.press(BTN_DOWN);
	CHECK(c.ui.movingRing(ring) && ring.r.w > 260); // one frame from the 360 wide card; from the 300 wide item it would be under 240
}

// Between rows of a scrolled list the ring is cut at the band; from a button outside it, it is not.
void testRingClip() {
	Column c(true);
	const Rect view{0, 30, 640, 130}; // the second row hangs below it
	c.band[0] = c.band[1] = view;
	Ui::Ring ring;
	c.frame();
	c.press(BTN_DOWN);
	c.press(BTN_DOWN);
	CHECK(c.ui.movingRing(ring) && ring.clip && ring.clip->y == view.y && ring.clip->h == view.h);
	c.press(BTN_DOWN); // to the third item, which is in no band
	CHECK(c.ui.movingRing(ring) && !ring.clip);
	c.press(BTN_UP); // and back into the band from outside it
	CHECK(c.ui.movingRing(ring) && !ring.clip);
}

// A dialog that opens while the ring travels: not over it, neither in the frame it opens nor later.
void testRingUnderDialog() {
	Column c(true);
	Ui::Ring ring;
	c.frame();
	c.press(BTN_DOWN);
	c.press(BTN_DOWN);
	CHECK(c.ui.movingRing(ring));
	c.dialog = true;
	c.frame();
	CHECK(!c.ui.movingRing(ring));
	c.ui.setModalDepth(1);
	c.frame();
	CHECK(!c.ui.movingRing(ring));
}

// A direction held on a list: the first page turn slides, the repeats that arrive while a slide would still run cut.
void testHeldPageTurns() {
	double last = -1e9, now = 10;
	const auto turn = [&](double wait) {
		now += wait;
		const int dir = anim::turnDir((float)(now - last), 1);
		last = now;
		return dir;
	};
	CHECK(turn(0) == 1);
	CHECK(turn(0.4) == 1); // the first repeat: the slide before it is over
	bool cut = true;
	for (int i = 0; i < 6; i++) cut = cut && turn(0.085) == 0; // every one, not every other one
	CHECK(cut);
	CHECK(turn(theme::anim::kSlideSec + 0.01) == 1);
	CHECK(anim::turnDir(0.05f, -1) == 0 && anim::pageSlide(0.0f, 0).done);
}

void testSquash() {
	Column c(true), off(false);
	for (Column* k : {&c, &off}) {
		k->frame();
		k->press(BTN_DOWN);
		CHECK(k->ui.squash(k->id[0]) == 0);
		k->press(BTN_CONFIRM);
		CHECK(k->activated == 0); // the same with and without animations
	}
	CHECK(c.ui.squash(c.id[0]) == 1 && c.ui.squash(c.id[1]) == 0 && off.ui.squash(off.id[0]) == 0);
	for (int i = 0; i < 9; i++) c.frame(); // 150 ms
	CHECK(c.ui.squash(c.id[0]) == 0);
	c.press(BTN_CONFIRM);
	c.ui.clearPress();
	CHECK(c.ui.squash(c.id[0]) == 0);
}
// M5 H5a: a grab (the scroll bar's thumb) keeps the focus while A is down, wherever the pointer goes, and ends on release, when the item is gone,
// when input is off and when a dialog opens.
void testGrab() {
	Fixture f;
	const Id bar = makeId("t:bar"), other = makeId("t:other");
	const Rect barR{600, 100, 28, 300}, otherR{100, 100, 100, 40};
	bool drawBarItem = true, clicked = false;
	auto frame = [&](const Input& in) {
		f.ui.beginFrame(in, 1.0f / 60);
		clicked = f.ui.item(other, otherR);
		if (drawBarItem) {
			f.ui.pointerOnlyNext();
			if (f.ui.item(bar, barR)) f.ui.grab(bar);
		}
	};
	auto press = [&] {
		frame(f.base(610, 150, true));
		Input in = f.base(610, 150, false);
		in.pressed = in.held = BTN_CONFIRM;
		frame(in);
		CHECK(f.ui.grabbed(bar) && f.ui.focused(bar) && !f.ui.grabbed(other));
	};
	auto held = [&](float x, float y) {
		Input in = f.base(x, y, true);
		in.held = BTN_CONFIRM;
		return in;
	};
	press();
	frame(held(150, 120)); // over the other item
	CHECK(f.ui.grabbed(bar) && f.ui.focused(bar) && !clicked);
	Input dpad = held(150, 120);
	dpad.pressed = dpad.repeat = BTN_DOWN;
	frame(dpad);
	CHECK(f.ui.focused(bar) && f.ui.pointerMode() && f.ui.unhandledNav() == 0);
	Input off = held(150, 120); // the pointer leaves the screen
	off.pointerValid = off.pointerMoved = false;
	frame(off);
	CHECK(f.ui.grabbed(bar) && f.ui.focused(bar));
	frame(f.base(150, 120, false)); // released, the pointer not moving: what is under it takes the focus at once
	CHECK(!f.ui.grabbed(bar) && f.ui.focused(other));
	Input click = f.base(150, 120, false);
	click.pressed = click.held = BTN_CONFIRM;
	frame(click);
	CHECK(clicked);

	press();
	drawBarItem = false;
	frame(held(610, 150)); // drawn last frame: still held
	frame(held(610, 150));
	CHECK(!f.ui.grabbed(bar));
	drawBarItem = true;

	press();
	f.ui.inputEnabled = false;
	frame(held(610, 150));
	CHECK(!f.ui.grabbed(bar));
	f.ui.inputEnabled = true;

	press();
	f.ui.setModalDepth(1);
	frame(held(610, 150));
	CHECK(!f.ui.grabbed(bar));
	f.ui.setModalDepth(0);
}

// M5 H5c: B scroll. A card that scrolls, a button on it and one beside it.
struct DragFixture {
	Fixture f;
	const Id area = makeId("b:area"), row = makeId("b:row"), pill = makeId("b:pill"), bar = makeId("b:bar");
	const Rect areaR{200, 100, 300, 300}, rowR{220, 200, 260, 60}, pillR{20, 100, 120, 40};
	scrollpane::State scroll;
	float contentH = 900, x = 300, y = 300;
	bool back = false, clicked = false, drawArea = true, update = false; // update: also run State::update (+ / -, the wheel)
	int wheel = 0;
	float dt = 1.0f / 60;
	void frame(uint32_t pressed, uint32_t held, bool valid = true) {
		Input in = f.base(x, y, valid);
		in.pointerValid = valid;
		in.pointerMoved = valid;
		in.pressed = in.repeat = pressed;
		in.held = held;
		in.wheel = wheel;
		f.ui.beginFrame(in, dt);
		clicked = f.ui.item(pill, pillR);
		if (drawArea) scroll.barInput(f.ui, bar, areaR, areaR.h, contentH, 100);
		if (update) scroll.update(f.ui, contentH - areaR.h, areaR.h, 20);
		clicked = f.ui.item(row, rowR) || clicked;
		back = f.ui.pressed(BTN_BACK);
	}
	void at(float px, float py) { x = px; y = py; }
	void hover() { frame(0, 0); frame(0, 0); }
	void press() { frame(BTN_BACK, BTN_BACK); }
	void hold() { frame(0, BTN_BACK); }
	void release() { frame(0, 0); }
};

// The pointer is drawn at (x, y).
bool cursorAt(const DragFixture& d, float x, float y) {
	const auto at = d.f.ui.cursorPos();
	return at && at->first == x && at->second == y;
}

// The middle of the scroll bar of the fixture's card.
float areaRight(const DragFixture& d) { return d.areaR.right() - scrollpane::kBarFromRight; }

// M5 H7a: the arrow of a B scroll. None near the press point; it starts clear of the B button, points at the pointer, and grows up to a cap.
void testScrollArrow() {
	using ui::scrollArrow;
	CHECK(!scrollArrow(0, 0) && !scrollArrow(0, ui::kAutoScrollDeadZone) && !scrollArrow(-ui::kAutoScrollDeadZone, 0) && !scrollArrow(8, 8));
	CHECK(scrollArrow(0, ui::kAutoScrollDeadZone + 1) && scrollArrow(9, 9));
	const auto len = [](const ui::ArrowLine& a) { return std::hypot(a.tipX - a.tailX, a.tipY - a.tailY); };
	const float dirs[][2] = {{0, 1}, {0, -1}, {1, 0}, {-1, 0}, {0.8f, 0.6f}, {-0.6f, -0.8f}, {0.6f, -0.8f}};
	for (const auto& d : dirs) {
		float before = 0;
		for (float dist : {13.0f, 40.0f, 100.0f, ui::kArrowFullAt, 600.0f}) {
			const auto a = scrollArrow(d[0] * dist, d[1] * dist);
			CHECK(a.has_value());
			if (!a) continue;
			// Tail to tip runs the pointer's way, along the line from the button's centre.
			const float vx = a->tipX - a->tailX, vy = a->tipY - a->tailY;
			CHECK(std::fabs(vx * d[1] - vy * d[0]) < 0.01f && vx * d[0] + vy * d[1] > 0);
			CHECK(std::fabs((a->tailX - ui::kArrowBoxX) * d[1] - a->tailY * d[0]) < 0.01f);
			// The tail is outside the button's box.
			CHECK(std::fabs(a->tailX - ui::kArrowBoxX) > ui::kArrowBoxHalfW + 1 || std::fabs(a->tailY) > ui::kArrowBoxHalfH + 1);
			CHECK(len(*a) >= ui::kArrowMinLen - 0.01f && len(*a) <= ui::kArrowMaxLen + 0.01f);
			if (dist < 600) CHECK(len(*a) > before);
			else CHECK(std::fabs(len(*a) - ui::kArrowMaxLen) < 0.01f && std::fabs(before - ui::kArrowMaxLen) < 0.01f);
			before = len(*a);
		}
	}
	// The offset it is fed: only during a gesture with the pointer on the screen.
	DragFixture d;
	d.at(300, 250);
	d.hover();
	CHECK(!d.f.ui.dragOffset());
	d.press();
	d.at(340, 253);
	d.hold();
	CHECK(!d.f.ui.dragOffset()); // held, not yet a gesture
	d.at(360, 290);
	d.hold();
	CHECK(d.f.ui.dragOffset() && d.f.ui.dragOffset()->first == 60 && d.f.ui.dragOffset()->second == 40);
	d.frame(0, BTN_BACK, false);
	CHECK(d.f.ui.dragging() && !d.f.ui.dragOffset());
	d.hold();
	d.release();
	CHECK(!d.f.ui.dragOffset());
}

void testBDrag() {
	// A plain press: held back while B is down, delivered once on release.
	{
		DragFixture d;
		d.hover();
		d.press();
		CHECK(!d.back && !d.f.ui.dragging());
		d.at(300, 300 - ui::kAutoScrollDeadZone); // at the threshold, not past it
		d.hold();
		CHECK(!d.back && !d.f.ui.dragging() && d.scroll.shown == 0);
		d.release();
		CHECK(d.back);
		d.release();
		CHECK(!d.back);
	}
	// Only height counts: a sideways slip or a small vertical one is still Back; past the dead zone it is a gesture.
	{
		const struct { float dx, dy; bool gesture; } cases[] = {{50, 0, false}, {-50, 0, false}, {50, 10, false}, {0, 10, false}, {0, -10, false},
		                                                       {0, 13, true}, {0, -13, true}};
		for (const auto& c : cases) {
			DragFixture d;
			d.hover();
			d.press();
			d.at(300 + c.dx, 300 + c.dy);
			d.hold();
			CHECK(d.f.ui.dragging() == c.gesture);
			CHECK(cursorAt(d, c.gesture ? 300 : 300 + c.dx, c.gesture ? 300 : 300 + c.dy));
			d.release();
			CHECK(d.back == !c.gesture);
		}
	}
	// The speed curve: nothing in the dead zone, then growing with the offset up to the cap, the same both ways.
	{
		using ui::autoScrollSpeed;
		CHECK(autoScrollSpeed(0) == 0 && autoScrollSpeed(ui::kAutoScrollDeadZone) == 0 && autoScrollSpeed(-ui::kAutoScrollDeadZone) == 0);
		CHECK(autoScrollSpeed(ui::kAutoScrollDeadZone + 1) == ui::kAutoScrollGain);
		CHECK(autoScrollSpeed(100) > autoScrollSpeed(50) && autoScrollSpeed(-100) == -autoScrollSpeed(100));
		CHECK(autoScrollSpeed(10000) == ui::kAutoScrollMax && autoScrollSpeed(-10000) == -ui::kAutoScrollMax);
	}
	// A gesture: below the press point scrolls toward the end and keeps going while the pointer rests; nothing is focused or sounds, and the
	// release is not Back.
	{
		DragFixture d;
		d.contentH = 30000;
		const auto step = [](float dy) { return ui::autoScrollSpeed(dy) / 60; };
		const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
		d.at(300, 250);
		d.hover();
		g_sounds = 0;
		d.press();
		d.at(300, 250 + ui::kAutoScrollDeadZone); // at the edge of the dead zone: no gesture yet
		d.hold();
		CHECK(!d.f.ui.dragging() && d.scroll.shown == 0);
		d.at(300, 310);
		d.hold();
		CHECK(near(d.scroll.shown, step(60)) && d.scroll.target == d.scroll.shown);
		for (int i = 0; i < 9; i++) d.hold(); // the pointer rests
		CHECK(near(d.scroll.shown, 10 * step(60)));
		d.frame(BTN_CONFIRM, BTN_BACK | BTN_CONFIRM); // A during the gesture does nothing
		CHECK(!d.clicked && !d.f.ui.grabbed(d.bar) && d.f.ui.dragging() && !d.f.ui.focused(d.row));
		d.frame(BTN_DOWN, BTN_BACK); // the D-pad does nothing
		CHECK(d.f.ui.pointerMode() && d.f.ui.unhandledNav() == 0);
		float at = d.scroll.shown;
		d.at(60, 400); // off the area, over nothing: still going, at the offset's speed
		d.hold();
		CHECK(near(d.scroll.shown - at, step(150)) && !d.f.ui.focused(d.pill));
		at = d.scroll.shown;
		d.frame(0, BTN_BACK, false); // the pointer leaves the screen: it pauses
		d.frame(0, BTN_BACK, false);
		CHECK(d.f.ui.dragging() && d.scroll.shown == at);
		d.at(300, 310); // and goes on from the same anchor
		d.hold();
		CHECK(near(d.scroll.shown - at, step(60)));
		at = d.scroll.shown;
		d.at(300, 190); // above the press point: toward the top
		d.hold();
		CHECK(near(d.scroll.shown - at, -step(60)));
		at = d.scroll.shown;
		d.at(500, 250); // sideways only: no scroll
		d.hold();
		CHECK(d.scroll.shown == at);
		d.release();
		CHECK(!d.back && !d.f.ui.dragging() && d.scroll.shown == at);
		d.release();
		CHECK(!d.back && d.scroll.shown == at && g_sounds == 0);
	}
	// The pointer is drawn where it is until the gesture starts, at the press point during it, and where it is again after the release.
	{
		DragFixture d;
		d.at(300, 250);
		d.hover();
		d.press();
		d.at(340, 253); // inside the dead zone, however far sideways
		d.hold();
		CHECK(!d.f.ui.dragging() && cursorAt(d, 340, 253));
		d.at(320, 330);
		d.hold();
		CHECK(cursorAt(d, 300, 250));
		d.at(20, 40);
		d.hold();
		CHECK(cursorAt(d, 300, 250));
		d.frame(0, BTN_BACK, false); // off the screen: still drawn
		CHECK(cursorAt(d, 300, 250));
		d.at(400, 120);
		d.release();
		CHECK(cursorAt(d, 400, 120));
		d.frame(0, 0, false);
		CHECK(!d.f.ui.cursorPos());
	}
	// Both ends clamp, and the focus after the release is what is under the pointer, silently.
	{
		DragFixture d;
		d.at(300, 230);
		d.hover();
		d.press();
		d.at(300, 30);
		d.hold();
		CHECK(d.scroll.shown == 0);
		d.at(300, 2000);
		for (int i = 0; i < 120; i++) d.hold();
		CHECK(d.scroll.shown == 600);
		g_sounds = 0;
		d.at(300, 230);
		d.release();
		d.release();
		CHECK(d.f.ui.focused(d.row) && g_sounds == 0);
	}
	// Returning to the press point after a gesture is still a gesture.
	{
		DragFixture d;
		d.hover();
		d.press();
		d.at(300, 330);
		d.hold();
		CHECK(d.f.ui.dragging());
		d.at(300, 300);
		d.release();
		CHECK(!d.back);
	}
	// Outside the area, with no pointer, or with nothing to scroll: B is Back on the press.
	{
		DragFixture d;
		d.at(60, 120);
		d.hover();
		d.press();
		CHECK(d.back);
		d.at(300, 300); // moving into the area with B held starts no drag
		d.hold();
		d.at(300, 200);
		d.hold();
		CHECK(!d.f.ui.dragging() && d.scroll.shown == 0);
		d.release();
		CHECK(!d.back);
		d.frame(BTN_BACK, BTN_BACK, false);
		CHECK(d.back);
		d.release();
		d.contentH = 200; // fits the card: no area
		d.hover();
		d.press();
		CHECK(d.back);
	}
	// A press and release within one frame.
	{
		DragFixture d;
		d.hover();
		d.frame(BTN_BACK, 0);
		CHECK(d.back);
	}
	// A before the drag starts takes over, and the B release is then nothing; while A holds the thumb, B is as ever.
	{
		DragFixture d;
		d.at(300, 230); // on the row
		d.hover();
		d.press();
		d.frame(BTN_CONFIRM, BTN_BACK | BTN_CONFIRM);
		CHECK(d.clicked);
		d.release();
		CHECK(!d.back);
		d.at(areaRight(d), 130);
		d.hover();
		d.frame(BTN_CONFIRM, BTN_CONFIRM);
		CHECK(d.f.ui.grabbed(d.bar));
		d.frame(BTN_BACK, BTN_BACK | BTN_CONFIRM);
		CHECK(d.back && d.f.ui.grabbed(d.bar) && !d.f.ui.dragging());
	}
	// A dialog, input going off or the area no longer being drawn drops the press: no Back on release.
	for (int why = 0; why < 4; why++) {
		DragFixture d;
		d.hover();
		d.press();
		if (why == 0) d.f.ui.setModalDepth(1);
		if (why == 1) d.f.ui.inputEnabled = false;
		if (why == 2) d.drawArea = false;
		if (why == 3) d.f.ui.resetFocusMemory();
		d.hold();
		d.hold();
		d.release();
		CHECK(!d.back && !d.f.ui.dragging());
	}
	// The same once a gesture is on, as App does each: a dialog, a fade (input off), another screen. The gesture ends, the pointer is drawn where it
	// is, the content stays put, and the B release is nothing.
	for (int why = 0; why < 3; why++) {
		DragFixture d;
		d.contentH = 30000;
		d.hover();
		d.press();
		d.at(300, 360);
		d.hold();
		CHECK(d.f.ui.dragging() && d.scroll.shown > 0 && cursorAt(d, 300, 300));
		const float at = d.scroll.shown;
		if (why == 0) { d.f.ui.clearFocus(); d.f.ui.setModalDepth(1); }
		if (why == 1) d.f.ui.inputEnabled = false;
		if (why == 2) d.f.ui.resetFocusMemory();
		d.at(320, 380);
		d.hold();
		CHECK(!d.f.ui.dragging() && cursorAt(d, 320, 380) && d.scroll.shown == at);
		d.f.ui.setModalDepth(0); // and it does not come back with B still held
		d.f.ui.inputEnabled = true;
		d.hold();
		d.hold();
		CHECK(!d.f.ui.dragging() && cursorAt(d, 320, 380) && d.scroll.shown == at);
		g_sounds = 0;
		d.release();
		CHECK(!d.back && !d.clicked && !d.f.ui.dragging() && d.scroll.shown == at && g_sounds == 0);
	}
	// The distance follows the time held, not the frame rate: one second at 60 fps, at 30 fps, and at 60 fps with a 0.1 s hitch.
	{
		const auto run = [](float dt, int frames, int hitchAt) {
			DragFixture d;
			d.contentH = 30000;
			d.hover();
			d.press();
			d.at(300, 360);
			for (int i = 0; i < frames; i++) {
				d.dt = i == hitchAt ? 0.1f : dt;
				d.hold();
			}
			return d.scroll.shown;
		};
		const float want = ui::autoScrollSpeed(60);
		CHECK(std::fabs(run(1.0f / 60, 60, -1) - want) < 0.1f);
		CHECK(std::fabs(run(1.0f / 30, 30, -1) - want) < 0.1f);
		CHECK(std::fabs(run(1.0f / 60, 55, 30) - want) < 0.1f); // 54 frames of 1/60 and one of 0.1
	}
	// A and B in the same frame: both are what they are everywhere else, on the thumb and on a row.
	{
		DragFixture d;
		d.at(areaRight(d), 130);
		d.hover();
		d.frame(BTN_CONFIRM | BTN_BACK, BTN_CONFIRM | BTN_BACK);
		CHECK(d.back && d.f.ui.grabbed(d.bar) && !d.f.ui.dragging());
		d.release();
		CHECK(!d.back);
		d.at(300, 230);
		d.hover();
		d.frame(BTN_CONFIRM | BTN_BACK, BTN_CONFIRM | BTN_BACK);
		CHECK(d.back && d.clicked);
		d.release();
		CHECK(!d.back);
	}
	// The pointer lost before the threshold, then B released: still Back.
	{
		DragFixture d;
		d.hover();
		d.press();
		d.frame(0, BTN_BACK, false);
		CHECK(!d.back && !d.f.ui.dragging());
		d.frame(0, 0, false);
		CHECK(d.back);
	}
	// + / - and the wheel do nothing during a gesture, and work again after it.
	{
		DragFixture d;
		d.update = true;
		d.hover();
		d.press();
		d.at(300, 330); // a gesture, then back into the dead zone: the content rests
		d.hold();
		d.at(300, 300);
		d.scroll.shown = d.scroll.target = 0;
		d.hold();
		CHECK(d.f.ui.dragging() && d.scroll.shown == 0);
		d.wheel = -1;
		d.frame(BTN_PLUS, BTN_BACK | BTN_PLUS);
		CHECK(d.scroll.shown == 0 && d.scroll.target == 0);
		d.frame(BTN_MINUS, BTN_BACK | BTN_MINUS);
		CHECK(d.scroll.shown == 0 && d.scroll.target == 0);
		d.wheel = 0;
		d.release();
		d.frame(BTN_PLUS, BTN_PLUS);
		CHECK(d.scroll.target > 0);
	}
	// The constant flipped: over the area B only scrolls; elsewhere it is still Back.
	{
		DragFixture d;
		CHECK(ui::kBackOnPlainB && d.f.ui.backOnPlainB);
		d.f.ui.backOnPlainB = false;
		d.hover();
		d.press();
		CHECK(!d.back);
		d.release();
		CHECK(!d.back);
		d.frame(BTN_BACK, 0); // within one frame too
		CHECK(!d.back);
		d.press();
		d.at(300, 350);
		d.hold();
		CHECK(d.scroll.shown > 0);
		d.release();
		CHECK(!d.back);
		d.at(60, 120);
		d.hover();
		d.press();
		CHECK(d.back);
	}
}

// M5 H5b: the D-pad on Detail (ui/DetailFocus.h): Right from Download and from Delete, Left back to where it came from, and Up / Down leaving the
// scrolled description only at an end and only on a fresh press.
struct DetailFixture {
	Fixture f;
	detailfocus::Description focus;
	const Id top = makeId("d:top"), dl = makeId("d:download"), del = makeId("d:delete"), panel = makeId("d:panel"), back = makeId("d:back");
	bool hasDelete = true;
	float scroll = 0, maxScroll = 100;
	uint32_t nav = 0;
	void frame(uint32_t pressed, uint32_t repeat) {
		Input in;
		in.pressed = pressed;
		in.repeat = repeat;
		f.ui.beginFrame(in, 1.0f / 60);
		f.ui.item(top, {560, 8, 40, 40});
		f.ui.item(dl, {24, 250, 200, 54});
		if (hasDelete) f.ui.item(del, {24, 340, 200, 44});
		f.ui.item(panel, {260, 260, 356, 140});
		f.ui.item(back, {24, 430, 130, 40});
		f.ui.setDefaultFocus(dl);
		nav = f.ui.unhandledNav();
		if ((nav & BTN_UP) && f.ui.focused(panel)) scroll = std::max(0.0f, scroll - 50);
		if ((nav & BTN_DOWN) && f.ui.focused(panel)) scroll = std::min(maxScroll, scroll + 50);
		focus.link(f.ui, panel, dl, hasDelete ? del : 0, scroll, maxScroll);
	}
	void press(uint32_t b) { frame(b, b); frame(0, 0); }
	void hold(uint32_t b) { frame(0, b); frame(0, 0); } // an auto-repeat
};

void testDetailFocus() {
	DetailFixture d;
	d.frame(0, 0);
	d.press(BTN_RIGHT); // the D-pad appears on Download
	CHECK(d.f.ui.focused(d.dl));
	d.press(BTN_RIGHT);
	CHECK(d.f.ui.focused(d.panel));
	d.press(BTN_LEFT);
	CHECK(d.f.ui.focused(d.dl));
	d.press(BTN_DOWN);
	CHECK(d.f.ui.focused(d.del));
	d.press(BTN_RIGHT);
	CHECK(d.f.ui.focused(d.panel));
	d.press(BTN_LEFT);
	CHECK(d.f.ui.focused(d.del));
	d.press(BTN_RIGHT);

	// Down: a press scrolls, holding it reaches the end and stays; only a new press leaves.
	d.press(BTN_DOWN);
	CHECK(d.f.ui.focused(d.panel) && d.scroll == 50);
	for (int i = 0; i < 5; i++) d.hold(BTN_DOWN);
	CHECK(d.f.ui.focused(d.panel) && d.scroll == 100);
	d.press(BTN_DOWN);
	CHECK(!d.f.ui.focused(d.panel));
	// Up, the same.
	d.f.ui.setFocus(d.panel);
	d.frame(0, 0);
	d.press(BTN_UP);
	for (int i = 0; i < 5; i++) d.hold(BTN_UP);
	CHECK(d.f.ui.focused(d.panel) && d.scroll == 0);
	d.press(BTN_UP);
	CHECK(d.f.ui.focused(d.top));

	// Without Delete, Left is Download even after the D-pad was on Delete.
	d.hasDelete = false;
	d.f.ui.setFocus(d.panel);
	d.frame(0, 0);
	d.press(BTN_LEFT);
	CHECK(d.f.ui.focused(d.dl));
}

// M5 H5b: Large text's one-line description panel (52 px, lines 26 px apart) still scrolls, and no D-pad or wheel step jumps over a line.
void testOneLinePanelScroll() {
	const float viewH = 52, lineH = 26;
	const float contentH = detaillayout::descriptionHeight(8, lineH, viewH), maxScroll = contentH - viewH;
	CHECK(maxScroll > 0);
	CHECK(scrollpane::moved(0, maxScroll, viewH, lineH, BTN_DOWN, 0, 0) == lineH);
	CHECK(scrollpane::moved(lineH * 2, maxScroll, viewH, lineH, BTN_UP, 0, 0) == lineH);
	CHECK(scrollpane::moved(0, maxScroll, viewH, lineH, 0, 0, -1) == lineH);
	CHECK(scrollpane::moved(lineH * 3, maxScroll, viewH, lineH, 0, 0, 2) == lineH);
	CHECK(scrollpane::moved(0, maxScroll, viewH, lineH, 0, BTN_PLUS, 0) == lineH);
	// A tall panel keeps two and three lines.
	CHECK(scrollpane::moved(0, 1000, 300, 20, BTN_DOWN, 0, 0) == 40 && scrollpane::moved(0, 1000, 300, 20, 0, 0, -1) == 60);
}

} // namespace

int main() {
	testEntranceCurve();
	testPageSlideCurve();
	testSquashCurve();
	testScreenFade();
	testRingMoves();
	testRingStops();
	testRingShape();
	testRingClip();
	testRingUnderDialog();
	testHeldPageTurns();
	testConfirmDuringRingMove();
	testSquash();
	testJitterKeepsDpadFocus();
	testMoveJustPastDeadZone();
	testNoPointerStillAnchorsFar();
	testGrab();
	testBDrag();
	testScrollArrow();
	testDetailFocus();
	testOneLinePanelScroll();
	return checkReport("ui_test");
}
