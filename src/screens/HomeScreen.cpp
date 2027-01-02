#include "App.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "core/Version.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "platform/Platform.h"
#include "ui/Anim.h"
#include "ui/BarLayout.h"
#include "ui/HomeLayout.h"
#include "ui/TopBarLayout.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
class HomeScreen : public Screen {
public:
	explicit HomeScreen(std::optional<RefreshNotice> notice) : notice_(std::move(notice)) {}

	void draw(App& app, Ui& ui) override {
		app.homeShown(); // the apps-device fallback notice toast, once per session
		// A failed Refresh lands here: the dialog can't be shown before the reset (the swap drops dialogs), so
		// Home shows it once the fade-in has finished. It waits one more input-enabled frame: on the first one the
		// modal depth was still 0, so a press in that same frame could otherwise reach Home under the new dialog.
		if (notice_ && ui.inputEnabled && !app.dialogOpen() && settled_++ >= 1) {
			Dialog d;
			d.title = trc("home.refresh_failed.title");
			d.message = trf("home.refresh_failed.body", {notice_->reason, notice_->fetchedAt});
			d.primaryIndex = 0;
			app.showDialog(std::move(d));
			notice_.reset();
		}
		float W = (float)ui.g.width(), H = (float)ui.g.height();
		const float m = theme::margin;
		const homelayout::Layout L = homelayout::layout(W, H, m, theme::bottomBarH);
		auto R = [](const homelayout::Box& b) { return Rect{b.x, b.y, b.w, b.h}; };

		// Offline (a cache read because the network failed, or the offline option): the chip takes the subtitle's place
		// in the top bar. That spot is clear of the top-bar buttons (the chip is kept left of where all three would sit), of
		// the left column and of the bottom bar's hint and credit.
		const bool offline = app.catalog.offline;
		app.topBar(ui, kAppName, offline ? std::string_view() : tr("home.subtitle"));
		if (offline) drawOfflineChip(ui, W, app.catalog.fetchedAt);

		// Left column: featured app + quick actions.
		Rect feat = R(L.featured);
		// Future in-session refresh: the catalog is replaced only while the LoadingScreen is the only screen, so
		// this Home (like every holder of an AppEntry pointer) is destroyed first. `f` is only used within this
		// frame (and handed to Detail, see there), so a refresh that kept Home alive would pick up the new catalog
		// automatically; only the pushed screens keep references.
		if (const AppEntry* f = app.catalog.featured()) {
			Id id = makeId("home:featured");
			if (ui.item(id, feat)) app.push(makeDetailScreen(*f));
			drawCard(ui, feat, ui.hover(id), 16, id);
			drawFeatured(ui, feat, L.wideColumn, *f);
			ui.setDefaultFocus(id);
		}

		// Without a featured app, Search is the D-pad's starting point (never a top-bar button).
		if (!app.catalog.featured()) ui.setDefaultFocus(makeId("home:search"));
		if (pillButton(ui, makeId("home:search"), R(L.search), tr("home.search"),
		               {.style = Pill::Primary, .icon = Icon::Search, .fontSize = textsize::pt(Role::Prominent)}))
			app.push(makeSearchScreen());
		if (pillButton(ui, makeId("home:popular"), R(L.popular), tr("home.popular"), {.fontSize = textsize::pt(Role::Control)}))
			app.push(makeListScreen(trc("home.popular"), [](const Catalog& c) { return c.inCategory(""); }, kAllSorts, SortMode::Popular));
		if (pillButton(ui, makeId("home:newest"), R(L.newest), tr("home.newest"), {.fontSize = textsize::pt(Role::Control)}))
			app.push(makeListScreen(trc("home.newest"), [](const Catalog& c) { return c.inCategory(""); }, kAllSorts, SortMode::Newest));
		// "Checking..." until the apps device's first scan has answered, then "N updates" when N > 0 (Increment 11; the index is App's).
		const std::string updatesText = app.myAppsBadge();
		if (pillButton(ui, makeId("home:myapps"), R(L.myApps), tr("home.my_apps"),
		               {.icon = Icon::Package, .fontSize = textsize::pt(Role::Control), .iconColor = theme::accentDark, .leftAlign = true,
		                .padLeft = 18, .badge = updatesText}))
			app.openMyApps();

		// Right: category tiles (2 x 3).
		struct Tile { std::string name, label; };
		std::vector<Tile> tiles;
		// The grid has six slots: the first five categories, then "All apps", whatever number the API returns (the rest
		// are reachable through All apps).
		for (size_t i = 0; i < app.catalog.categories.size() && i < 5; i++)
			tiles.push_back({app.catalog.categories[i].name, categoryTitle(app.catalog.categories[i])});
		tiles.push_back({"", std::string(tr("home.all_apps"))});
		if (born_ == -1) born_ = ui.time;
		for (size_t i = 0; i < tiles.size() && i < 6; i++) {
			Rect r{L.grid.x + (i % 2) * (L.tileW + homelayout::kTileGap),
			       L.grid.y + (i / 2) * (L.tileH + homelayout::kTileGap), L.tileW, L.tileH};
			Id id = makeId("home:tile:" + tiles[i].name, (uint32_t)i);
			if (ui.item(id, r)) {
				app.push(makeListScreen(tiles[i].label, [name = tiles[i].name](const Catalog& c) { return c.inCategory(name); }, kAllSorts,
				                        SortMode::Popular));
			}
			const PosedDraw posed(ui, ui.animate ? anim::entrance((float)(ui.time - born_), (int)i) : DrawMod{});
			drawTile(app, ui, id, r, ui.hover(id), L.wideTiles, tiles[i].name, tiles[i].label);
		}

#ifdef OPENSHOP_DEBUGTOOLS
		if (ui.pressed(BTN_MINUS)) app.push(makeNetTestScreen()); // debug builds: back to the network test bench
#endif
		drawBottomBar(ui);
		float by = H - theme::bottomBarH + 12;
		ui.silenceNextActivation(); // quitPrompt() plays the HOME chime instead of the click
		bool exitClicked = pillButton(ui, makeId("home:exit"), {m, by, 120, 40}, platform::exitLabel(),
		                              {.fontSize = textsize::pt(Role::Control)});
		// Only this button and HOME (App's loop) ask to leave. B has nothing to go back to here, so Home never reads it: no
		// dialog and no sound (M5 H11).
		if (exitClicked) app.quitPrompt();

		// Bottom bar text: the credit, centred between Exit and the margin (or the music hint), and the hint
		// itself, right-aligned, only when background music exists.
		const char* hint = audio::hasMusic() ? platform::musicToggleHint() : "";
		float hintW = hint[0] ? (float)ui.t.width(Font::Medium, textsize::pt(Role::Hint), hint) : 0;
		const Rect credit = barlayout::homeCredit(W, H, m, theme::bottomBarH, hintW);
		const float left = credit.x;
		// The OSC API guidelines ask clients to credit the Open Shop Channel, the Open Shop Channel Team and Repository
		// Manager visibly. Home is the screen that is always on show (the loading screen flashes by when the catalog
		// comes from the SD cache), so all three are named here at every aspect: one line when it fits, otherwise
		// two smaller lines. The music hint (4:3 is the tight case) never gets pushed out.
		const float room = credit.w;
		const std::string_view one = tr("home.credit");
		if (ui.t.width(Font::Medium, textsize::pt(Role::Hint), one) <= room) {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), one, credit, theme::textMuted, Align::Center);
		} else {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), tr("home.credit_line1"), {left, by + textsize::box(2, 0), room, textsize::box(18, 20)}, theme::textMuted,
			            Align::Center);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), tr("home.credit_line2"), {left, by + 20, room, textsize::box(18, 20)}, theme::textMuted,
			            Align::Center);
		}
		if (hint[0]) ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), hint, barlayout::homeMusicHint(W, H, m, theme::bottomBarH, hintW), theme::textMuted, Align::Right);
	}

private:
	static void drawOfflineChip(Ui& ui, float W, int64_t fetchedAt) {
		const float x = theme::margin + ui.t.width(Font::Bold, textsize::pt(Role::ScreenTitle), kAppName) + 16;
		// The room left of the top-bar buttons, counted for all three (M3 and M4 add Downloads and Settings).
		const float right = W - theme::margin - 3 * topbar::kCapW - 2 * topbar::kGap - topbar::kTitleGap;
		// The same local date and time as the "Couldn't refresh" message (fetchedAt is a moment, not a calendar day, so
		// formatDate's UTC day would be wrong near midnight).
		std::string label = fetchedAt > 0 ? trf("home.offline_from", {formatDateTime(fetchedAt)}) : std::string(tr("home.offline_saved"));
		if (x + chipWidth(ui, label, /*hasIcon=*/true) > right) label = tr("home.offline");
		drawChip(ui, x, (theme::topBarH - 3) / 2 - 11, label, theme::warn, Icon::Warning);
	}

	std::optional<RefreshNotice> notice_;
	double born_ = -1; // ui.time of the first frame (the tiles' entrance)
	int settled_ = 0; // input-enabled frames seen while a notice waits

	// Featured card: chip, then icon + name / author side by side, then the short description on one line. The
	// narrow column (4:3, primary) uses a 96x36 icon and a 17 px name; the wide one (16:9) 128x48 and 19 px.
	void drawFeatured(Ui& ui, Rect card, bool wide, const AppEntry& f) {
		// The card and the tiles are fixed, so the name / author boxes and the tile rows are offsets, each with a Large text value.
		const float padX = wide ? 16 : 14, padY = 14;
		const float iw = wide ? 128 : 96, ih = wide ? 48 : 36, gapX = wide ? 14 : 12;
		const float chipH = textsize::box(22, 26), descH = (float)ui.t.lineHeight(Font::Medium, textsize::pt(Role::Hint));
		float free = card.h - 2 * padY - chipH - ih - descH;
		float gap = std::max(4.0f, free / 2);
		float x = card.x + padX, innerW = card.w - 2 * padX;
		drawChip(ui, x, card.y + padY, tr("home.featured_chip"), theme::accentDark);
		float ry = card.y + padY + chipH + gap;
		drawAppIcon(ui, f, {x, ry, iw, ih});
		float tx = x + iw + gapX, tw = innerW - iw - gapX;
		int nameSize = textsize::pt(wide ? Role::Prominent : Role::Control);
		ui.t.drawIn(Font::Bold, nameSize, f.name, {tx, ry + ih / 2 - textsize::box(24, 29), tw, textsize::box(24, 29)}, theme::text);
		ui.t.drawIn(Font::Medium, textsize::pt(wide ? Role::Hint : Role::Caption), trf("app.by_author", {f.author}), {tx, ry + ih / 2, tw, textsize::box(20, 24)}, theme::textMuted);
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), f.shortDesc, {x, ry + ih + gap, innerW, descH}, theme::text);
	}

	// Flat blue pictogram (with a faint drop shadow) above the name and count; on wide tiles (16:9) to their left.
	void drawTile(App& app, Ui& ui, Id id, Rect r, float hov, bool wide, const std::string& cat, const std::string& label) {
		drawCard(ui, r, hov, 16, id);
		Rect g = r.inset(-2.5f * hov);
		int n = app.catalog.count(cat);
		const std::string count = trf(n == 1 ? "count.app.one" : "count.app.other", {std::to_string(n)});
		Icon ic = categoryIcon(cat);
		float isz = ic == Icon::Grid ? 32.0f : (ic == Icon::Gamepad || ic == Icon::Sparkle) ? 38.0f : 36.0f;
		auto drawIcon = [&](Rect box) {
			Rect ir{box.cx() - isz / 2, box.cy() - isz / 2, isz, isz};
			ui.g.icon(ic, ir.offset(0, 1), Color{0, 60, 100, 46});
			ui.g.icon(ic, ir, theme::iconBlue);
		};
		// `wide` comes from the layout (homelayout::Layout::wideTiles), not from g: the hover growth must never flip it.
		// The width the labels are cut to comes from the tile at rest (r), not from g, which grows while the pointer is on the tile: a label that does not fit
		// would otherwise be ellipsized at a new width every frame, each one a new text texture (Increment 18 Part 4).
		if (wide) {
			Rect box{g.x + 16, g.cy() - 22, 44, 44};
			drawIcon(box);
			float tx = box.right() + 12;
			const float textW = r.right() - (r.x + 16 + 44 + 12) - 10;
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Emphasis), label, {tx, g.cy() - textsize::box(22, 26), textW, textsize::box(24, 28)}, theme::text);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), count, {tx, g.cy() + 1, textW, (float)ui.t.lineHeight(Font::Medium, textsize::pt(Role::Hint))}, theme::textMuted);
		} else {
			// Stacked: icon, name, count, centred vertically as a group, left-aligned at 14 px.
			const float icoH = textsize::box(38, 34), nameH = textsize::box(22, 27), countH = textsize::box(18, 23), gap = 2;
			float top = g.cy() - (icoH + gap + nameH + countH) / 2;
			drawIcon({g.x + 14, top, 38, icoH});
			float tx = g.x + 14, ty = top + icoH + gap;
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Control), label, {tx, ty, r.w - 24, nameH}, theme::text);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), count, {tx, ty + nameH, r.w - 24, countH}, theme::textMuted);
		}
	}
};
} // namespace

std::unique_ptr<Screen> makeHomeScreen(std::optional<RefreshNotice> notice) {
	return std::make_unique<HomeScreen>(std::move(notice));
}
