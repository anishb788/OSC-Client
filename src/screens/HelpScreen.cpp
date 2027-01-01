// SPDX-License-Identifier: GPL-3.0-or-later
// The Help screen (M4 Increment 4c), opened from the Help row in Settings. Four topic pills on the left (D-pad focus on a pill shows its topic),
// the topic's text in a card on the right. The text comes from screens/HelpContent.cpp and is laid out once per topic and width by ui/HelpLayout
// (wrapped, never trimmed); a long topic scrolls with the D-pad (once focus is inside the card), + / - and the wheel. Only the lines in view are
// drawn, so opening a topic or scrolling creates at most a screenful of text textures.
//   Right or A on a topic that scrolls moves focus into the card; Left or B moves it back to the topics; B on a topic goes back to Settings.
#include <algorithm>
#include <memory>
#include <string>

#include "App.h"
#include "core/I18n.h"
#include "gfx/GlyphText.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "platform/Platform.h"
#include "screens/HelpContent.h"
#include "ui/BarLayout.h"
#include "ui/HelpLayout.h"
#include "ui/ScrollPane.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using helpcontent::Topic;
using helplayout::Style;

constexpr float kTopicX = 24, kTopicW = 210, kTopicH = 44, kTopicGap = 10, kTop = 76, kCardX = 254, kCardPadX = 14, kCardPadY = 10;

class HelpScreen : public Screen {
public:
	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();

		const Rect card{kCardX, kTop, W - kCardX - theme::margin, H - 80 - kTop};
		const Rect view = card.inset(kCardPadX, kCardPadY);
		const Id contentId = makeId("help:content");
		const bool wasInContent = inContent_;

		// Topic pills. A D-pad move onto a pill shows that topic (pointer hover never does); A or a click on one picks it.
		Id pillId[helpcontent::kTopicCount];
		int clicked = -1;
		for (int i = 0; i < helpcontent::kTopicCount; i++) {
			pillId[i] = makeId("help:topic", (uint32_t)i);
			const Rect r{kTopicX, kTop + (float)i * (kTopicH + kTopicGap), kTopicW, kTopicH};
			if (pillButton(ui, pillId[i], r, helpcontent::topicTitle((Topic)i),
			               {.style = i == selected_ ? Pill::Selected : Pill::Normal, .fontSize = textsize::pt(Role::Control), .leftAlign = true, .padLeft = 18}))
				clicked = i;
		}
		// Left from the card lands on the nearest pill; send it to the topic being shown instead.
		if (wasInContent && !ui.pointerMode() && !ui.focused(contentId)) {
			for (int i = 0; i < helpcontent::kTopicCount; i++)
				if (ui.focused(pillId[i]) && i != selected_) ui.setFocus(pillId[selected_]);
		}
		int next = selected_;
		if (!ui.pointerMode())
			for (int i = 0; i < helpcontent::kTopicCount; i++)
				if (ui.focused(pillId[i])) next = i;
		if (clicked >= 0) next = clicked;
		if (next != selected_) {
			selected_ = next;
			resetScroll();
		}
		ui.setDefaultFocus(pillId[selected_]);
		drawTopBar(ui, tr("help.title"), helpcontent::topicTitle((Topic)selected_));   // after the pills, so the subtitle follows the topic at once
		if (clicked >= 0 && !ui.pointerMode()) wantContent_ = true;

		// The text of the shown topic, laid out for this width (once per topic and width).
		if (!doc_ || docTopic_ != selected_ || docW_ != (int)view.w) {
			Text* text = &ui.t;
			doc_ = std::make_unique<helplayout::Doc>(helplayout::build(
				helpcontent::topicBlocks((Topic)selected_), helpcontent::controlRows(), view.w - scrollpane::kScrollGap,
				[text](Style s, std::string_view str) { const auto sp = helplayout::spec(s); return text->width(sp.bold ? Font::Bold : Font::Medium, sp.pt, str); }));
			docTopic_ = selected_;
			docW_ = (int)view.w;
		}
		const float maxScroll = std::max(0.0f, doc_->height - view.h);
		const bool scrolls = maxScroll > 0;

		// The card is one focus target when its topic scrolls. Its D-pad rect reaches the screen's bottom so Down does not slide to the Back pill.
		if (scrolls) {
			ui.silenceNextActivation();   // A on the card does nothing, so it makes no click
			ui.item(contentId, Rect{card.x, card.y, card.w, H - card.y}, scrollpane::besideBar(card));
		}
		if (wantContent_ && scrolls) { ui.setFocus(contentId); wantContent_ = false; }
		if (!scrolls) wantContent_ = false;
		inContent_ = scrolls && ui.focused(contentId);

		// Scrolling: D-pad Up / Down (only inside the card), + / - (page), the wheel.
		const float lineH = helplayout::lineHeight(Style::Para);
		const Id barId = makeId("help:bar");
		scroll_.barInput(ui, barId, card, view.h, doc_->height, scrollpane::pageStep(view.h, lineH));
		const float scroll = scroll_.update(ui, maxScroll, view.h, lineH, inContent_);

		// No highlight for a pointer resting on the card: it is not a button (the D-pad focus ring still shows).
		drawCard(ui, card, scrolls && !ui.pointerMode() ? ui.hover(contentId) : 0.0f, 14, scrolls ? contentId : 0);
		drawDoc(ui, view, scroll);
		if (scrolls) scrollpane::drawBar(ui, barId, card, scroll, view.h, doc_->height);

		// Bottom bar. B inside the card goes back to the topics (D-pad use only: a pointer resting on the card focuses it, and B must still
		// leave); anywhere else (and the Back pill) it leaves.
		drawBottomBar(ui);
		const bool swallowBack = helplayout::backReturnsToTopics(inContent_, ui.pointerMode()) && ui.pressed(BTN_BACK);
		bool back = backButton(ui);
		if (back && swallowBack) {
			back = false;
			ui.setFocus(pillId[selected_]);
			inContent_ = false;
		}
		if (scrolls)
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), platform::scrollHint(), barlayout::rightHint(W, H, theme::margin, theme::bottomBarH, barlayout::kScrollHintW), theme::textMuted,
			            Align::Right);
		if (back) app.pop();
	}

private:
	void resetScroll() { scroll_.reset(); }

	void drawDoc(Ui& ui, const Rect& view, float scroll) {
		ui.g.pushClip(view.inset(-4, -2));
		const float top = view.y - scroll;
		for (const Rect& r : doc_->caps) {
			const Rect c{view.x + r.x, top + r.y, r.w, r.h};
			if (c.bottom() < view.y - 4 || c.y > view.bottom() + 4) continue;
			ui.g.fillRoundRect(c.offset(0, 1.5f), 6, theme::border);
			ui.g.fillRoundRect(c, 6, theme::white);
			ui.g.fillRoundRect({c.x + 1, c.y + 1, c.w - 2, c.h - 4}, 5, theme::panel);
		}
		for (const Rect& r : doc_->rules) {
			const float y = top + r.y;
			if (y < view.y - 2 || y > view.bottom() + 2) continue;
			ui.g.fillRect({view.x + r.x, y, r.w, r.h}, theme::border.withAlpha(0.7f));
		}
		for (const helplayout::Run& run : doc_->runs) {
			const float lh = helplayout::lineHeight(run.style);
			const float y = top + run.y;
			const float over = glyphtext::hasMarks(run.text) ? 16.0f : 0.0f; // a tall button glyph reaches past its line
			if (y + lh + over < view.y - 2 || y - over > view.bottom() + 2) continue;
			const auto sp = helplayout::spec(run.style);
			Color c = theme::text;
			if (run.style == Style::Note || run.style == Style::Muted || run.style == Style::TableHead) c = theme::textMuted;
			if (run.style == Style::Heading) c = theme::accentDark;
			ui.t.draw(sp.bold ? Font::Bold : Font::Medium, sp.pt, run.text, view.x + run.x, y, c);
		}
		ui.g.popClip();
	}

	int selected_ = 0;       // the topic shown
	std::unique_ptr<helplayout::Doc> doc_;
	int docTopic_ = -1, docW_ = 0;
	scrollpane::State scroll_;
	bool inContent_ = false, wantContent_ = false;
};
} // namespace

std::unique_ptr<Screen> makeHelpScreen() { return std::make_unique<HelpScreen>(); }
