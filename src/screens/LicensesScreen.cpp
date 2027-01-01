// SPDX-License-Identifier: GPL-3.0-or-later
// The Licenses screen (M4 Increment 4d), opened by the Licenses pill on Credits. A pill per entry on the left (OpenShop's GPL, the font's OFL, the
// third-party notices; D-pad focus on a pill shows its text), the licence text in a card on the right. The texts are the embedded files
// (screens/LicenseContent.cpp). A text is laid out by ui/LicenseLayout a few milliseconds per frame (it is long: 35 to 51 KB), wrapped to the card's width and
// never trimmed; only the lines in view are drawn, so opening a text or scrolling makes at most a screenful of text textures, and only the open text's lines
// are kept. Right or A on an entry moves focus into the card; Left or B moves it back; B on an entry goes back to Credits.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include "App.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "platform/Platform.h"
#include "screens/LicenseContent.h"
#include "ui/BarLayout.h"
#include "ui/LicenseLayout.h"
#include "ui/ScrollPane.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
constexpr float kListX = 24, kListW = 210, kPillH = 44, kPillGap = 10, kTop = 76, kCardX = 254, kPadX = 14, kPadY = 10;
constexpr Uint32 kSliceMs = 6;   // the layout's time slice per frame (Detail's wrap uses the same)

class LicensesScreen : public Screen {
public:
	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		const int n = licensecontent::count();
		const bool list = n > 1;   // with one entry the list step is skipped

		const float cardX = list ? kCardX : kListX;
		const Rect card{cardX, kTop, W - cardX - theme::margin, H - 80 - kTop};
		const Rect view = card.inset(kPadX, kPadY);
		const Id contentId = makeId("licenses:content");
		const bool wasInContent = inContent_;

		// Entry pills. A D-pad move onto a pill shows that entry (pointer hover never does); A or a click on one picks it.
		std::vector<Id> pillId((size_t)n);
		int clicked = -1;
		if (list) {
			for (int i = 0; i < n; i++) {
				pillId[(size_t)i] = makeId("licenses:entry", (uint32_t)i);
				const Rect r{kListX, kTop + (float)i * (kPillH + kPillGap), kListW, kPillH};
				if (pillButton(ui, pillId[(size_t)i], r, licensecontent::entry(i).pill,
				               {.style = i == selected_ ? Pill::Selected : Pill::Normal, .fontSize = textsize::pt(Role::Control), .leftAlign = true, .padLeft = 18}))
					clicked = i;
			}
			// Left from the card lands on the nearest pill; send it to the entry being shown instead.
			if (wasInContent && !ui.pointerMode() && !ui.focused(contentId))
				for (int i = 0; i < n; i++)
					if (ui.focused(pillId[(size_t)i]) && i != selected_) ui.setFocus(pillId[(size_t)selected_]);
			int next = selected_;
			if (!ui.pointerMode())
				for (int i = 0; i < n; i++)
					if (ui.focused(pillId[(size_t)i])) next = i;
			if (clicked >= 0) next = clicked;
			if (next != selected_) selected_ = next;
			ui.setDefaultFocus(pillId[(size_t)selected_]);
		}
		drawTopBar(ui, tr("licenses.title"), licensecontent::entry(selected_).subtitle);   // after the pills, so the subtitle follows the entry at once
		if (clicked >= 0 && !ui.pointerMode()) wantContent_ = true;

		// The shown entry's text, laid out for this width (a few ms per frame until done).
		if (!flow_ || flowEntry_ != selected_ || flowW_ != (int)view.w) {
			Text* text = &ui.t;
			flow_ = std::make_unique<licenselayout::Flow>(licensecontent::entry(selected_).text, view.w - scrollpane::kScrollGap,
			                                              [text](std::string_view s) { return text->width(Font::Medium, licenselayout::pointSize(), s); });
			flowEntry_ = selected_;
			flowW_ = (int)view.w;
			scroll_.reset();
			flowMs_ = 0;
			flowFrames_ = 0;
		}
		if (!flow_->done()) {
			const Uint32 t0 = SDL_GetTicks();
			flow_->step([t0] { return SDL_GetTicks() - t0 >= kSliceMs; });
			flowMs_ += SDL_GetTicks() - t0;
			flowFrames_++;
			if (flow_->done())
				LOG("Licenses: laid out '%s' (%d bytes) into %d lines in %u ms over %d frame(s)", licensecontent::entry(selected_).id,
				    (int)licensecontent::entry(selected_).text.size(), (int)flow_->lines().size(), (unsigned)flowMs_, flowFrames_);
		}
		const float maxScroll = std::max(0.0f, flow_->height() - view.h);
		const bool scrolls = maxScroll > 0;

		// The card is one focus target when its text scrolls. Its D-pad rect reaches the screen's bottom so Down does not slide to the Back pill.
		if (scrolls) {
			ui.silenceNextActivation();   // A on the card does nothing, so it makes no click
			ui.item(contentId, Rect{card.x, card.y, card.w, H - card.y}, scrollpane::besideBar(card));
		}
		if (wantContent_ && scrolls) { ui.setFocus(contentId); wantContent_ = false; }
		if (!scrolls && flow_->done()) wantContent_ = false;
		inContent_ = scrolls && ui.focused(contentId);
		if (!list) ui.setDefaultFocus(contentId);

		// Scrolling: D-pad Up / Down only inside the card, + / - and the wheel anywhere.
		const Id barId = makeId("licenses:bar");
		scroll_.barInput(ui, barId, card, view.h, flow_->estimatedHeight(), scrollpane::pageStep(view.h, licenselayout::lineH()));
		const float scroll = scroll_.update(ui, maxScroll, view.h, licenselayout::lineH(), inContent_);

		// No highlight for a pointer resting on the card: it is not a button (the D-pad focus ring still shows).
		drawCard(ui, card, scrolls && !ui.pointerMode() ? ui.hover(contentId) : 0.0f, 14, scrolls ? contentId : 0);
		drawLines(ui, view, scroll);
		scrollpane::drawBar(ui, barId, card, scroll, view.h, flow_->estimatedHeight());

		// Bottom bar. B inside the card goes back to the entries (D-pad use only: a pointer resting on the card focuses it, and B must still leave);
		// anywhere else (and the Back pill) it leaves.
		drawBottomBar(ui);
		const bool swallowBack = list && licenselayout::backReturnsToList(inContent_, ui.pointerMode()) && ui.pressed(BTN_BACK);
		bool back = backButton(ui);
		if (back && swallowBack) {
			back = false;
			ui.setFocus(pillId[(size_t)selected_]);
			inContent_ = false;
		}
		if (scrolls)
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), platform::scrollHint(), barlayout::rightHint(W, H, theme::margin, theme::bottomBarH, barlayout::kScrollHintW), theme::textMuted,
			            Align::Right);
		if (back) app.pop();
	}

private:
	void drawLines(Ui& ui, const Rect& view, float scroll) {
		const std::vector<licenselayout::Line>& lines = flow_->lines();
		const float lh = licenselayout::lineH();
		ui.g.pushClip(view.inset(-4, -2));
		const int first = std::max(0, (int)std::floor(scroll / lh) - 1);
		const int last = std::min((int)lines.size(), (int)std::ceil((scroll + view.h) / lh) + 1);
		for (int i = first; i < last; i++) {
			const licenselayout::Line& ln = lines[(size_t)i];
			const float y = view.y - scroll + (float)i * lh;
			if (ln.rule) ui.g.fillRect({view.x, y + lh / 2, view.w - scrollpane::kScrollGap, 1}, theme::border.withAlpha(0.8f));
			else if (!ln.text.empty()) ui.t.draw(Font::Medium, licenselayout::pointSize(), ln.text, view.x + ln.indent, y, theme::text);
		}
		ui.g.popClip();
	}

	int selected_ = 0;       // the entry shown
	std::unique_ptr<licenselayout::Flow> flow_;
	int flowEntry_ = -1, flowW_ = 0;
	Uint32 flowMs_ = 0;
	int flowFrames_ = 0;
	scrollpane::State scroll_;
	bool inContent_ = false, wantContent_ = false;
};
} // namespace

std::unique_ptr<Screen> makeLicensesScreen() { return std::make_unique<LicensesScreen>(); }
