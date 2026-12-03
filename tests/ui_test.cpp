// SPDX-License-Identifier: GPL-3.0-or-later
// Host test for Ui's D-pad focus hand-over (M3 Increment 13 review round 2, M2): a dialog button focused with focusForDpad() keeps the focus while a
// Wii Remote pointer rests and jitters inside the 8 px dead zone, and a real move still takes the focus over. Ui.cpp only; Gfx and Text are never used.
#include <cmath>

#include "Check.h"
#include "audio/Audio.h"
#include "ui/Ui.h"

namespace audio {
void play(Sfx) {}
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
} // namespace

int main() {
	testJitterKeepsDpadFocus();
	testMoveJustPastDeadZone();
	testNoPointerStillAnchorsFar();
	return checkReport("ui_test");
}
