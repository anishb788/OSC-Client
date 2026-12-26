// SPDX-License-Identifier: GPL-3.0-or-later
// The Downloads screen (M3 Increment 13): NOW (the running job), UP NEXT (the queue) and FINISHED (this session's history), all from
// Jobs::snapshot(). The screen keeps only the page number, the rate estimate of the running download and a few focus flags: every frame the rows
// are built again from the snapshot (install::buildDownloadRows, host-tested), and apps are found again by slug, so a Refresh, a finished job or
// a removed one changes nothing the screen has to remember (the Jobs rule: no AppEntry*, no Catalog* kept across frames).
#include <algorithm>
#include <memory>
#include <unordered_map>

#include "App.h"
#include "audio/Audio.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "install/ProgressText.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using install::DlAction;
using install::DlRow;
using install::DlSection;

// Layout (640x480 is the primary one; the width stretches on 16:9). Section label 20 px, then the cards. Everything must fit between the top
// bar and the bottom bar for one running, two queued and two finished jobs.
constexpr float kSide = 52;      // side insets, as the lists (the paging arrows live in the gutters)
constexpr float kHeadH = 20;     // section label
constexpr float kSecGap = 4;     // above a section label that follows another section
constexpr float kNowH = 58, kRowH = 50, kRowGap = 4;
constexpr float kPillW = 96, kPillH = 34; // Cancel, Remove and Retry: labelled pills of one size (user decision 2026-12-03)

float rowHeight(const DlRow& r) { return r.section == DlSection::Now ? kNowH : kRowH; }

const char* sectionTitle(DlSection s) {
	switch (s) {
	case DlSection::Now: return "NOW";
	case DlSection::UpNext: return "UP NEXT";
	case DlSection::Finished: return "FINISHED";
	}
	return "";
}

Color toneColour(DlRow::Tone t) {
	switch (t) {
	case DlRow::Tone::Ok: return theme::ok;
	case DlRow::Tone::Warn: return theme::orange; // #D9600B reads on white where the lighter warn orange does not
	case DlRow::Tone::Muted: break;
	}
	return theme::textMuted;
}

class DownloadsScreen : public Screen {
public:
	bool isDownloads() const override { return true; }

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		const install::JobSnapshot& snap = app.jobs().snapshot();
		install::DlContext ctx;
		ctx.inCatalog = [&app](const std::string& slug) { return app.catalog.find(slug) != nullptr; };
		feedRate(snap, ctx);
		const std::vector<DlRow> rows = install::buildDownloadRows(snap, ctx);

		app.topBar(ui, "Downloads", install::downloadsSubtitle(snap), {TopBarAction::Downloads}); // the capsule is hidden on this screen

		// Pages: rows are laid out top to bottom; a section label is drawn before the first row of a section, on every page it appears on.
		const float top = theme::topBarH + 8, bottom = H - theme::bottomBarH - 2;
		const std::vector<size_t> starts = pageStarts(rows, bottom - top);
		const int pages = (int)starts.size();
		page_ = std::clamp(page_, 0, std::max(0, pages - 1));
		slide_ = approach(slide_, 0.0f, 18.0f, ui.dt);
		const float dx = slide_ * 60;

		std::vector<Id> acts;      // this page's action pills, top to bottom
		std::vector<Id> rowItems; // this page's failed rows (a click opens the reason)
		size_t first = 0, last = 0;
		if (rows.empty()) {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Emphasis), "Nothing here yet. Apps you download appear here.", {kSide, top, W - 2 * kSide, bottom - top}, theme::textMuted,
			            Align::Center);
		} else {
			first = starts[page_];
			last = page_ + 1 < pages ? starts[page_ + 1] : rows.size();
			ui.g.pushClip({0, top - 4, W, bottom - top + 8});
			float y = top;
			bool haveSection = false;
			DlSection cur = DlSection::Now;
			for (size_t i = first; i < last; i++) {
				const DlRow& r = rows[i];
				if (!haveSection || r.section != cur) {
					if (haveSection) y += kSecGap;
					sectionLabel(ui, kSide + dx, y + 2, sectionTitle(r.section));
					y += kHeadH;
					cur = r.section;
					haveSection = true;
				}
				const Rect card{kSide + dx, y, W - 2 * kSide, rowHeight(r)};
				drawRow(app, ui, card, r, acts, rowItems);
				y += card.h + kRowGap;
			}
			ui.g.popClip();
		}

		// The failures DRAWN on this page are seen (the top-bar capsule's warn badge goes); one on a page not shown yet stays unseen (review L2).
		app.markDownloadsSeen(install::newestFailedInRange(rows, first, last));

		// Bottom bar: Back, the page dots, Clear finished.
		drawBottomBar(ui);
		const Id backId = makeId("bottom:back");
		if (backButton(ui)) app.pop();
		const bool anyFinished = !snap.history.empty();
		const Id clearId = makeId("dl:clear");
		const Rect clearR{W - theme::margin - 180, H - theme::bottomBarH + 12, 180, 40};
		if (pillButton(ui, clearId, clearR, "Clear finished",
		               {.style = anyFinished ? Pill::Normal : Pill::Disabled, .fontSize = textsize::pt(Role::Item)}) &&
		    anyFinished) {
			app.jobs().clearFinished();
			slide_ = 0;
		}
		if (pages > 1) drawPageDots(ui, W / 2, H - theme::bottomBarH / 2.0f, pages);

		// Focus. The default is the running job's Cancel (the first action on the page), else Back; an action that vanished (a Cancel, a Remove, a
		// Clear finished) hands the D-pad focus on to the first one left instead of dropping it. Only while this layer is live: with a dialog or a
		// fade up, the screen touches neither the focus nor its memory (install::downloadsFocus, host-tested; review H1).
		const Id firstAct = acts.empty() ? backId : acts.front();
		ui.setDefaultFocus(firstAct);
		install::DlFocusIn fin;
		fin.onTop = ui.onTop();
		fin.pointerMode = ui.pointerMode();
		fin.anyActions = !acts.empty();
		fin.actionFocused = ui.focused(clearId);
		for (Id id : acts) fin.actionFocused = fin.actionFocused || ui.focused(id);
		for (Id id : rowItems) fin.actionFocused = fin.actionFocused || ui.focused(id);
		fin.hadActionFocus = hadActFocus_;
		fin.pendingFirst = pendingFocusFirst_;
		{ // the item that had focus before a dialog opened (row, pill or Back): is it focused now, is it still here
			std::vector<Id> all = acts;
			all.insert(all.end(), rowItems.begin(), rowItems.end());
			all.push_back(clearId);
			all.push_back(backId);
			for (Id id : all) {
				if (ui.focused(id)) fin.focusedId = id;
				if (id == rememberedFocus_) fin.rememberedExists = true;
			}
		}
		fin.rememberedId = rememberedFocus_;
		fin.wasOnTop = wasOnTop_;
		const install::DlFocusOut fout = install::downloadsFocus(fin);
		rememberedFocus_ = fout.rememberedId;
		wasOnTop_ = fout.wasOnTop;
		if (fout.restoreRemembered) ui.setFocus(static_cast<Id>(fout.rememberedId));
		else if (fout.focusFirst) ui.setFocus(firstAct);
		pendingFocusFirst_ = fout.pendingFirst;
		hadActFocus_ = fout.hadActionFocus;

		// Paging: the arrows in the side gutters, + / -, Left / Right past the edge, the wheel, and Down past the last action.
		const float mid = (top + bottom) / 2;
		const float aw = 40, ah = 60;
		int want = page_;
		if (page_ > 0 && arrowButton(ui, makeId("dl:prev"), {kSide / 2 + 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronLeft)) want--;
		if (page_ < pages - 1 && arrowButton(ui, makeId("dl:next"), {W - kSide / 2 - 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronRight)) want++;
		if (ui.pressed(BTN_MINUS) || (ui.unhandledNav() & BTN_LEFT) || ui.wheel() > 0) want--;
		if (ui.pressed(BTN_PLUS) || (ui.unhandledNav() & BTN_RIGHT) || ui.wheel() < 0) want++;
		if ((ui.unhandledNav() & BTN_DOWN) && page_ < pages - 1) {
			want = page_ + 1;
			pendingFocusFirst_ = true;
		}
		want = std::clamp(want, 0, std::max(0, pages - 1));
		if (want != page_) {
			slide_ = want > page_ ? 1.0f : -1.0f;
			page_ = want;
			audio::play(audio::Sfx::Page);
		}
	}

private:
	// The running download's rate, for "about 40 s left" (the same estimator and wording as Detail).
	void feedRate(const install::JobSnapshot& snap, install::DlContext& ctx) {
		const install::JobView* run = nullptr;
		for (const install::JobView& v : snap.line)
			if (!v.internal && v.state == install::JobState::Downloading && !v.cancelling) {
				run = &v;
				break;
			}
		if (!run) {
			rateJob_ = 0;
			return;
		}
		if (rateJob_ != run->id) {
			rateJob_ = run->id;
			rate_.reset();
		}
		rate_.sample(run->done, SDL_GetTicks());
		ctx.etaJob = run->id;
		ctx.etaSeconds = rate_.etaSeconds(run->done, run->total);
	}

	// Index of the first row of every page. A row starts a new page when it (and its section label, when the page has none for it yet) no longer fits.
	static std::vector<size_t> pageStarts(const std::vector<DlRow>& rows, float avail) {
		std::vector<size_t> starts{0};
		float y = 0;
		bool haveSection = false;
		DlSection cur = DlSection::Now;
		for (size_t i = 0; i < rows.size(); i++) {
			const bool head = !haveSection || rows[i].section != cur;
			const float need = (head ? (haveSection ? kSecGap : 0.0f) + kHeadH : 0.0f) + rowHeight(rows[i]);
			if (y + need > avail && y > 0) {
				starts.push_back(i);
				y = 0;
				haveSection = false;
				i--; // lay this row out again at the top of the new page
				continue;
			}
			y += need + kRowGap;
			cur = rows[i].section;
			haveSection = true;
		}
		return starts;
	}

	void drawRow(App& app, Ui& ui, Rect r, const DlRow& row, std::vector<Id>& acts, std::vector<Id>& rowItems) {
		const bool now = row.section == DlSection::Now;
		const bool failed = row.result == install::DlResult::Failed;

		// Right side: the one action pill (a labelled pill of one size for Cancel, Remove and Retry), or the green check of a finished job.
		const float right = r.right() - 12;
		float textRight = right;
		const Id actId = makeId("dl:act", (uint32_t)row.id);
		const bool hasPill = row.action != DlAction::None;
		const Rect pill{right - kPillW, r.cy() - kPillH / 2, kPillW, kPillH};
		const bool hasBadge = !hasPill && !failed && row.section == DlSection::Finished;
		const Rect badge{right - 28, r.cy() - 14, 28, 28};
		if (hasPill) textRight = pill.x - 12;
		else if (hasBadge) textRight = badge.x - 12;

		// A failed row is itself an item: a click (or A) opens the full reason. Left / Right move between it and its Retry pill. The card is drawn first
		// (the pill sits on it), so the item is registered before.
		bool clickedRow = false;
		const Id rowId = makeId("dl:row", (uint32_t)row.id);
		if (failed) {
			rowItems.push_back(rowId);
			clickedRow = ui.item(rowId, {r.x, r.y, std::max(0.0f, textRight + 6 - r.x), r.h});
		}
		drawCard(ui, r, failed ? ui.hover(rowId) : 0.0f, 12);

		bool clickedPill = false;
		if (hasPill) {
			acts.push_back(actId);
			const bool retry = row.action == DlAction::Retry;
			const Pill style = !row.actionEnabled ? Pill::Disabled : retry ? Pill::Primary : Pill::Normal;
			clickedPill = pillButton(ui, actId, pill, install::dlActionLabel(row.action),
			                         {.style = style, .icon = retry && row.actionEnabled ? std::optional<Icon>(Icon::Refresh) : std::nullopt, .fontSize = textsize::pt(Role::Body),
			                          .reportInert = !row.actionWhy.empty()});
		} else if (hasBadge) {
			drawResultBadge(ui, badge);
		}

		// The icon, found again by slug every frame (the catalog may have been replaced since the job was queued).
		const float ih = now ? 36.0f : 30.0f;
		const Rect icon{r.x + 10, r.cy() - ih / 2, ih * 128 / 48, ih};
		if (const AppEntry* a = row.slug.empty() ? nullptr : app.catalog.find(row.slug)) drawAppIcon(ui, *a, icon);
		else drawNoIcon(ui, icon);

		const float tx = icon.right() + 14;
		const float tw = std::max(0.0f, textRight - tx);
		// Increment 9: the rows are a fixed height with fixed name and status boxes.
		const Rect nameR = now ? Rect{tx, r.y + 4, tw, 22} : Rect{tx, r.y + 5, tw, 22};
		const Rect statusR = now ? Rect{tx, r.y + 24, tw, 16} : Rect{tx, r.y + 26, tw, 18};
		if (failed && !row.note.empty()) {
			// "No longer in the catalog" / "Already in line" sits at the right end of the name line: the Retry pill is greyed for that reason.
			const std::string note = fit(ui, row.id, 1, Font::Medium, textsize::pt(Role::Micro), row.note, (int)tw / 2);
			const float nw = (float)ui.t.width(Font::Medium, textsize::pt(Role::Micro), note);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Micro), note, {textRight - nw, nameR.y, nw, nameR.h}, theme::orange, Align::Right);
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Item), row.name, {nameR.x, nameR.y, std::max(0.0f, tw - nw - 10), nameR.h}, theme::text);
		} else {
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Item), row.name, nameR, theme::text);
		}
		drawStatus(ui, row, statusR);
		if (now) progressBar(ui, {tx, r.y + 43, tw, 10}, row.fraction);

		if (clickedPill) {
			if (row.action == DlAction::Retry) retryJob(app, row.id);
			else onCancelOrRemove(app, row);
		} else if (clickedRow) {
			showFailure(app, row);
		}
	}

	// `text` cut with an ellipsis to `width` px, remembered per (row, slot, width) so the measuring is done once, not every frame.
	std::string fit(Ui& ui, install::JobId id, int slot, Font font, int size, const std::string& text, int width) {
		if (fits_.size() > 200) fits_.clear();
		const uint64_t key = ((uint64_t)id << 24) ^ ((uint64_t)slot << 20) ^ (uint64_t)(uint32_t)width ^ ((uint64_t)size << 40);
		auto it = fits_.find(key);
		if (it != fits_.end() && it->second.first == text) return it->second.second;
		std::string out = ui.t.ellipsize(font, size, text, width);
		fits_[key] = {text, out};
		return out;
	}

	// Second line: the status in its colour (bold), then the muted tail, all on ONE line cut with an ellipsis (a failure's reason is a one-line summary;
	// the full text is in the dialog a click opens).
	void drawStatus(Ui& ui, const DlRow& row, Rect r) {
		const Color c = toneColour(row.tone);
		const Font f = row.tone == DlRow::Tone::Muted ? Font::Medium : Font::Bold;
		if (row.tail.empty()) {
			ui.t.drawIn(f, textsize::pt(Role::Caption), fit(ui, row.id, 2, f, textsize::pt(Role::Caption), row.status, (int)r.w), r, c);
			return;
		}
		const std::string head = fit(ui, row.id, 2, Font::Bold, textsize::pt(Role::Caption), row.status, (int)r.w);
		const float hw = (float)ui.t.width(Font::Bold, textsize::pt(Role::Caption), head);
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Caption), head, {r.x, r.y, hw + 2, r.h}, c);
		const float rest = r.w - hw - 12;
		if (rest > 30) ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), "· " + row.tail, {r.x + hw + 6, r.y, rest, r.h}, theme::textMuted);
	}

	// A job whose app is not in the catalog (any more), or has no slug: a plain tile instead of an icon.
	static void drawNoIcon(Ui& ui, Rect r) {
		const float rad = std::min(r.h * 0.22f, 10.0f);
		ui.g.fillRoundRect(r, rad, theme::panel);
		ui.g.roundRectBorder(r, rad, 1.0f, theme::border, theme::panel);
		const float s = r.h * 0.55f;
		ui.g.icon(Icon::Package, {r.cx() - s / 2, r.cy() - s / 2, s, s}, theme::muted);
	}

	static void onCancelOrRemove(App& app, const DlRow& row) {
		if (row.action == DlAction::Remove) {
			app.jobs().remove(row.id);
			return;
		}
		// Cancel. A greyed capsule (commit phase, "Cancelling…") says why when pressed; a press that raced into the commit phase gets the same answer; a job
		// that has just finished says nothing at all (its row is moving to FINISHED).
		if (row.actionEnabled && app.jobs().cancel(row.id)) return;
		std::string why = row.actionWhy;
		if (why.empty()) why = install::cancelRefusal(app.jobs().queue(), row.id, app.appsDevice());
		if (why.empty()) return;
		Dialog d;
		d.title = "Can't cancel right now";
		d.message = why;
		d.primaryIndex = 0;
		app.showDialog(std::move(d));
	}

	// A click on a failed row: why it failed, in full (the dialog wraps it), and "Try again" when the Retry pill would work.
	static void showFailure(App& app, const DlRow& row) {
		const install::FailureDialog fd = install::failureDialog(row);
		Dialog d;
		d.title = fd.title;
		d.message = fd.message;
		d.maxBodyLines = 14; // never cut
		d.cancelIndex = 0;
		d.focusIndex = 0;    // Close is the one a stray A press lands on
		if (fd.canRetry) {
			d.buttons = {"Close", "Try again"};
			d.primaryIndex = 1;
			App* a = &app; // the App outlives every screen and dialog; the screen may be gone by the time the button is pressed, so it is not captured
			const install::JobId id = row.id;
			d.onChoose = [a, id](int i) {
				if (i == 1) retryJob(*a, id);
			};
		} else {
			d.buttons = {"Close"};
			d.primaryIndex = 0;
		}
		app.showDialog(std::move(d));
	}

	// Retry of the Failed history entry `id` (a no-op when "Clear finished" took it meanwhile).
	static void retryJob(App& app, install::JobId id) {
		const install::JobView* v = nullptr;
		for (const install::JobView& h : app.jobs().snapshot().history)
			if (h.id == id) {
				v = &h;
				break;
			}
		if (!v) return;
		if (v->kind == install::JobKind::Delete) {
			// A fresh question, never the old JobSpec: the card may have changed since (App::requestDelete asks, then queues).
			App::DeleteTarget t;
			t.slug = v->slug;
			t.name = v->name;
			if (v->slug.empty()) t.dir = v->deleteDir;
			const AppEntry* a = v->slug.empty() ? nullptr : app.catalog.find(v->slug);
			t.inCatalog = a != nullptr;
			if (a && a->uncompressedSize) t.sizeText = formatSize(a->uncompressedSize);
			t.replaces = v->id;
			(void)app.requestDelete(t); // it shows its own notice when it refuses
			return;
		}
		const AppEntry* a = app.catalog.find(v->slug);
		if (!a) return; // the row's Retry was greyed for this
		std::string why;
		const install::JobKind k = v->kind == install::JobKind::Update ? install::JobKind::Update : install::JobKind::Install;
		if (!app.retryInstall(v->id, *a, &why, app.opts.testBadMd5, k)) {
			Dialog d;
			d.title = (k == install::JobKind::Update ? "Can't update " : "Can't download ") + install::shownName(a->name);
			d.message = why;
			d.primaryIndex = 0;
			app.showDialog(std::move(d));
		}
	}

	// Up to 9 dots; beyond that "Page n / N" (the lists do the same).
	void drawPageDots(Ui& ui, float cx, float cy, int pages) const {
		if (pages > 9) {
			const std::string s = "Page " + std::to_string(page_ + 1) + " / " + std::to_string(pages);
			ui.t.draw(Font::Bold, textsize::pt(Role::Item), s, cx, cy - ui.t.lineHeight(Font::Bold, textsize::pt(Role::Item)) / 2.0f, theme::textMuted, Align::Center);
			return;
		}
		const float gap = 18, x0 = cx - (pages - 1) * gap / 2;
		for (int i = 0; i < pages; i++) {
			const bool cur = i == page_;
			ui.g.circle(x0 + i * gap, cy, cur ? 5.5f : 4.0f, cur ? theme::accent : theme::border);
		}
	}

	int page_ = 0;
	float slide_ = 0;
	bool pendingFocusFirst_ = false, hadActFocus_ = false, wasOnTop_ = true;
	uint64_t rememberedFocus_ = 0; // the focused item before a dialog opened (install::downloadsFocus)
	install::JobId rateJob_ = 0;
	install::RateEstimator rate_;
	std::unordered_map<uint64_t, std::pair<std::string, std::string>> fits_; // ellipsised one-liners, see fit()
};
} // namespace

std::unique_ptr<Screen> makeDownloadsScreen() { return std::make_unique<DownloadsScreen>(); }
