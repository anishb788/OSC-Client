// SPDX-License-Identifier: GPL-3.0-or-later
// The My apps screen (M3 Increments 14 and 14a): the apps on the apps device ("Show apps on"), under two toggles, "Updates (N)" and "All installed (N)".
// Rows come from install::myAppsRows() (pure, host-tested) over the InstalledIndex; the screen keeps only the tab the user picked, the page and a few
// focus flags, never a catalog pointer: apps are found again by slug when a row is drawn or clicked, so a Refresh (which drops every screen), a finished
// job or a rescan changes nothing it has to remember. The rows are rebuilt only when the index, the catalog or the tab changed (a 300-folder card is not
// sorted every frame); they are plain copied strings.
//
// Actions: a row opens its app's Detail (where Delete lives); an Update row has an Update pill that goes through App::queueUpdate (the single-Update path:
// pre-flight, flag confirmation, copied JobSpec) and turns into the Queued / progress capsule; "Update all (N)" goes through App::queueUpdateAll (ONE
// combined confirmation when flagged apps are in the set); a "Not in catalog" row goes ONLY through App::requestDelete (all its dialogs, job-time
// re-validation). Nothing here touches the card.
#include <algorithm>
#include <memory>
#include <optional>

#include "App.h"
#include "audio/Audio.h"
#include "gfx/GlyphText.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "install/MyAppsRows.h"
#include "install/ProgressText.h"
#include "ui/Anim.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using install::MyAppsRow;
using install::MyAppsTab;
using install::MyRowKind;

constexpr float kSide = 52;          // side insets, as the lists and Downloads (the paging arrows live in the gutters)
constexpr float kToggleY = 6;        // below the top bar
constexpr float kToggleH = 32;
constexpr float kPillW = 156, kPillH = 36; // the Update pill and the Queued / progress capsule that replaces it

class MyAppsScreen : public Screen {
public:
	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		const bool hasDevice = app.hasAppsDevice();
		const install::InstalledIndex& ix = app.installed();
		refresh(app, ix);
		const install::MyAppsTab tab = install::effectiveTab(chosen_, counts_.updates);
		if (!cacheOk_ || cacheTab_ != tab) rebuild(app, ix, tab, H);

		app.topBar(ui, "My apps", install::myAppsSubtitle(ix, hasDevice, app.appsDevice()));

		// Toggles: the active one is the Selected blue pill, the other a Normal pill.
		const float ty = theme::topBarH + kToggleY;
		float tx = kSide;
		Id toggleIds[2];
		for (int i = 0; i < 2; i++) {
			const MyAppsTab t = i == 0 ? MyAppsTab::Updates : MyAppsTab::All;
			const std::string label = install::tabLabel(t, counts_);
			const float w = (float)ui.t.width(Font::Bold, textsize::pt(Role::Body), label) + 40;
			toggleIds[i] = makeId("myapps:tab", (uint32_t)i);
			if (pillButton(ui, toggleIds[i], {tx, ty, w, kToggleH}, label, {.style = t == tab ? Pill::Selected : Pill::Normal, .fontSize = textsize::pt(Role::Body)}) && t != tab) {
				chosen_ = t;
				page_ = 0;
				slide_ = 0;
				cacheOk_ = false;
			}
			tx += w + 10;
		}

		// Rows.
		const float top = ty + kToggleH + 8, bottom = H - theme::bottomBarH - 4;
		const bool heads = tab == MyAppsTab::All;
		const int pages = (int)starts_.size();
		page_ = std::clamp(page_, 0, std::max(0, pages - 1));
		slide_ = approach(slide_, 0.0f, theme::anim::kPageNudgeRate, ui.dt);
		const float dx = slide_ * theme::anim::kPageNudge;

		// The entrance waits for the rows: the first scan may still be running when the screen opens.
		if (born_ == -1 && !rows_.empty()) born_ = ui.time;
		const install::JobSnapshot& snap = app.jobs().snapshot();
		std::vector<Id> items; // this page's focusable things, for the focus memory
		Id firstRow = 0;
		if (rows_.empty()) {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Emphasis), emptyText(app, ix, tab), {kSide, top, W - 2 * kSide, 120}, theme::textMuted, Align::Center);
		} else {
			const size_t first = starts_[page_], last = page_ + 1 < pages ? starts_[page_ + 1] : rows_.size();
			ui.g.pushClip({0, top - 4, W, bottom - top + 8});
			float y = top;
			bool haveSection = false;
			MyRowKind cur = MyRowKind::Update;
			for (size_t i = first; i < last; i++) {
				const MyAppsRow& r = rows_[i];
				const PosedDraw posed(ui, ui.animate ? anim::entrance((float)(ui.time - born_), (int)(i - first)) : DrawMod{});
				if (heads && (!haveSection || r.kind != cur)) {
					if (haveSection) y += install::kSecGap;
					sectionLabel(ui, kSide + dx, y + 2, install::sectionTitle(r.kind));
					y += install::headH();
				}
				haveSection = true;
				cur = r.kind;
				const Rect card{kSide + dx, y, W - 2 * kSide, install::rowH()};
				const Id rid = drawRow(app, ui, snap, card, r, items);
				if (!firstRow) firstRow = rid;
				y += install::rowH() + install::kRowGap;
			}
			ui.g.popClip();
		}
		const std::string pageText = pages > 1 ? "Page " + std::to_string(page_ + 1) + " / " + std::to_string(pages) : std::string();
		if (!pageText.empty())
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Hint), pageText, {W - kSide - 160, ty, 160, kToggleH}, theme::textMuted, Align::Right);

		// Bottom bar: Back, the hint, Update all (N).
		drawBottomBar(ui);
		const Id backId = makeId("bottom:back");
		if (backButton(ui)) app.pop();
		items.push_back(backId);
		const std::vector<std::string> targets = hasDevice && ix.ready() ? install::updateAllTargets(updateRows(), snap) : std::vector<std::string>();
		const float hintX = theme::margin + 132 + 16;
		float hintRight = W - theme::margin;
		if (!targets.empty()) {
			const Rect ur{W - theme::margin - 176, H - theme::bottomBarH + 12, 176, 40};
			const Id uid = makeId("myapps:updateall");
			items.push_back(uid);
			if (pillButton(ui, uid, ur, install::updateAllLabel((int)targets.size()), {.style = Pill::Primary, .icon = Icon::Download, .fontSize = textsize::pt(Role::Item)}))
				(void)app.queueUpdateAll(targets);
			hintRight = ur.x - 12;
		}
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), "Select an app to see details or delete", {hintX, H - theme::bottomBarH + 12, std::max(0.0f, hintRight - hintX), 40}, theme::textMuted);

		// Focus: the first row (else the active toggle) is where the D-pad starts. After a dialog closes the item that had focus gets it back.
		ui.setDefaultFocus(firstRow ? firstRow : toggleIds[tab == MyAppsTab::Updates ? 0 : 1]);
		if (ui.onTop()) {
			if (!wasOnTop_ && !ui.pointerMode() && remembered_) {
				for (Id id : items)
					if (id == remembered_) ui.setFocus(id);
			}
			remembered_ = 0;
			for (Id id : items)
				if (ui.focused(id)) remembered_ = id;
			if (pendingFirst_ && firstRow) {
				if (!ui.pointerMode()) ui.setFocus(firstRow);
				pendingFirst_ = false;
			}
		}
		wasOnTop_ = ui.onTop();

		// Paging: the arrows in the gutters, + / -, Left / Right past the edge, the wheel, Down past the last row.
		const float mid = (top + bottom) / 2, aw = 40, ah = 60;
		int want = page_;
		if (page_ > 0 && arrowButton(ui, makeId("myapps:prev"), {kSide / 2 + 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronLeft)) want--;
		if (page_ < pages - 1 && arrowButton(ui, makeId("myapps:next"), {W - kSide / 2 - 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronRight)) want++;
		if (ui.pressed(BTN_MINUS) || (ui.unhandledNav() & BTN_LEFT) || ui.wheel() > 0) want--;
		if (ui.pressed(BTN_PLUS) || (ui.unhandledNav() & BTN_RIGHT) || ui.wheel() < 0) want++;
		if ((ui.unhandledNav() & BTN_DOWN) && page_ < pages - 1) want = page_ + 1;
		want = std::clamp(want, 0, std::max(0, pages - 1));
		if (want != page_) {
			slide_ = want > page_ ? 1.0f : -1.0f;
			pendingFirst_ = true;
			page_ = want;
			born_ = -1e9; // a page turned during the entrance ends it
			audio::play(audio::Sfx::Page);
		}
	}

private:
	// The counts follow the index (and the catalog: a re-match changes the index's revision); the rows are rebuilt only when one of them moved.
	void refresh(App& app, const install::InstalledIndex& ix) {
		const uint32_t gen = app.catalogGeneration();
		if (cacheOk_ && rev_ == ix.revision() && gen_ == gen) return;
		rev_ = ix.revision();
		gen_ = gen;
		cacheOk_ = false;
		counts_ = install::myAppsCounts(ix);
	}

	void rebuild(App& app, const install::InstalledIndex& ix, MyAppsTab tab, float H) {
		const install::CatalogLookup lookup = [&app](const std::string& slug, install::CatalogInfo& out) {
			const AppEntry* a = app.catalog.find(slug);
			if (!a) return false;
			out.name = a->name;
			out.archiveSize = a->archiveSize;
			return true;
		};
		rows_ = install::myAppsRows(tab, ix, lookup);
		cacheTab_ = tab;
		// The Update all button counts the Updates rows whatever tab is open (on All installed they are the first rows).
		updateRows_ = tab == MyAppsTab::Updates ? rows_ : install::myAppsRows(MyAppsTab::Updates, ix, lookup);
		starts_ = install::pageStarts(rows_, pageAvail(H), tab == MyAppsTab::All);
		cacheOk_ = true;
	}
	const std::vector<MyAppsRow>& updateRows() const { return updateRows_; }

	static float pageAvail(float H) { return (H - theme::bottomBarH - 4) - (theme::topBarH + kToggleY + kToggleH + 8); }

	static std::string emptyText(App& app, const install::InstalledIndex& ix, MyAppsTab tab) {
		if (!app.hasAppsDevice()) return "No SD card or USB drive found.";
		if (!ix.ready()) return "Checking your " + install::cardLabel(app.appsDevice()) + "…";
		if (tab == MyAppsTab::Updates)
			return ix.ownershipKnown() ? "Everything is up to date." : "Some folders couldn't be checked,\nso updates aren't shown.";
		return "No apps installed yet. Apps you download appear here.";
	}

	// Draws one row; returns the id of its main item. `items` collects the focusable things.
	Id drawRow(App& app, Ui& ui, const install::JobSnapshot& snap, Rect r, const MyAppsRow& row, std::vector<Id>& items) {
		const bool update = row.kind == MyRowKind::Update;
		const bool notIn = row.kind == MyRowKind::NotInCatalog;
		const AppEntry* entry = row.slug.empty() ? nullptr : app.catalog.find(row.slug); // found again by slug: nothing is kept
		const Id rowId = makeId("myapps:row:" + row.dir);

		// A job of this app in the line (Install, Update or Delete): the Update pill becomes the Queued / progress capsule.
		const install::SnapshotPick pick = row.slug.empty() ? install::SnapshotPick() : install::pickFromSnapshot(snap, row.slug);
		bool deleting = pick.in.hasActive && pick.in.active.isDelete;
		if (notIn && install::rowDeleteInLine(row, snap)) deleting = true; // by folder alone: a record-bearing row's job carries the manifest's slug

		const float right = r.right() - 12;
		const bool hasPill = update && entry;
		const Rect pill{right - kPillW, r.cy() - kPillH / 2, kPillW, kPillH};
		const float textRight = hasPill ? pill.x - 12 : right;

		const bool clickedRow = ui.item(rowId, {r.x, r.y, std::max(0.0f, textRight + 6 - r.x), r.h});
		items.push_back(rowId);
		drawCard(ui, r, ui.hover(rowId), 12, rowId);

		bool clickedPill = false;
		if (hasPill) {
			const Id actId = makeId("myapps:act:" + row.dir);
			items.push_back(actId);
			clickedPill = drawAction(ui, actId, pill, pick);
		}

		// The icon (a catalog row: the app's own; a folder nobody lists: a grey rounded square with a "?").
		const float ih = 40;
		float tx;
		if (entry) {
			const Rect icon{r.x + 10, r.cy() - ih / 2, ih * 128 / 48, ih};
			drawAppIcon(ui, *entry, icon);
			tx = icon.right() + 14;
		} else {
			const Rect q{r.x + 10, r.cy() - ih / 2, ih, ih};
			ui.g.fillRoundRect(q, 10, theme::panel);
			ui.g.roundRectBorder(q, 10, 1.0f, theme::border, theme::panel);
			ui.t.drawIn(Font::Bold, textsize::pt(Role::ScreenTitle), "?", q, theme::muted, Align::Center);
			tx = q.right() + 14;
		}
		const float tw = std::max(0.0f, textRight - tx);

		// Name, with the orange UPDATE badge after it when it fits (the name gives way; a name that would leave under 60 px keeps the whole column).
		float nameW = tw;
		const Color nameColour = notIn ? theme::textMuted : theme::text;
		if (update) {
			const float bw = textsize::box(62, 74), bh = textsize::box(18, 22);
			if (tw - bw - 8 >= 60) {
				nameW = tw - bw - 8;
				const float nx = tx + std::min((float)ui.t.width(Font::Bold, ui.t.fitPt(Font::Bold, textsize::pt(Role::Item), row.name, nameW), row.name), nameW) + 8;
				const Rect b{nx, r.y + textsize::box(8, 7), bw, bh};
				ui.g.fillRoundRect(b, 6, theme::orange);
				ui.t.drawIn(Font::Bold, textsize::pt(Role::Tiny), "UPDATE", b, theme::white, Align::Center);
			}
		}
		// The name and the second line are offsets in the row, each with a Large text value.
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Item), row.name, {tx, r.y + textsize::box(5, 4), nameW, textsize::box(22, 27)}, nameColour);

		const Rect line2{tx, r.y + textsize::box(30, 36), tw, textsize::box(18, 23)};
		if (deleting) {
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Caption), "Deleting…", line2, theme::orange);
		} else if (update) {
			// "v1.0 → v1.1 · 19.4 MB": the new version in bold.
			const std::string had = (row.installed.empty() ? std::string("unknown") : row.installed) + " → ";
			int size = textsize::pt(Role::Caption);
			// Large text: the whole line takes one size, the Normal one when only that shows it in full.
			if (textsize::large()) {
				const auto full = [&](int s) {
					return ui.t.width(Font::Medium, s, had) + ui.t.width(Font::Bold, s, row.available) + (row.sizeText.empty() ? 0 : 6 + ui.t.width(Font::Medium, s, "· " + row.sizeText));
				};
				if (full(size) > (int)line2.w && full(textsize::normalPt(size)) <= (int)line2.w) size = textsize::normalPt(size);
			}
			const float hw = (float)ui.t.width(Font::Medium, size, had);
			ui.t.drawIn(Font::Medium, size, had, {line2.x, line2.y, std::min(hw + 2, line2.w), line2.h}, theme::textMuted);
			if (line2.w - hw > 30) {
				const float vw = (float)ui.t.width(Font::Bold, size, row.available);
				ui.t.drawIn(Font::Bold, size, row.available, {line2.x + hw, line2.y, std::min(vw + 2, line2.w - hw), line2.h}, theme::text);
				if (!row.sizeText.empty() && line2.w - hw - vw > 40)
					ui.t.drawIn(Font::Medium, size, "· " + row.sizeText, {line2.x + hw + vw + 6, line2.y, line2.w - hw - vw - 6, line2.h}, theme::textMuted);
			}
		} else if (notIn) {
			std::string where = std::string(install::deviceId(app.appsDevice())) + ":/apps/" + glyphtext::shownDir(row.dir);
			if (!row.installed.empty()) where = row.installed + " · " + where;
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), where, line2, theme::textMuted);
		} else {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), row.installed.empty() ? std::string("Installed") : row.installed, line2, theme::textMuted);
		}

		// Activation. The pill wins over the row it sits on.
		if (clickedPill) {
			onPill(app, snap, row, entry, pick);
		} else if (clickedRow) {
			if (notIn) {
				if (deleting) app.openDownloads();
				else onDeleteFolder(app, row);
			} else if (entry) {
				app.push(makeDetailScreen(*entry));
			}
		}
		return rowId;
	}

	// The Update pill, or, once this app has a job in the line, the Queued pill / the progress capsule (the same item id, so the focus stays).
	bool drawAction(Ui& ui, Id id, Rect r, const install::SnapshotPick& pick) {
		if (!pick.in.hasActive) return pillButton(ui, id, r, "Update", {.style = Pill::Primary, .icon = Icon::Download, .fontSize = textsize::pt(Role::Item)});
		const install::ActiveJob& a = pick.in.active;
		if (a.state == install::JobState::Queued && !a.cancelling) {
			const std::string label = a.position >= 0 ? "Queued · " + install::ordinal(a.position + 1) : std::string("Queued");
			return pillButton(ui, id, r, label, {.fontSize = textsize::pt(Role::Hint)});
		}
		const install::PrimaryView pv = install::primaryView(pick.in);
		return progressCapsule(ui, id, r, pv.label, pv.fraction, pv.chip, textsize::pt(Role::Caption));
	}

	// The Update pill: the single-Update path (pre-flight, flag confirmation, the copied JobSpec). With a job already in line it opens Downloads instead.
	void onPill(App& app, const install::JobSnapshot&, const MyAppsRow& row, const AppEntry* entry, const install::SnapshotPick& pick) {
		if (pick.in.hasActive) {
			app.openDownloads();
			return;
		}
		if (!entry) return;
		std::string why;
		if (!app.queueUpdate(*entry, &why, app.opts.testBadMd5)) {
			Dialog d;
			d.title = "Can't update " + install::shownName(row.name);
			d.message = why;
			d.primaryIndex = 0;
			app.showDialog(std::move(d));
		}
	}

	// "Not in catalog": App::requestDelete is the one entry point (Increment 12): it checks the index, asks (the no-record dialog, Cancel focused) and
	// queues the Delete job; the job re-checks everything on the card.
	static void onDeleteFolder(App& app, const MyAppsRow& row) {
		App::DeleteTarget t;
		t.slug = "";
		t.name = row.name;
		t.dir = row.dir;
		t.inCatalog = false;
		(void)app.requestDelete(t); // it shows its own notice when it refuses
	}

	std::optional<MyAppsTab> chosen_; // the user's own pick; none = follow the count
	MyAppsTab cacheTab_ = MyAppsTab::All;
	bool cacheOk_ = false;
	uint32_t rev_ = 0, gen_ = 0;
	install::MyAppsCounts counts_;
	std::vector<MyAppsRow> rows_, updateRows_;
	std::vector<size_t> starts_{0};
	int page_ = 0;
	float slide_ = 0;
	double born_ = -1; // ui.time of the first frame with rows (the entrance); -1 = not yet
	bool pendingFirst_ = false, wasOnTop_ = true;
	Id remembered_ = 0;
};
} // namespace

std::unique_ptr<Screen> makeMyAppsScreen() { return std::make_unique<MyAppsScreen>(); }
