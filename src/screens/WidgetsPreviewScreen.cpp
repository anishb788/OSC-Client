// SPDX-License-Identifier: GPL-3.0-or-later
// Debug builds only (DEBUGTOOLS=1), M4 Increment 4a: a dev preview of the Settings row widgets (settingRow, toggleSwitch, the flat row icons) and the
// row layout, before the real Settings screen exists (4b). Opened by `./dev --screen widgets` (read through DevOptions like every dev start screen).
// It shows a Switch row, a disabled Switch row, Navigate rows and enough rows to scroll at 4:3. Nothing here is saved. Until the first input (a click, A, the
// wheel, a D-pad press; a pointer that only hovers does not count) it plays itself, so a screenshot or a run with no controller shows the states: the first switch flips every 3 s and the list scrolls
// to the end and back every 6 s.
#ifdef OPENSHOP_DEBUGTOOLS
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "App.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/SettingsRows.h"
#include "ui/TopBarLayout.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using namespace settingsrows;

class WidgetsPreviewScreen : public Screen {
public:
	WidgetsPreviewScreen() {
		auto sw = [](const char* id, Icon icon, const char* title, std::function<std::string()> sub, Section s, bool* state, bool enabled) {
			SettingRow r;
			r.id = id; r.icon = icon; r.title = title; r.subtitle = std::move(sub); r.section = s; r.kind = Kind::Switch;
			r.get = [state] { return *state; };
			r.toggle = [state] { *state = !*state; };
			r.enabled = [enabled] { return enabled; };
			return r;
		};
		auto nav = [this](const char* id, Icon icon, const char* title, const char* sub, Section s) {
			SettingRow r;
			r.id = id; r.icon = icon; r.title = title; r.subtitle = [sub] { return std::string(sub); }; r.section = s; r.kind = Kind::Navigate;
			r.action = [this] { activations_++; };
			return r;
		};
		// Listed out of order on purpose: Info rows still sort last.
		rows_.push_back(nav("help", Icon::Help, "Help", "How to use OpenShop", Section::Info));
		rows_.push_back(sw("music", Icon::Note, "Background music", [] { return std::string("A switch with a two-line subtitle, as the Settings rows have."); },
		                   Section::Audio, &musicOn_, true));
		rows_.push_back(sw("off", Icon::Note, "Disabled switch", [] { return std::string("This row cannot be changed. A plays the error sound."); },
		                   Section::Audio, &disabledOn_, false));
		rows_.push_back(nav("credits", Icon::Heart, "Credits", "Who made this, and what it is built with", Section::Info));
	}

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		app.topBar(ui, "Widgets preview", "dev only"); // the live square buttons (--topbarall: with Downloads' faked states)
		const float rowsH = H - kSpecimenH; // the band under the rows holds the square buttons' states

		// Rows, clipped to the band between the bars, laid out by the pure layout code.
		Layout lay = layout(rows_, W, rowsH, shown_);
		ui.g.pushClip({0, lay.viewTop, W, lay.viewBottom - lay.viewTop});
		for (const Heading& h : lay.headings) sectionLabel(ui, h.x + 4, h.y + 4, sectionTitle(h.section));
		const Rect band{0, lay.viewTop, W, lay.viewBottom - lay.viewTop}; // the pointer reaches a row only inside the band, not through a bar
		int focusedNow = -1;
		for (int idx : lay.order) {
			const Id id = makeId(rows_[idx].id, 0x5e77);
			if (settingRow(ui, id, lay.rect[idx], rows_[idx], band)) {
				touched_ = true;
				rows_[idx].activate();
			}
			if (ui.focused(id)) focusedNow = idx;
		}
		ui.g.popClip();
		if (!lay.order.empty()) ui.setDefaultFocus(makeId(rows_[lay.order.front()].id, 0x5e77));

		// Scrolling: the wheel moves it; a focus moved by the D-pad reveals its row (the pattern for 4b:
		// never when the pointer moved it, or the list would slide under a pointer at rest).
		if (ui.wheel()) { target_ = std::clamp(target_ - 60.0f * (float)ui.wheel(), 0.0f, lay.maxScroll); touched_ = true; }
		if (focusedNow >= 0 && focusedNow != focused_ && !ui.pointerMode()) target_ = scrollToReveal(rows_, W, rowsH, target_, focusedNow);
		if (ui.pressed(BTN_DIRS | BTN_CONFIRM)) touched_ = true;
		focused_ = focusedNow;
		if (!touched_) { // the self-playing demo
			const int phase = (int)(ui.time / 3.0);
			musicOn_ = phase % 2 == 0;
			target_ = (phase / 2) % 2 == 0 ? 0.0f : lay.maxScroll;
		}
		shown_ = approach(shown_, target_, theme::anim::kScrollRate, ui.dt);
		if (std::abs(shown_ - target_) < 0.3f) shown_ = target_;

		drawSquareStates(ui, rowsH - theme::bottomBarH);
		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), "Rows activated: " + std::to_string(activations_) + (lay.scrolls() ? "   (scrolls)" : "   (fits)"),
		            {theme::margin + 132 + 16, H - theme::bottomBarH + 12, W - 2 * theme::margin - 132 - 16, 40}, theme::textMuted);
	}

private:
	static constexpr float kSpecimenH = 60;

	// Every state of the square button, forced so that a capture needs no input. Left to right: normal (Refresh), hover / focus (Settings),
	// pressed (Refresh), then Downloads: normal, active, with progress, with a sweeping strip, with a count badge, with a failure badge,
	// everything at once.
	static void drawSquareStates(Ui& ui, float top) {
		constexpr int kStates = 10;
		constexpr float kPitch = 60;
		const float W = (float)ui.g.width();
		ui.g.gradientV({0, top, W, kSpecimenH}, theme::white, Color{246, 249, 251});
		const float x0 = std::round((W - (kStates - 1) * kPitch - topbar::kSquare) / 2), y = top + (kSpecimenH - topbar::kSquare) / 2;
		auto at = [&](int i) { return Rect{x0 + i * kPitch, y, topbar::kSquare, topbar::kSquare}; };
		SquareState st[kStates];
		float hov[kStates] = {}, squash[kStates] = {};
		Icon icons[kStates];
		std::fill(icons, icons + kStates, Icon::Download);
		icons[0] = icons[2] = Icon::SquareRefresh;
		icons[1] = Icon::SquareSettings;
		hov[1] = 1;
		squash[2] = 1;
		st[4].active = true;
		st[5].progress = 0.65f;
		st[6].progress = 0.0f;
		st[6].progressSweeps = true;
		st[7].badge = Badge{"2"};
		st[8].badge = Badge{"!", true};
		st[9].active = true;
		st[9].progress = 0.42f;
		st[9].badge = Badge{"12"};
		for (int i = 0; i < kStates; i++) drawSquare(ui, at(i), icons[i], st[i], hov[i], squash[i]);
		for (int i = 0; i < kStates; i++)
			if (st[i].badge) drawSquareBadge(ui, at(i), *st[i].badge);
	}

	std::vector<SettingRow> rows_;
	bool musicOn_ = true, disabledOn_ = true;
	int activations_ = 0, focused_ = -1;
	bool touched_ = false;
	float shown_ = 0, target_ = 0;
};
} // namespace

std::unique_ptr<Screen> makeWidgetsPreviewScreen() { return std::make_unique<WidgetsPreviewScreen>(); }
#endif
