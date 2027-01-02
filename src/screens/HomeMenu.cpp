// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/HomeMenu.h"

#include <cmath>
#include <string_view>

#include "audio/Audio.h"
#include "core/I18n.h"
#include "gfx/Gfx.h"
#include "gfx/Text.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace homemenu {
namespace {

constexpr float kButtonW = 260, kButtonH = 96;
constexpr float kSlotW = 120, kStripH = 44;
constexpr float kBatteryW = 46, kBatteryH = 22, kNubW = 5; // the body, and what the nub adds on its right
constexpr float kLabelGap = 12;

// Our own battery: an outline with a nub and four segments. At one bar or none the whole of it turns to the warning colour.
void drawBattery(Ui& ui, float x, float y, int bars) {
	const bool low = battery::low(bars);
	const Color line = low ? theme::warn : theme::batteryOutline;
	const Rect body{x, y, kBatteryW, kBatteryH};
	ui.g.fillRoundRect({body.right() - 1, body.y + 6, kNubW, 10}, 2, line);
	ui.g.roundRectBorder(body, 5, 2, line, theme::card);
	for (int i = 0; i < bars; i++) ui.g.fillRoundRect({body.x + 4 + (float)i * 10, body.y + 4, 8, 14}, 2, low ? theme::warn : theme::accentDark);
}

void drawStrip(Ui& ui, const battery::Slots& slots) {
	const float W = (float)ui.g.width(), H = (float)ui.g.height();
	const Rect s{std::floor(W / 2 - kSlotW * battery::kSlots / 2), H - theme::bottomBarH + 10, kSlotW * battery::kSlots, kStripH};
	ui.g.softShadow(s, kStripH / 2, 0.6f);
	ui.g.roundRectBorder(s, kStripH / 2, 1.5f, theme::border, theme::card);
	const std::string_view labels[battery::kSlots] = {tr("homemenu.p1"), tr("homemenu.p2"), tr("homemenu.p3"), tr("homemenu.p4")};
	const int pt = textsize::pt(Role::Control);
	for (int i = 0; i < battery::kSlots; i++) {
		const float x0 = s.x + (float)i * kSlotW;
		if (i) ui.g.fillRect({x0, s.y + 8, 1, s.h - 16}, theme::barLine);
		// Label and battery centred together, where they are with or without a Remote, so a label does not move when one connects.
		const float tw = (float)ui.t.width(Font::Bold, pt, labels[i]);
		const float x = std::floor(x0 + (kSlotW - (tw + kLabelGap + kBatteryW + kNubW - 1)) / 2);
		const int bars = slots[(size_t)i];
		ui.t.drawIn(Font::Bold, pt, labels[i], {x, s.y, tw + 2, s.h}, bars >= 0 ? theme::text : theme::slotEmpty);
		if (bars >= 0) drawBattery(ui, x + tw + kLabelGap, s.cy() - kBatteryH / 2, bars);
	}
}

} // namespace

void openMenu(State& state, bool animate) {
	if (state.open(animate)) audio::play(audio::Sfx::Home);
}

void closeMenu(State& state, bool animate) {
	if (state.close(animate)) audio::play(audio::Sfx::Back);
}

bool draw(Ui& ui, const State& state, const battery::Slots* batteries) {
	const float W = (float)ui.g.width(), H = (float)ui.g.height();
	const float a = state.presence();
	const float away = (1 - a) * theme::anim::kHomeMenuRise;
	const bool wasEnabled = ui.inputEnabled;
	ui.inputEnabled = wasEnabled && state.isOpen(); // closing: the button is only a picture
	ui.g.fillRect({0, 0, W, H}, theme::homeDim.withAlpha(a));

	bool exit = false;
	{
		const PosedDraw posed(ui, DrawMod{0, -away, a});
		drawTopBar(ui, tr("homemenu.title"));
		const Rect r{std::floor(W / 2 - kButtonW / 2), std::floor(theme::topBarH + (H - theme::topBarH - theme::bottomBarH - kButtonH) / 2), kButtonW, kButtonH};
		const Id id = makeId("homemenu:exit");
		exit = pillButton(ui, id, r, tr("homemenu.exit"), {.fontSize = textsize::pt(Role::Headline)});
		// Focused for the D-pad at once, as a dialog's button is, and without a tick: the press that got here has its sound.
		ui.setDefaultFocus(id);
		ui.focusForDpad(id, true);
	}
	{
		const PosedDraw posed(ui, DrawMod{0, away, a});
		drawBottomBar(ui);
		if (batteries) drawStrip(ui, *batteries);
	}
	ui.inputEnabled = wasEnabled;
	return exit;
}

} // namespace homemenu
