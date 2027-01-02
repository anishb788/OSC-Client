// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H14a and H14b: the HOME menu (core/HomeMenu.h, screens/HomeMenu.h) through the real Ui and widgets on a software renderer, and its
// battery strip. App is not linkable here, so its wiring to these rules is pinned by reading App.cpp.
#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "Check.h"
#include "audio/Audio.h"
#include "gfx/Gfx.h"
#include "gfx/Text.h"
#include "gfx/Theme.h"
#include "install/ConfirmFlow.h"
#include "screens/HomeMenu.h"
#include "ui/Toasts.h"
#include "ui/Ui.h"

namespace audio {
std::vector<Sfx> gPlayed;
void play(Sfx s) { gPlayed.push_back(s); }
} // namespace audio

using audio::gPlayed;
using audio::Sfx;

namespace {
constexpr int kW = 640, kH = 480;
constexpr float kDt = 1.0f / 60;
constexpr float kExitX = kW / 2.0f, kExitY = 236; // the middle of the button
const Rect kUnder{40, 220, 200, 60};              // an item of the screen underneath

bool played(std::initializer_list<Sfx> want) { return gPlayed == std::vector<Sfx>(want); }

Input none() { return Input{}; }
Input button(uint32_t b) {
	Input in;
	in.pressed = in.repeat = in.held = b;
	return in;
}
Input pointer(float x, float y, uint32_t b = 0) {
	Input in = button(b);
	in.pointerValid = true;
	in.pointerMoved = true;
	in.px = x;
	in.py = y;
	return in;
}

struct Env {
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, kW, kH, 32, SDL_PIXELFORMAT_RGBA32);
	SDL_Renderer* r = SDL_CreateSoftwareRenderer(s);
	Gfx g;
	Text t;
	Ui ui{g, t};
	homemenu::State menu;
	battery::Slots slots{4, 1, -1, -1};
	bool dialog = false, strip = true, underActivated = false, dialogButton = false;
	Env() {
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		g.attachForTest(r, kW, kH, 1.0f);
		CHECK(t.init(r, 1.0f));
	}
	~Env() {
		t.shutdown();
		g.shutdown();
		SDL_FreeSurface(s);
	}
	// One frame in App's order: the screen, the menu on its layer, a dialog above that. True when the menu's Exit was pressed.
	bool frame(const Input& in) {
		SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
		SDL_RenderClear(r);
		ui.setModalDepth(menu.modalDepth(dialog));
		ui.beginFrame(in, kDt);
		menu.step(kDt);
		underActivated = ui.item(makeId("screen:item"), kUnder);
		bool exit = false;
		dialogButton = false;
		const bool up = menu.visible();
		if (up) {
			ui.pushLayer();
			exit = homemenu::draw(ui, menu, strip ? &slots : nullptr);
		}
		if (dialog) {
			ui.pushLayer();
			dialogButton = ui.item(makeId("dialog:button"), {260, 300, 120, 46});
			ui.focusForDpad(makeId("dialog:button"), true);
			ui.popLayer();
		}
		if (up) ui.popLayer();
		t.endFrame();
		SDL_RenderFlush(r);
		return exit;
	}
	void settle(int frames = 30) {
		for (int i = 0; i < frames; i++) frame(none());
	}
	bool exitFocused() const { return ui.focused(makeId("homemenu:exit")); }
	int count(Color c, int x0, int y0, int x1, int y1) const {
		int n = 0;
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++) {
				const Uint8* p = static_cast<const Uint8*>(s->pixels) + y * s->pitch + x * 4;
				if (p[0] == c.r && p[1] == c.g && p[2] == c.b) n++;
			}
		return n;
	}
};

// HOME on every kind of moment, and the open / close clock.
void testPressAndState() {
	using homemenu::Press;
	homemenu::State m;
	CHECK(!m.isOpen() && !m.visible() && m.presence() == 0);
	CHECK(m.press(false, true) == Press::OpenUnlessScreenTakesIt); // the Loading error screen keeps its HOME
	CHECK(m.press(true, true) == Press::Ignore && m.press(false, false) == Press::Ignore);
	CHECK(m.open(true) && !m.open(true) && m.isOpen());
	CHECK(m.press(false, true) == Press::Close);
	CHECK(m.press(true, true) == Press::Ignore); // the exit question over the menu
	CHECK(m.press(false, false) == Press::Ignore);

	// Opening, then closing: the same positions in the reverse order.
	std::vector<float> in, out;
	while (m.presence() < 1) {
		m.step(kDt);
		in.push_back(m.presence());
		CHECK(in.size() < 30);
		if (in.size() >= 30) break;
	}
	CHECK(in.size() > 5 && std::is_sorted(in.begin(), in.end()));
	CHECK(m.close(true) && !m.close(true) && !m.isOpen() && m.visible());
	CHECK(m.press(false, true) == Press::Open); // still closing: HOME brings it back, whatever the screen
	while (m.visible() && out.size() < 30) {
		m.step(kDt);
		out.push_back(m.presence());
	}
	CHECK(!m.visible() && m.presence() == 0 && out.size() == in.size());
	// Frame k of the close is where the open was k frames before its end.
	const float T = theme::anim::kHomeMenuSec;
	for (size_t k = 0; k < out.size(); k++) {
		const float t = std::max(0.0f, T - (float)(k + 1) * kDt);
		CHECK(std::fabs(out[k] - easeOutCubic(1 - std::exp(-theme::anim::kDialogRate * t))) < 1e-4f);
	}

	// Animations off: both are cuts.
	CHECK(m.open(false) && m.presence() == 1);
	CHECK(m.close(false) && !m.visible() && m.presence() == 0);
}

void testFollowers() {
	homemenu::State m;
	CHECK(!m.holds(false) && m.holds(true) && m.musicKeyAllowed(true) && !m.musicKeyAllowed(false) && !m.pausesMusic(false) && m.pausesMusic(true));
	CHECK(m.modalDepth(false) == 0 && m.modalDepth(true) == 1);
	m.open(true);
	m.step(1);
	CHECK(m.holds(false) && !m.musicKeyAllowed(true) && m.pausesMusic(false) && m.toastSoundWaits(false));
	CHECK(m.modalDepth(false) == 1 && m.modalDepth(true) == 2);
	m.close(true);
	m.step(kDt); // closing: the screen is still held, the music is back and the toast sound's wait has begun
	CHECK(m.holds(false) && !m.musicKeyAllowed(true) && !m.pausesMusic(false) && !m.toastSoundWaits(false) && m.toastSoundWaits(true));
	m.step(1);
	CHECK(!m.holds(false) && m.musicKeyAllowed(true) && !m.toastSoundWaits(false));
}

// A job's question waits behind the menu, and comes once it has gone.
void testQuestionWaits() {
	install::JobSnapshot snap;
	install::JobView v;
	v.id = 7;
	v.confirmPending = true;
	snap.line.push_back(v);
	homemenu::State m;
	m.open(false);
	CHECK(install::decideConfirmation(snap, m.holds(false), 0, false).action == install::ConfirmAction::None);
	m.close(false);
	const install::ConfirmDecision d = install::decideConfirmation(snap, m.holds(false), 0, false);
	CHECK(d.action == install::ConfirmAction::Raise && d.id == 7);
}

// A toast that arrives under the menu shows after it closes, and its sound after the closing sound.
void testToastWaits() {
	homemenu::State m;
	toasts::Toasts t;
	m.open(false);
	auto tick = [&] { t.update(kDt, m.holds(false), m.toastSoundWaits(false)); };
	tick();
	t.addResult(1, install::JobKind::Install, false, "App", "1", "sd", "app");
	for (int i = 0; i < 300; i++) tick();
	CHECK(!t.showing() && t.pending() == 1 && t.takeSound() == toasts::Sound::None);
	m.close(false);
	int frames = 0;
	toasts::Sound sound = toasts::Sound::None;
	for (; frames < 120 && sound == toasts::Sound::None; frames++) {
		tick();
		sound = t.takeSound();
	}
	CHECK(t.showing() && sound == toasts::Sound::Select);
	CHECK((float)frames * kDt >= toasts::kSoundAfterDialogSec - kDt);
}

// With the closing animation running, the wait is counted from the closing press, not from the animation's end. The toast here has all but
// settled when the menu opens, so it shows as soon as the menu has gone and only the sound's wait is left.
void testToastSoundFollowsBack() {
	homemenu::State m;
	toasts::Toasts t;
	auto tick = [&] {
		m.step(kDt);
		t.update(kDt, m.holds(false), m.toastSoundWaits(false));
		return t.takeSound();
	};
	t.addResult(1, install::JobKind::Install, false, "App", "1", "sd", "app");
	for (float s = 0; s < toasts::kSettleSec - 2 * kDt; s += kDt) tick();
	CHECK(!t.showing());
	m.open(true);
	for (int i = 0; i < 60; i++) CHECK(tick() == toasts::Sound::None);
	m.close(true);
	int frames = 0;
	toasts::Sound sound = toasts::Sound::None;
	while (frames < 120 && sound == toasts::Sound::None) {
		sound = tick();
		frames++;
	}
	CHECK(sound == toasts::Sound::Select);
	CHECK((float)frames * kDt >= toasts::kSoundAfterDialogSec - kDt && (float)frames * kDt <= toasts::kSoundAfterDialogSec + 2 * kDt);
}

void testSounds() {
	Env e;
	gPlayed.clear();
	homemenu::closeMenu(e.menu, true); // nothing to close
	CHECK(played({}));
	homemenu::openMenu(e.menu, true);
	homemenu::openMenu(e.menu, true);
	CHECK(played({Sfx::Home}));
	e.settle();
	// Focused at once for the D-pad, with no tick after the HOME sound.
	CHECK(e.exitFocused() && played({Sfx::Home}));

	// B, +, -, 1 and HOME's own bit do nothing; the D-pad stays on Exit; the screen underneath is blocked.
	gPlayed.clear();
	for (uint32_t b : {BTN_BACK, BTN_PLUS, BTN_MINUS, BTN_ONE, BTN_HOME, BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT}) {
		CHECK(!e.frame(button(b)));
		e.frame(none());
		CHECK(e.menu.isOpen() && e.exitFocused() && !e.underActivated);
	}
	CHECK(played({}));
	// The pointer over the screen underneath: A does nothing.
	e.frame(pointer(kUnder.cx(), kUnder.cy()));
	CHECK(!e.frame(pointer(kUnder.cx(), kUnder.cy(), BTN_CONFIRM)));
	CHECK(!e.underActivated && !e.exitFocused() && played({}));
	// The D-pad brings the focus back to Exit: one tick, and A then presses it with one Select.
	e.frame(button(BTN_DOWN));
	e.frame(none());
	CHECK(e.exitFocused());
	gPlayed.clear();
	CHECK(e.frame(button(BTN_CONFIRM)));
	CHECK(played({Sfx::Select}));
	// The pointer on Exit presses it too (a hover tick on the way there).
	e.frame(pointer(5, 5));
	gPlayed.clear();
	e.frame(pointer(kExitX, kExitY));
	e.frame(pointer(kExitX, kExitY));
	CHECK(e.exitFocused() && played({Sfx::Hover}));
	gPlayed.clear();
	CHECK(e.frame(pointer(kExitX, kExitY, BTN_CONFIRM)));
	CHECK(played({Sfx::Select}));

	// The question over the menu: Exit is out of reach; once it is cancelled the menu is still open and Exit has the focus again, silently.
	e.frame(none());
	e.dialog = true;
	gPlayed.clear();
	e.frame(none());
	e.frame(none());
	CHECK(!e.frame(button(BTN_CONFIRM)));
	CHECK(e.dialogButton && !e.underActivated && played({Sfx::Select}));
	e.dialog = false;
	gPlayed.clear();
	e.frame(none());
	e.frame(none());
	CHECK(e.menu.isOpen() && e.exitFocused() && played({}));

	// HOME closes: Back, once. While it closes, the button is only a picture.
	homemenu::closeMenu(e.menu, true);
	CHECK(!e.frame(button(BTN_CONFIRM)));
	CHECK(e.menu.visible() && played({Sfx::Back}) && !e.underActivated);
	e.settle();
	CHECK(!e.menu.visible() && played({Sfx::Back}));
}

// quitafter=: HOME, Exit in the menu, and the question.
void testDevQuit() {
	using homemenu::DevStep;
	CHECK(homemenu::devQuitStep(false, false, true, false) == DevStep::Wait);
	CHECK(homemenu::devQuitStep(false, true, false, false) == DevStep::Wait);
	CHECK(homemenu::devQuitStep(false, false, false, false) == DevStep::PressHome);
	CHECK(homemenu::devQuitStep(false, false, false, true) == DevStep::PressExit);
	CHECK(homemenu::devQuitStep(false, true, false, true) == DevStep::Wait); // the question is up: App answers it
	CHECK(homemenu::devQuitStep(true, false, false, true) == DevStep::Done);
}

void testBatteryMapping() {
	const int expect[][2] = {{0, 0}, {24, 0}, {25, 1}, {49, 1}, {50, 2}, {74, 2}, {75, 3}, {99, 3}, {100, 4}, {200, 4}, {255, 4}};
	for (const auto& e : expect) CHECK(battery::bars(e[0]) == e[1]);
	CHECK(battery::low(0) && battery::low(1) && !battery::low(2) && !battery::low(battery::kNoRemote));
}

void testPolling() {
	CHECK(battery::kPollMs >= 200 && battery::kPollMs <= 1000);
	battery::Poller p;
	int reads = 0;
	auto raw = [&reads](int i) {
		reads++;
		return i == 0 ? 200 : i == 1 ? 30 : -1;
	};
	CHECK(p.slots() == (battery::Slots{-1, -1, -1, -1}));
	CHECK(p.update(1000, raw) && reads == 4);
	CHECK(p.slots() == (battery::Slots{4, 1, -1, -1}));
	for (uint32_t t = 1000; t < 1000 + battery::kPollMs; t += 16) CHECK(!p.update(t, raw));
	CHECK(reads == 4); // nothing is read between polls
	CHECK(p.update(1000 + battery::kPollMs, raw) && reads == 8);
	p.reset(); // the menu opened again: read at once
	CHECK(p.slots() == (battery::Slots{-1, -1, -1, -1}));
	CHECK(p.update(1001 + battery::kPollMs, raw) && reads == 12);
	battery::Poller wrap; // the tick counter's wrap
	CHECK(wrap.update(0xFFFFFF00u, raw) && !wrap.update(0xFFFFFF00u + 100, raw) && wrap.update(0xFFFFFF00u + battery::kPollMs, raw));

	CHECK(battery::parseForced("4,1,-,-") == std::optional<battery::Slots>(battery::Slots{4, 1, -1, -1}));
	for (const char* bad : {"", "4", "4,1,-", "5,1,-,-", "4,1,-,-,", "4;1;-;-", "44,1,-,-"}) CHECK(!battery::parseForced(bad));
}

// The strip as drawn: filled and blue, low and orange, an empty slot with no battery at all; no strip without batteries.
void testStripDrawn() {
	Env e;
	e.menu.open(false);
	e.settle(3);
	const int y0 = kH - theme::bottomBarH + 10, x0 = kW / 2 - 240;
	auto slot = [&](Color c, int i) { return e.count(c, x0 + i * 120 + 2, y0 + 4, x0 + (i + 1) * 120 - 2, y0 + 40); };
	CHECK(slot(theme::accentDark, 0) > 300 && slot(theme::warn, 0) == 0);
	CHECK(slot(theme::warn, 1) > 80 && slot(theme::accentDark, 1) == 0);
	for (int i : {2, 3}) CHECK(slot(theme::accentDark, i) == 0 && slot(theme::warn, i) == 0 && slot(theme::batteryOutline, i) == 0);
	e.slots = {0, 2, -1, -1};
	e.settle(2);
	CHECK(slot(theme::warn, 0) > 40 && slot(theme::accentDark, 0) == 0); // no segment, an orange outline
	CHECK(slot(theme::accentDark, 1) > 150 && slot(theme::warn, 1) == 0);
	const int white = e.count(theme::card, x0 + 20, y0 + 2, x0 + 460, y0 + 8);
	e.strip = false;
	e.settle(2);
	CHECK(white > 1000 && e.count(theme::card, x0 + 20, y0 + 2, x0 + 460, y0 + 8) == 0);
}

// App's side (not linkable here): every rule above is the one it asks.
void testAppWiring() {
	std::string src;
	if (std::FILE* f = std::fopen("src/App.cpp", "rb")) {
		char buf[4096];
		for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) src.append(buf, n);
		std::fclose(f);
	}
	for (const char* need : {"ui.setModalDepth(menu_.modalDepth(dialog.has_value()));", "if (menu_.musicKeyAllowed(ui.inputEnabled) && (in.pressed & BTN_ONE)",
	                         "menu_.pausesMusic(dialog && dialog->pausesMusic)", "menu_.holds(dialog.has_value()) || quit_.pending()",
	                         "decideConfirmation(jobs_.snapshot(), menu_.holds(dialog.has_value())", "switch (menu_.press(dialog.has_value(), ui.inputEnabled))",
	                         "homemenu::devQuitStep(quit_.pending(), dialog.has_value(), fadeDir != 0, menu_.isOpen())",
	                         "if (!menu_.isOpen() || quit_.pending() || !platform::hasRemoteBatteries()) return;", "if (exit) homeMenuExit();"})
		CHECK(src.find(need) != std::string::npos);
}
} // namespace

int main() {
	if (SDL_Init(0) != 0) return 1;
	testPressAndState();
	testFollowers();
	testQuestionWaits();
	testToastWaits();
	testToastSoundFollowsBack();
	testSounds();
	testDevQuit();
	testBatteryMapping();
	testPolling();
	testStripDrawn();
	testAppWiring();
	SDL_Quit();
	return checkReport("home_menu_test");
}
