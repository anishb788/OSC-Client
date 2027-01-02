// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The HOME menu (M5 H14a) and its battery strip (H14b): the parts with no SDL, no libogc and no clock of their own, so every rule is
// host-tested (tests/home_menu_test.cpp). App owns one State and one Poller; screens/HomeMenu.cpp draws them.
//
// The menu is an App-level overlay, not a stack screen. Only HOME closes it; its one button, Exit, opens the normal exit question over it,
// and cancelling that returns to the menu. While it is visible (open, or still closing) the screen under it takes no input, the `1` music
// key does nothing, and download questions and toasts wait. The music is paused while it is open.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/Types.h"
#include "gfx/Theme.h"

namespace homemenu {

// What a HOME press does. Ignore: a dialog is on top (the exit question over the menu included) or input is off (a screen fade, a pending
// exit). OpenUnlessScreenTakesIt: the top screen is asked first (Screen::handleHome: the Loading error screen exits at once).
enum class Press { Ignore, OpenUnlessScreenTakesIt, Open, Close };

// The open / close animation is one clock run forwards and backwards, so closing is the opening reversed.
class State {
public:
	// False when it was open already.
	bool open(bool animate) {
		if (open_) return false;
		open_ = true;
		if (!animate) t_ = theme::anim::kHomeMenuSec;
		return true;
	}
	// False when it was not open.
	bool close(bool animate) {
		if (!open_) return false;
		open_ = false;
		if (!animate) t_ = 0;
		return true;
	}
	void step(float dt) { t_ = std::clamp(t_ + (open_ ? dt : -dt), 0.0f, theme::anim::kHomeMenuSec); }
	// Open and taking presses; false from the press that closes it.
	bool isOpen() const { return open_; }
	// Drawn, and holding the screen under it: open, or still closing.
	bool visible() const { return open_ || t_ > 0; }
	// 0..1: how far the dim has faded in and the bars and the button have slid in.
	float presence() const {
		if (t_ >= theme::anim::kHomeMenuSec) return 1.0f;
		return easeOutCubic(1.0f - std::exp(-theme::anim::kDialogRate * t_));
	}
	// What else in App follows the menu. Questions and toasts wait behind it as behind a dialog, through the closing animation; toasts that
	// arrived under it (or under a dialog that pauses the music) share one sound, played a moment after; the `1` key does nothing under it; the
	// music carries on, and that moment is counted, from the press that closes it.
	bool holds(bool dialogOpen) const { return dialogOpen || visible(); }
	bool toastSoundWaits(bool dialogPausesMusic) const { return dialogPausesMusic || open_; } // timed from the closing sound, as the music is
	bool musicKeyAllowed(bool inputEnabled) const { return inputEnabled && !visible(); }
	bool pausesMusic(bool dialogPausesMusic) const { return dialogPausesMusic || open_; }
	// The Ui layers above the screen: the menu is one, a dialog another, on top of it.
	int modalDepth(bool dialogOpen) const { return (visible() ? 1 : 0) + (dialogOpen ? 1 : 0); }
	Press press(bool dialogOpen, bool inputEnabled) const {
		if (!inputEnabled || dialogOpen) return Press::Ignore;
		if (open_) return Press::Close;
		return visible() ? Press::Open : Press::OpenUnlessScreenTakesIt; // still closing: HOME brings it straight back
	}

private:
	bool open_ = false;
	float t_ = 0;
};

// quitafter= (DEBUGTOOLS): HOME, then Exit in the menu, then the question (App answers it). The next thing to do, one step a frame.
enum class DevStep { Done, Wait, PressHome, PressExit };
inline DevStep devQuitStep(bool exitPending, bool dialogOpen, bool fading, bool menuOpen) {
	if (exitPending) return DevStep::Done;
	if (dialogOpen || fading) return DevStep::Wait; // HOME is ignored now, as the real button is
	return menuOpen ? DevStep::PressExit : DevStep::PressHome;
}

} // namespace homemenu

namespace battery {

inline constexpr int kSlots = 4;        // P1..P4: WPAD channels 0..3
inline constexpr int kNoRemote = -1;    // a slot's bars when no Remote is connected
inline constexpr uint32_t kPollMs = 500; // how often the Remotes are read while the menu is open

// WPAD_BatteryLevel's raw byte to 0..4 bars, 25 units a bar (the common homebrew reading, as in libwiigui). NOT CHECKED ON HARDWARE:
// it must be compared with the Wii Menu's own bars on the RVL-001 and adjusted here.
inline constexpr int bars(int raw) { return raw >= 100 ? 4 : raw < 25 ? 0 : raw / 25; }
// Drawn in the warning colour.
inline constexpr bool low(int bars) { return bars >= 0 && bars <= 1; }

using Slots = std::array<int, kSlots>;

// The strip's values. update() reads at most once every kPollMs; App calls it only while the menu is open.
class Poller {
public:
	Poller() { reset(); }
	// Forget what was read: the next update() reads at once.
	void reset() {
		read_ = false;
		bars_.fill(kNoRemote);
	}
	// `raw(channel)` = the raw level, or a negative value with no Remote. True when it read.
	template <class Raw> bool update(uint32_t nowMs, Raw&& raw) {
		if (read_ && nowMs - last_ < kPollMs) return false;
		read_ = true;
		last_ = nowMs;
		for (int i = 0; i < kSlots; i++) {
			const int r = raw(i);
			bars_[(size_t)i] = r < 0 ? kNoRemote : bars(r);
		}
		return true;
	}
	const Slots& slots() const { return bars_; }

private:
	Slots bars_{};
	uint32_t last_ = 0;
	bool read_ = false;
};

// batteries= (DEBUGTOOLS): made-up bars for the strip, four comma-separated entries, each 0..4 or "-" (no Remote). Nothing on anything else.
inline std::optional<Slots> parseForced(std::string_view text) {
	Slots out{};
	size_t at = 0;
	for (int i = 0; i < kSlots; i++) {
		if (at >= text.size()) return std::nullopt;
		const char c = text[at++];
		if (c == '-') out[(size_t)i] = kNoRemote;
		else if (c >= '0' && c <= '4') out[(size_t)i] = c - '0';
		else return std::nullopt;
		if (i + 1 < kSlots && (at >= text.size() || text[at++] != ',')) return std::nullopt;
	}
	if (at != text.size()) return std::nullopt;
	return out;
}

} // namespace battery
