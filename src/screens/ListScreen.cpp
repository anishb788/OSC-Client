#include "App.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/Anim.h"
#include "ui/Paging.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
const char* sortLabel(SortMode m) {
	switch (m) {
	case SortMode::Popular: return trc("list.sort.popular");
	case SortMode::Newest: return trc("list.sort.newest");
	case SortMode::Name: return trc("list.sort.name");
	case SortMode::Relevance: return trc("list.sort.best");
	}
	return "";
}

// `source` is asked again when the browsing filter changes. Future in-session refresh: `base` and `apps` hold `const AppEntry*` into App::catalog, which is replaced
// only while the LoadingScreen is the only screen, so a Refresh destroys this screen first (see App::catalog). A
// refresh that kept the user's place would store slugs (or the category and sort mode and rebuild with
// Catalog::inCategory / search) and resolve them again after a swap, or keep a shared_ptr<const Catalog> snapshot
// alive for the screen's lifetime.
// Paged list of apps, the way the shop pages through titles.
class ListScreen : public Screen {
public:
	ListScreen(std::string title, ListSource source, std::vector<SortMode> sorts, SortMode initial, std::string empty)
		: title(std::move(title)), source(std::move(source)), sorts(std::move(sorts)), sort(initial),
		  emptyMessage(std::move(empty)) {}

	void draw(App& app, Ui& ui) override {
		float W = (float)ui.g.width(), H = (float)ui.g.height();
		const float side = 52;
		// The first draw, and again after a Catalog setting changed what browsing shows (Settings opened over this list).
		if (generation != app.catalog.viewGeneration()) {
			generation = app.catalog.viewGeneration();
			base = source(app.catalog);
			resort();
			flipDir = 0; // the page that was leaving indexed the old rows
		}
		if (born == -1) born = ui.time; // the entrance runs from the screen's first frame
		int pages = paging::pageCount((int)apps.size(), perPage());
		page = std::clamp(page, 0, pages - 1);

		const std::string sub = trf(apps.size() == 1 ? "count.app.one" : "count.app.other", {formatCount((uint32_t)apps.size())});
		app.topBar(ui, title, sub);

		// Sort pills.
		float y = theme::topBarH + 14;
		float px = side;
		// An empty list has no row 0; start the D-pad on the first sort pill (never on a top-bar capsule).
		if (apps.empty() && !sorts.empty()) ui.setDefaultFocus(makeId("list:sort", 0u));
		for (size_t i = 0; i < sorts.size(); i++) {
			const char* label = sortLabel(sorts[i]);
			float w = (float)ui.t.width(Font::Bold, textsize::pt(Role::Body), label) + 40;
			if (pillButton(ui, makeId("list:sort", (uint32_t)i), {px, y, w, 32}, label,
			               {.style = sorts[i] == sort ? Pill::Selected : Pill::Normal, .fontSize = textsize::pt(Role::Body)}) &&
			    sorts[i] != sort) {
				sort = sorts[i];
				resort();
				page = 0;
				slide = 0.0f;
				flipDir = 0;
			}
			px += w + 10;
		}

		// Rows.
		float listTop = y + 32 + 14, listBottom = H - theme::bottomBarH - 10;
		float rowGap = 8, rowH = std::floor((listBottom - listTop - rowGap * (perPage() - 1)) / perPage());
		slide = approach(slide, 0.0f, theme::anim::kPageNudgeRate, ui.dt);
		const float dx = slide * theme::anim::kPageNudge; // stays 0 with ui.animate
		const anim::PageSlide flip = anim::pageSlide((float)(ui.time - flippedAt), flipDir);
		if (flip.done) flipDir = 0;

		int first = page * perPage();
		int shown = std::min(perPage(), (int)apps.size() - first);
		if (apps.empty()) {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Emphasis), emptyMessage.empty() ? tr("list.empty") : std::string_view(emptyMessage), {side, listTop, W - 2 * side, rowH * 2}, theme::textMuted,
			            Align::Center);
		}
		ui.g.pushClip({0, listTop - 8, W, listBottom - listTop + 16});
		if (!flip.done) { // the page that is leaving: drawn only, no items
			const int was = fromPage * perPage(), n = std::min(perPage(), (int)apps.size() - was);
			const PosedDraw posed(ui, flip.out);
			for (int i = 0; i < n; i++) drawRow(app, ui, {side, listTop + i * (rowH + rowGap), W - 2 * side, rowH}, 0.0f, *apps[was + i], 0);
		}
		for (int i = 0; i < shown; i++) {
			const AppEntry& a = *apps[first + i];
			Rect r{side + dx, listTop + i * (rowH + rowGap), W - 2 * side, rowH};
			Id id = makeId("list:row", (uint32_t)i);
			if (ui.item(id, r)) app.push(makeDetailScreen(a));
			if (i == 0) ui.setDefaultFocus(id);
			// The item above is at the row's resting place; only the drawing moves.
			const PosedDraw posed(ui, !flip.done ? flip.in : ui.animate ? anim::entrance((float)(ui.time - born), i) : DrawMod{});
			drawRow(app, ui, r, ui.hover(id), a, id);
		}
		ui.g.popClip();

		// Paging: arrows, +/-, Left/Right past the edge, wheel, Down past the last row.
		float mid = (listTop + listBottom) / 2;
		int want = page;
		// Vertical capsules 40x60 in the side gutters (the old circles were 38 across): clear of the rows at x = side.
		const float aw = 40, ah = 60;
		if (page > 0 && arrowButton(ui, makeId("list:prev"), {side / 2 + 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronLeft)) want--;
		if (page < pages - 1 &&
		    arrowButton(ui, makeId("list:next"), {W - side / 2 - 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronRight))
			want++;
		if (ui.pressed(BTN_MINUS) || (ui.unhandledNav() & BTN_LEFT) || ui.wheel() > 0) want--;
		if (ui.pressed(BTN_PLUS) || (ui.unhandledNav() & BTN_RIGHT) || ui.wheel() < 0) want++;
		if ((ui.unhandledNav() & BTN_DOWN) && page < pages - 1) {
			want = page + 1;
			ui.setFocus(makeId("list:row", 0));
		}
		want = std::clamp(want, 0, pages - 1);
		if (want != page) {
			if (ui.animate) {
				// A held direction turns pages faster than they slide: those cut, so the pages do not flicker.
				flipDir = anim::turnDir((float)(ui.time - flippedAt), want > page ? 1 : -1);
				flippedAt = ui.time;
				fromPage = page;
				born = -1e9; // a page turned during the entrance ends it
			} else
				slide = want > page ? 1.0f : -1.0f;
			page = want;
			audio::play(audio::Sfx::Page);
		}

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		if (pages > 1) drawPageDots(ui, W / 2, H - theme::bottomBarH / 2.0f, pages);
	}

private:
	static int perPage() { return paging::listPerPage(); }

	// Always sort a copy of the original (relevance) order, so SortMode::Relevance can return to it.
	void resort() {
		apps = base;
		Catalog::sort(apps, sort);
	}

	void drawRow(App& app, Ui& ui, Rect r, float hov, const AppEntry& a, Id id) {
		drawCard(ui, r, hov, 12, id);
		Rect g = r.inset(-2.5f * hov);
		// The icon's size comes from the row at rest too: the placeholder draws the app's name inside the icon box at a size and width taken from it, so a
		// box that grows with the hover made a new text texture for that name on every frame of the hover animation (Increment 18 Part 4).
		const float ih = std::min(48.0f, r.h - 12);
		Rect icon{g.x + 10, g.cy() - ih / 2, ih * 128 / 48, ih};
		drawAppIcon(ui, a, icon);

		float tx = icon.right() + 16;
		float rightW = 120;
		// The width the text is cut to comes from the row at rest (r), NOT from the hover-grown g: while the pointer is on a row g grows by a few pixels over about ten
		// frames, and a name that is too long for the row would be ellipsized at a new width every frame, so each frame made new text textures (30 KB each, about
		// 2 ms each on the console) for the name and the description line. Perf=1 (PC, pointer swept over a list) listed those new strings.
		const float restTx = r.x + 10 + ih * 128 / 48 + 16;
		float textW = r.right() - restTx - rightW - 12;
		// "Installed" / "Update available" chip after the name (Increment 11), when the index knows the app; the name gives way to it, and the chip
		// always ends within the text column (tx + textW): a name too long to leave 60 px beside it keeps the whole column and the chip is left out.
		// "Update available" only for `updatable` (installable, ownership known): the same rule as the Home count; any other matched app reads
		// "Installed" (Detail shows "Can't be installed" for a non-installable one).
		float nameW = textW;
		// A "leftover" (only the user's own files are left after a partial Delete) gets no chip: the app is not installed (Detail says "Reinstall").
		if (const install::InstalledApp* ia = app.installed().find(a.slug); ia && !ia->leftover) {
			const bool upd = ia->updatable;
			const char* label = upd ? trc("list.update_available") : trc("list.installed");
			const float cw = chipWidth(ui, label, !upd);
			if (textW - cw - 8 >= 60) {
				nameW = std::min(textW, textW - cw - 8);
				const float cx = tx + std::min((float)ui.t.width(Font::Bold, ui.t.fitPt(Font::Bold, textsize::pt(Role::Emphasis), a.name, nameW), a.name), nameW) + 8;
				drawChip(ui, cx, g.y + textsize::box(6, 7), label, upd ? theme::orange : theme::ok, upd ? std::nullopt : std::optional<Icon>(Icon::Check));
			}
		}
		// The line boxes are offsets in the row, each with a Large text value (at Normal they are not line heights).
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Emphasis), a.name, {tx, g.y + textsize::box(5, 3), nameW, textsize::box(24, 30)}, theme::text);
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), a.author + "  ·  " + a.shortDesc, {tx, g.y + textsize::box(28, 36), textW, (float)ui.t.lineHeight(Font::Medium, textsize::pt(Role::Hint))}, theme::textMuted);

		float rx = g.right() - 14;
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Body), formatSize(a.archiveSize), {rx - rightW, g.y + textsize::box(6, 5), rightW, textsize::box(22, 27)}, theme::text, Align::Right);
		std::string sub = a.version.empty() ? std::string() : (a.version[0] == 'v' ? a.version : "v" + a.version);
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), sub, {rx - rightW, g.y + textsize::box(28, 36), rightW, textsize::box(20, 24)}, theme::textMuted, Align::Right);
		if (a.hasFlag("WRITES_TO_NAND")) {
			ui.g.icon(Icon::Warning, {rx - rightW - 4, g.y + 8, 16, 16}, theme::warn);
		}
	}

	void drawPageDots(Ui& ui, float cx, float cy, int pages) {
		// Up to 9 dots; beyond that show "page / pages".
		if (pages > 9) {
			const std::string s = trf("page.of", {std::to_string(page + 1), std::to_string(pages)});
			ui.t.draw(Font::Bold, textsize::pt(Role::Item), s, cx, cy - ui.t.lineHeight(Font::Bold, textsize::pt(Role::Item)) / 2.0f, theme::textMuted, Align::Center);
			return;
		}
		float gap = 18, x0 = cx - (pages - 1) * gap / 2;
		for (int i = 0; i < pages; i++) {
			bool cur = i == page;
			ui.g.circle(x0 + i * gap, cy, cur ? 5.5f : 4.0f, cur ? theme::accent : theme::border);
		}
	}

	std::string title;
	ListSource source;
	std::optional<uint32_t> generation; // the view `base` came from (empty = not asked yet)
	std::vector<const AppEntry*> base; // order as given by `source`
	std::vector<const AppEntry*> apps; // `base` sorted by `sort`
	std::vector<SortMode> sorts;
	SortMode sort;
	std::string emptyMessage;
	int page = 0;
	float slide = 0;
	double born = -1;          // ui.time of the first frame (the entrance)
	double flippedAt = -1e9;    // ui.time of the last page change,
	int flipDir = 0, fromPage = 0; // its direction (0 = none running) and the page it left
};
} // namespace

std::unique_ptr<Screen> makeListScreen(std::string title, ListSource source,
                                       std::vector<SortMode> sorts, SortMode initial, std::string emptyMessage) {
	return std::make_unique<ListScreen>(std::move(title), std::move(source), std::move(sorts), initial,
	                                    std::move(emptyMessage));
}
