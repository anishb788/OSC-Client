// SPDX-License-Identifier: GPL-3.0-or-later
// The Credits screen (M4 Increment 4d), opened from the Credits row in Settings. A white card with the name and version, the labeled blocks in two
// columns and the non-affiliation line; the Licenses pill on the right of the bottom bar opens the licence viewer. The text is in
// screens/CreditsContent.cpp and is laid out by ui/CreditsLayout (it wraps inside its column and is never trimmed). When it does not fit the card (4:3, or a
// later line) it scrolls: D-pad Up / Down wherever focus is (no other item lies above or below), + / - and the wheel.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include "App.h"
#include "core/I18n.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "platform/Platform.h"
#include "screens/CreditsContent.h"
#include "ui/CreditsLayout.h"
#include "ui/ScrollPane.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using creditslayout::Style;

constexpr float kCardInsetX = 96, kTop = 76, kPadX = 28, kPadY = 18, kLicensesW = 150;

class CreditsScreen : public Screen {
public:
	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		drawTopBar(ui, tr("credits.title")); // no subtitle and no capsules

		const Rect card{kCardInsetX, kTop, W - 2 * kCardInsetX, H - 80 - kTop};
		const Rect view = card.inset(kPadX, kPadY);
		if (!doc_ || docW_ != (int)view.w) {
			Text* text = &ui.t;
			doc_ = std::make_unique<creditslayout::Doc>(creditslayout::build(
				creditscontent::header(), creditscontent::blocks(), creditscontent::fineLine(), view.w - scrollpane::kScrollGap,
				[text](Style s, std::string_view str) { const auto sp = creditslayout::spec(s); return text->width(sp.bold ? Font::Bold : Font::Medium, sp.pt, str); }));
			docW_ = (int)view.w;
		}
		const float maxScroll = std::max(0.0f, doc_->height - view.h);
		const bool scrolls = maxScroll > 0;
		const float lineH = creditslayout::lineHeight(Style::Body);
		const Id barId = makeId("credits:bar");
		scroll_.barInput(ui, barId, card, view.h, doc_->height, scrollpane::pageStep(view.h, lineH));
		const float scroll = scroll_.update(ui, maxScroll, view.h, lineH);

		drawCard(ui, card, 0.0f, 14);
		drawDoc(ui, view, scroll);
		if (scrolls) scrollpane::drawBar(ui, barId, card, scroll, view.h, doc_->height);

		// Bottom bar: Back on the left, the Licenses pill on the right, the scroll hint between them when the card scrolls.
		drawBottomBar(ui);
		const Rect licenses{W - theme::margin - kLicensesW, H - theme::bottomBarH + 12, kLicensesW, 40};
		const Id licensesId = makeId("credits:licenses");
		if (pillButton(ui, licensesId, licenses, tr("credits.licenses"), {.fontSize = textsize::pt(Role::Control)})) app.push(makeLicensesScreen());
		ui.setDefaultFocus(licensesId);
		if (scrolls) {
			const float x0 = theme::margin + kBackButtonW + 16, x1 = licenses.x - 16;
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), platform::scrollHint(), {x0, H - theme::bottomBarH + 12, x1 - x0, 40}, theme::textMuted, Align::Center);
		}
		if (backButton(ui)) app.pop();
	}

private:
	void drawDoc(Ui& ui, const Rect& view, float scroll) {
		ui.g.pushClip(view.inset(-4, -2));
		const float top = view.y - scroll;
		for (const Rect& r : doc_->rules) {
			const float y = top + r.y;
			if (y < view.y - 2 || y > view.bottom() + 2) continue;
			ui.g.fillRect({view.x + r.x, y, r.w, r.h}, theme::border.withAlpha(0.7f));
		}
		for (const creditslayout::Run& run : doc_->runs) {
			const float lh = creditslayout::lineHeight(run.style);
			const float y = top + run.y;
			if (y + lh < view.y - 2 || y > view.bottom() + 2) continue;
			const auto sp = creditslayout::spec(run.style);
			if (run.style == Style::Label) { sectionLabel(ui, view.x + run.x, y, run.text); continue; }
			const Color c = run.style == Style::Version || run.style == Style::Fine ? theme::textMuted : theme::text;
			ui.t.draw(sp.bold ? Font::Bold : Font::Medium, sp.pt, run.text, view.x + run.x, y, c);
		}
		ui.g.popClip();
	}

	std::unique_ptr<creditslayout::Doc> doc_;
	int docW_ = 0;
	scrollpane::State scroll_;
};
} // namespace

std::unique_ptr<Screen> makeCreditsScreen() { return std::make_unique<CreditsScreen>(); }
