#include <algorithm>
#include <memory>

#include "App.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "gfx/GlyphText.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "gfx/Wrap.h"
#include "install/Messages.h"
#include "install/ProgressText.h"
#include "platform/Platform.h"
#include "ui/BarLayout.h"
#include "ui/DetailFocus.h"
#include "ui/DetailLayout.h"
#include "ui/ScrollPane.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
// Future in-session refresh: this screen holds a `const AppEntry&` into App::catalog, valid because the catalog
// is replaced only while the LoadingScreen is the only screen, so a Refresh destroys this screen first (see
// App::catalog). A refresh that kept the user's place would store the slug instead, re-resolve it with
// `app.catalog.find(slug)` at the top of every draw() and pop() if it is gone (or hold a shared_ptr<const Catalog>
// snapshot taken when the screen was created).
class DetailScreen : public Screen {
public:
	explicit DetailScreen(const AppEntry& a) : app_(a) {}

	void draw(App& app, Ui& ui) override {
		float W = (float)ui.g.width(), H = (float)ui.g.height();
		const float m = theme::margin;
		const AppEntry& a = resolve(app);
		float top = theme::topBarH + 16, bottom = H - theme::bottomBarH - 14;

		app.topBar(ui, a.name, app.catalog.categoryDisplay(a.category));

		// Left: icon + download.
		float lw = std::round(W * 0.34f);
		// Large text: a shorter icon card, leaving the taller captions and the Delete block more room. When even that is not enough, the block under
		// the capsule is drawn at Normal size (detaillayout::layoutBlock).
		Rect iconCard{m, top, lw, textsize::box(112, 96)};
		drawCard(ui, iconCard, 0, 16);
		float iw = std::min(lw - 28, 224.0f);
		drawAppIcon(ui, a, {iconCard.cx() - iw / 2, iconCard.cy() - iw * 48 / 256, iw, iw * 48 / 128});

		// The primary action area. ONE item id for every state (Download, Can't be installed, Queued, the progress capsule, Try again,
		// Installed), so D-pad focus stays on it however the job changes underneath. It reads only Jobs::snapshot() (plain values).
		install::PrimaryView pv = buildView(app, a);
		const Rect pr{m, iconCard.bottom() + 16, lw, 54};
		const Id dlId = makeId("detail:download");
		// "Download anyway" (Increment 15) is longer than the pill's room at the usual 20 px, so it is set at 16.
		const int updateFont = pv.kind == install::PrimaryKind::Update ? fitUpdateLabel(ui, pv, pr.w) : pv.kind == install::PrimaryKind::Download && pv.anyway ? textsize::pt(Role::Item) : textsize::pt(Role::Control);
		const bool activated = drawPrimary(ui, dlId, pr, pv, app.jobs().snapshot().seq, updateFont);
		ui.setDefaultFocus(dlId);
		if (activated) onPrimary(app, a, pv.kind);
		// Delete (Increment 12): under the primary capsule and its caption, only for an app on the apps device with no job of its own in the line
		// (a Delete job shows as the capsule above). Never the default focus; D-pad Down from the primary capsule reaches it.
		const bool cancelledAsk = app.takeDeleteCancelled();
		const install::InstalledApp* ia = app.installed().find(a.slug);
		const bool hasDelete = ia && pv.kind != install::PrimaryKind::Working && pv.kind != install::PrimaryKind::Queued;
		const detaillayout::Block& block = captionBlock(ui, pv, hasDelete, pr.bottom() + 6, lw, bottom, H - theme::bottomBarH);
		float cy = pr.bottom() + 6;
		for (const auto& [text, warn] : block.lines) {
			ui.t.draw(Font::Medium, block.pt, text, m + lw / 2, cy, warn ? theme::orange : theme::textMuted, Align::Center);
			cy += block.lineH;
		}
		if (hasDelete) {
			const Rect dr{m, block.deleteY, lw, block.deleteH};
			const Id delId = makeId("detail:delete");
			if (pillButton(ui, delId, dr, tr("detail.delete"),
			               {.style = Pill::Normal, .icon = Icon::Trash, .fontSize = textsize::pt(Role::Emphasis), .iconColor = kDeleteRed, .labelColor = kDeleteRed}))
				app.requestDelete({a.slug, a.name, "", true, a.uncompressedSize ? formatSize(a.uncompressedSize) : std::string()});
			if (cancelledAsk && !ui.pointerMode()) ui.setFocus(delId); // a cancelled Delete question puts the focus back here
			const std::string where = std::string(install::deviceId(app.appsDevice())) + ":/apps/" + glyphtext::shownDir(ia->facts.dirs.empty() ? ia->dir : ia->facts.dirs[0]) +
			                          (ia->facts.dirs.size() > 1 ? " +" + std::to_string(ia->facts.dirs.size() - 1) : std::string()) +
			                          (a.uncompressedSize ? " · " + formatSize(a.uncompressedSize) : std::string());
			const Rect wr{m, block.whereY, lw, block.lineH};
			if (textsize::large() && block.pt == textsize::normalPt(captionFont())) {
				// Already at Normal size: cut, never shrunk again by drawIn's own fitting.
				ui.t.draw(Font::Medium, block.pt, ui.t.ellipsize(Font::Medium, block.pt, where, (int)lw), wr.cx(),
				          wr.cy() - ui.t.lineHeight(Font::Medium, block.pt) / 2.0f, theme::textMuted, Align::Center);
			} else {
				ui.t.drawIn(Font::Medium, block.pt, where, wr, theme::textMuted, Align::Center);
			}
			float fy = block.failureY;
			for (const std::string& ln : block.failure) {
				ui.t.draw(Font::Medium, block.pt, ln, m + lw / 2, fy, theme::orange, Align::Center);
				fy += block.lineH;
			}
		}

		// Right: info and description.
		float rx = m + lw + 22, rw = W - rx - m;
		// Fixed boxes and row steps down the right column, each with a Large text value; the description takes what is left.
		ui.t.drawIn(Font::Bold, textsize::pt(Role::ScreenTitle), a.name, {rx, top - textsize::box(2, 4), rw, textsize::box(30, 36)}, theme::text);
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Body), trf("app.by_author", {a.author}), {rx, top + textsize::box(28, 31), rw, textsize::box(20, 24)}, theme::textMuted);

		float iy = top + textsize::box(58, 60), colW = rw / 2;
		std::string version = a.version.empty() ? "—" : a.version;
		info(ui, rx, iy, colW, tr("detail.version"), version);
		info(ui, rx + colW, iy, colW, tr("detail.released"), formatDate(a.releaseDate));
		iy += textsize::box(42, 46);
		// Three short values share the second row, so Controllers (the longest value: "Wii Remote, Nunchuk, Classic
		// Controller") gets the whole width of the third instead of being cut off at 4:3.
		const float col3 = rw / 3;
		info(ui, rx, iy, col3, tr("detail.downloads"), formatCount(a.downloads));
		info(ui, rx + col3, iy, col3, tr("detail.works_on"), platforms(a));
		info(ui, rx + 2 * col3, iy, col3, tr("detail.size_on_sd"), formatSize(a.uncompressedSize));
		iy += textsize::box(42, 46);
		info(ui, rx, iy, rw, tr("detail.controllers"), peripherals(a));
		iy += textsize::box(46, 50);

		// Flags (Increment 15 review): chips that flow left to right and wrap inside the right column, between the facts and the description, so they can
		// never end up behind the bottom bar however many there are (up to four: not for this console, system memory, deprecated, AI-assisted; the two
		// long ones share the first row, the two short ones the second) and the left column is free for the capsule, its caption and Delete.
		// The description panel is what gives way. With Large text, chips that would not all fit are drawn at Normal size.
		{
			struct Flag { std::string_view label; Color c; std::optional<Icon> icon; };
			std::vector<Flag> flags;
			if (consolerules::unsupported(a.platforms, platform::console())) flags.push_back({tr("detail.not_for_console"), theme::warn, Icon::Warning});
			if (a.hasFlag("WRITES_TO_NAND")) flags.push_back({tr("detail.system_memory"), theme::warn, Icon::Warning});
			if (a.hasFlag("DEPRECATED")) flags.push_back({tr("detail.deprecated"), theme::muted, std::nullopt});
			if (a.hasFlag("AI_ASSISTED")) flags.push_back({tr("detail.ai_assisted"), theme::accentDark, std::nullopt});
			if (!flags.empty()) {
				std::vector<float> wide, narrow;
				for (const Flag& f : flags) {
					wide.push_back(chipWidth(ui, f.label, f.icon.has_value()));
					narrow.push_back(chipWidth(ui, f.label, f.icon.has_value(), textsize::large()));
				}
				const detaillayout::Chips chips = detaillayout::layoutChips(wide, narrow, rx, rw, iy, bottom, textsize::large());
				for (size_t i = 0; i < chips.at.size(); i++)
					drawChip(ui, chips.at[i].first, chips.at[i].second, flags[i].label, flags[i].c, flags[i].icon, chips.normalSize);
				iy = chips.end;
			}
		}

		// Description panel with scrolling. With the D-pad it is a focus target of its own when it scrolls (M5 H5b): Right from the primary capsule or
		// Delete reaches it, Up / Down scroll it (a fresh press leaves it at its ends), Left goes back (ui/DetailFocus.h). The pointer uses its bar, so it is not a pointer target.
		Rect box{rx, iy, rw, bottom - iy};
		const Id panelId = makeId("detail:text"), barId = makeId("detail:bar");
		const float focusHov = ui.pointerMode() ? 0.0f : ui.hover(panelId);
		// Focused, it takes a card's highlight (drawCard): an accent glow round a 3 px accent border.
		if (focusHov > 0.01f) ui.g.fillRoundRect(box.inset(-1 - 5 * focusHov), 13 + 5 * focusHov, theme::accent.withAlpha(0.28f * focusHov));
		ui.g.fillRoundRect(box.inset(-1 - 2 * focusHov), 13 + 2 * focusHov, lerp(theme::border.withAlpha(0.6f), theme::accent, focusHov));
		ui.g.fillRoundRect(box, 12, theme::panel);
		const int fs = textsize::pt(Role::Body);
		float lh = (float)ui.t.lineHeight(Font::Medium, fs);
		// The wrapped lines are keyed on the entry, the width and the point size. The wrap runs a few ms per frame (the live catalog has
		// descriptions of 27 KB), so the panel fills in over a few frames instead of stalling one.
		if (!wrap_ || wrappedFor_ != &a || wrappedW != (int)box.w || wrappedPt_ != fs) {
			wrappedFor_ = &a;
			wrappedW = (int)box.w;
			wrappedPt_ = fs;
			scroll_.reset();
			Text* text = &ui.t;
			const std::string& src = a.longDesc.empty() ? a.shortDesc : a.longDesc;
			wrap_ = std::make_unique<textwrap::Wrapper>([text, fs](std::string_view s) { return text->width(Font::Medium, fs, s); }, src,
			                                            wrappedW - 56, 0, textsize::large() || text->mixed(Font::Medium, fs, src));
			wrapMs_ = 0;
			wrapFrames_ = 0;
		}
		if (!wrap_->done()) {
			const Uint32 t0 = SDL_GetTicks();
			wrap_->step([t0] { return SDL_GetTicks() - t0 >= kWrapSliceMs; });
			wrapMs_ += SDL_GetTicks() - t0;
			wrapFrames_++;
			if (wrap_->done())
				LOG("Detail: wrapped %d bytes into %d lines in %u ms over %d frame(s)", (int)(a.longDesc.empty() ? a.shortDesc : a.longDesc).size(),
				    (int)wrap_->lines().size(), (unsigned)wrapMs_, wrapFrames_);
		}
		const std::vector<std::string>& lines = wrap_->lines();
		const float contentH = detaillayout::descriptionHeight((int)lines.size(), lh, box.h);
		const float maxScroll = contentH - box.h;
		const bool canScroll = maxScroll > 0;
		if (canScroll) {
			ui.silenceNextActivation(); // A on the panel does nothing, so it makes no click
			ui.item(panelId, box, ui.pointerMode() ? Rect{} : box);
			ui.noteRing(panelId, box, 12);
			scroll_.barInput(ui, barId, box, box.h, contentH, scrollpane::pageStep(box.h, lh));
		}
		const float scroll = scroll_.update(ui, maxScroll, box.h, lh, ui.focused(panelId));
		if (canScroll) focus_.link(ui, panelId, dlId, hasDelete ? makeId("detail:delete") : 0, scroll_.target, maxScroll);
		ui.g.pushClip(box.inset(4));
		for (int i = std::max(0, (int)((scroll - 10) / lh)); i < (int)lines.size() && box.y + 10 + i * lh - scroll < box.bottom() - 4; i++)
			ui.t.draw(Font::Medium, fs, lines[i], box.x + 16, box.y + 10 + i * lh - scroll, theme::text);
		ui.g.popClip();
		if (canScroll) scrollpane::drawBar(ui, barId, box, scroll, box.h, contentH);

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		// The scroll hint wins over "Next in queue".
		if (canScroll) {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), tr("detail.scroll_hint"), barlayout::rightHint(W, H, m, theme::bottomBarH, barlayout::kDetailHintW), theme::textMuted,
			            Align::Right);
		} else if (const install::JobView* next = nextInLine(app)) {
			const float x0 = m + 132 + 24, w = W - m - x0;
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), trf("detail.next_in_queue", {glyphtext::shownDir(next->name)}), {x0, H - theme::bottomBarH + 12, w, 40}, theme::textMuted,
			            Align::Right);
		}
	}

private:
	void info(Ui& ui, float x, float y, float w, std::string_view label, std::string_view value) {
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), label, {x, y, w - 10, textsize::box(16, 19)}, theme::textMuted);
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Item), value, {x, y + textsize::box(16, 18), w - 10, textsize::box(22, 27)}, theme::text);
	}

	static std::string platforms(const AppEntry& a) {
		std::string s;
		for (auto& p : a.platforms) s += (s.empty() ? "" : ", ") + platformName(p);
		return s.empty() ? std::string(tr("detail.platforms_unknown")) : s;
	}

	static std::string peripherals(const AppEntry& a) {
		// Collapse duplicates ("wii_remote" x4 means up to four remotes).
		std::string s;
		std::vector<std::string> seen;
		for (auto& p : a.peripherals) {
			if (std::find(seen.begin(), seen.end(), p) != seen.end()) continue;
			seen.push_back(p);
			int n = (int)std::count(a.peripherals.begin(), a.peripherals.end(), p);
			s += (s.empty() ? "" : ", ") + (n > 1 ? std::to_string(n) + "× " : "") + peripheralName(p);
		}
		return s.empty() ? std::string(tr("detail.no_controllers")) : s;
	}

	// ---- the primary action area (Increment 9) ----

	// The first queued user job: what the bottom bar names. Reads the snapshot only.
	static const install::JobView* nextInLine(App& app) {
		const install::JobSnapshot& snap = app.jobs().snapshot();
		if (!snap.next) return nullptr;
		for (const install::JobView& v : snap.line)
			if (v.id == snap.next && !v.internal) return &v;
		return nullptr;
	}

	// The entry to draw and act on: looked up by slug in the CURRENT catalog, with the one this screen was opened with (app_) as the
	// fallback. Today the two are the same object and the fallback is never used: the catalog is replaced only while the LoadingScreen
	// is the only screen, so a Refresh destroys this screen first, and "No longer in the catalog" (PrimaryInput::inCatalog) cannot
	// be reached from the UI yet. When a refresh that keeps the user's place arrives (see the note at the top), this is where the
	// screen starts following the new entry, and a slug that left the catalog disables Try again.
	const AppEntry& resolve(App& app) const {
		const AppEntry* e = app.catalog.find(app_.slug);
		return e ? *e : app_;
	}

	// This app's job in the line, or its latest history entry, from the snapshot (install::pickFromSnapshot), then the view of both.
	install::PrimaryView buildView(App& app, const AppEntry& a) {
		const install::SnapshotPick pick = install::pickFromSnapshot(app.jobs().snapshot(), a.slug);
		install::PrimaryInput in = pick.in;
		in.refusal = a.installRefusal();
		in.archiveSize = a.archiveSize;
		in.uncompressedSize = a.uncompressedSize;
		in.device = app.appsDevice();
		in.inCatalog = app.catalog.find(a.slug) != nullptr;
		in.unsupportedConsole = consolerules::unsupported(a.platforms, platform::console());
		// What the InstalledIndex says about this app on the apps device (Increment 11). A matched app is "Installed" (Current) unless it has a
		// different catalog version AND the card's ownership is known: after a truncated or failed scan the index may be incomplete, so no update
		// is offered (the same rule as InstalledApp::updatable). An app that cannot be installed keeps primaryView's "Can't be installed" over
		// an Update, the same precedence the list chip and the Home count follow (they use `updatable`, which is false for it).
		const install::InstalledIndex& ix = app.installed();
		if (const install::InstalledApp* ia = ix.find(a.slug)) {
			if (ia->leftover) { // only the user's own files are left in the folder (a partial Delete): not installed, so no Update; Reinstall
				in.index = install::PrimaryInput::Index::Leftover;
				in.leftoverPath = std::string(install::deviceId(app.appsDevice())) + ":/apps/" + glyphtext::shownDir(ia->dir);
			} else {
				in.index = ia->status == install::AppStatus::UpdateAvailable && ix.ownershipKnown() ? install::PrimaryInput::Index::UpdateAvailable
				                                                                                    : install::PrimaryInput::Index::Current;
			}
			in.installedVersion = ia->version;
			in.catalogVersion = a.version;
		} else {
			in.checking = ix.state() == install::InstalledIndex::State::Scanning; // the first answer is still out: no Download yet
		}
		failedId_ = pick.failedId;
		pv_deleteFailure_ = pick.in.deleteFailure;
		if (pick.activeId) {
			if (rateJob_ != pick.activeId) { rateJob_ = pick.activeId; rate_.reset(); }
			if (in.active.state == install::JobState::Downloading) {
				rate_.sample(in.active.done, SDL_GetTicks());
				in.active.etaSeconds = rate_.etaSeconds(in.active.done, in.active.total);
			}
		} else {
			rateJob_ = 0;
		}
		return install::primaryView(in);
	}

	// Draws the capsule for the state; true when it was activated (and the click was not swallowed by the same-frame guard).
	bool drawPrimary(Ui& ui, Id id, Rect r, const install::PrimaryView& pv, uint32_t snapSeq, int updateFont) {
		bool clicked = false;
		switch (pv.kind) {
		case install::PrimaryKind::Download:
			clicked = pillButton(ui, id, r, pv.label, {.style = Pill::Primary, .icon = Icon::Download, .fontSize = pv.anyway ? updateFont : textsize::pt(Role::Action)});
			break;
		case install::PrimaryKind::Failed:
			clicked = pillButton(ui, id, r, pv.label,
			                     {.style = pv.enabled ? Pill::Primary : Pill::Disabled, .icon = pv.enabled ? std::optional<Icon>(Icon::Refresh) : std::nullopt,
			                      .fontSize = textsize::pt(Role::Action)});
			break;
		case install::PrimaryKind::Queued: clicked = pillButton(ui, id, r, pv.label, {.fontSize = textsize::pt(Role::Emphasis)}); break;
		case install::PrimaryKind::Working: clicked = progressCapsule(ui, id, r, pv.label, pv.fraction, pv.chip, textsize::pt(Role::Item)); break;
		case install::PrimaryKind::Update:
			clicked = pillButton(ui, id, r, pv.label, {.style = Pill::Primary, .icon = Icon::Download, .fontSize = updateFont});
			break;
		case install::PrimaryKind::Reinstall:
			clicked = pillButton(ui, id, r, pv.label, {.style = Pill::Primary, .icon = Icon::Refresh, .fontSize = textsize::pt(Role::Action)});
			break;
		case install::PrimaryKind::Installed:
			clicked = pillButton(ui, id, r, pv.label, {.style = Pill::Installed, .icon = Icon::Check, .fontSize = textsize::pt(Role::Emphasis)});
			break;
		case install::PrimaryKind::CantInstall:
		case install::PrimaryKind::Checking: clicked = pillButton(ui, id, r, pv.label, {.style = Pill::Disabled, .fontSize = textsize::pt(Role::Emphasis)}); break;
		}
		if (!clicked) return false;
		// A click queues a job, and the snapshot only shows it from the next frame on; ignore a second activation until then.
		return !(guarded_ && guardSeq_ == snapSeq);
	}

	void onPrimary(App& app, const AppEntry& a, install::PrimaryKind kind) {
		switch (kind) {
		case install::PrimaryKind::Download:
		case install::PrimaryKind::Reinstall: queue(app, a, 0); break; // Reinstall is the normal install: it updates over the folder named like the app and keeps the extra files
		case install::PrimaryKind::Update: queue(app, a, 0, /*update=*/true); break;
		case install::PrimaryKind::Failed: queue(app, a, failedId_); break; // Try again replaces the Failed entry shown
		case install::PrimaryKind::Queued:
		case install::PrimaryKind::Working: app.openDownloads(); break; // the Downloads screen (Increment 13) shows the line
		case install::PrimaryKind::CantInstall:
		case install::PrimaryKind::Checking:
		case install::PrimaryKind::Installed: break;
		}
	}

	// The Update label ("Update to v1.2.3-long-name") at the usual 17 px; when it does not fit the pill, one step smaller (15 px) before the
	// pill would ellipsise it, and if it still does not fit the FULL label goes on top of the caption (the pill then shows it cut; not under a failed delete). Returns
	// the font size. The text is measured the way pillButton lays it out (icon, gap, label, 12 px padding each side).
	int fitUpdateLabel(Ui& ui, install::PrimaryView& pv, float pillW) {
		auto fits = [&](int fs) { return ui.t.width(Font::Bold, fs, pv.label) + fs * 1.15f + 8 <= pillW - 24 - 6; };
		bool toCaption = false;
		const int pt = detaillayout::updateLabelPt(fits, textsize::pt(Role::Control), textsize::pt(Role::Body), textsize::large(), toCaption);
		if (toCaption) detaillayout::addLabelLine(pv.caption, pv.label, !pv_deleteFailure_.empty());
		return pt;
	}

	// The caption under the capsule and the Delete block's places, kept until what they were laid out from changes (the caption is
	// quantised, so that is a few times a second at most, and a frame that changes nothing only compares). The font's line height at 13 px
	// is generous (about 20 px with the descender room); the caption sets lines 2 px tighter so five of them and two rows of chips fit
	// above the bottom bar.
	const detaillayout::Block& captionBlock(Ui& ui, const install::PrimaryView& pv, bool hasDelete, float capTop, float w, float bottom, float barTop) {
		bool same = blockIn_.pt == captionFont() && blockIn_.colW == (int)w && blockIn_.hasDelete == hasDelete && blockIn_.deleteFailure == pv_deleteFailure_ &&
		            blockIn_.capTop == capTop && blockIn_.caption.size() == pv.caption.size();
		for (size_t i = 0; same && i < pv.caption.size(); i++)
			same = blockIn_.caption[i].warn == pv.caption[i].warn && blockIn_.caption[i].optional == pv.caption[i].optional && blockIn_.caption[i].text == pv.caption[i].text;
		if (!same) {
			blockIn_ = {pv.caption, hasDelete, pv_deleteFailure_, (int)w, capTop, bottom, barTop, textsize::normalPt(captionFont()), captionFont()};
			Text* text = &ui.t;
			const detaillayout::Measure measure{
			    [text](int pt, std::string_view s) { return text->width(Font::Medium, pt, s); },
			    [text](int pt) { return (float)text->lineHeight(Font::Medium, pt) - 2; },
			    [text](int pt, std::string_view s, int width, int maxLines, bool whole) { return text->wrap(Font::Medium, pt, s, width, maxLines, whole); }};
			block_ = detaillayout::layoutBlock(blockIn_, measure);
		}
		return block_;
	}

	void notice(App& app, std::string title, std::string message) {
		Dialog d;
		d.title = std::move(title);
		d.message = std::move(message);
		d.primaryIndex = 0;
		app.showDialog(std::move(d));
	}

	// Download (retryOf 0) and Try again (the Failed entry's id). App::queueInstallImpl is the one gate (pre-flight, then the flag confirm dialog); a refusal
	// opens a notice titled for the app.
	void queue(App& app, const AppEntry& a, install::JobId retryOf, bool update = false) {
		std::string why;
		const bool ok = retryOf ? app.retryInstall(retryOf, a, &why, app.opts.testBadMd5)
		                        : update ? app.queueUpdate(a, &why, app.opts.testBadMd5) : app.queueInstall(a, &why, app.opts.testBadMd5);
		if (!ok) {
			notice(app, trf(update ? "app.cant_update_named" : "app.cant_download_named", {a.name}), why);
			return;
		}
		guardSeq_ = app.jobs().snapshot().seq;
		guarded_ = true;
	}

	static constexpr Color kDeleteRed{180, 35, 24}; // #B42318
	std::string pv_deleteFailure_;                  // the reason of this app's latest Failed Delete (shown under the Delete pill)
	const AppEntry& app_;
	// The primary area's per-screen state: the Failed entry Try again replaces, the download rate (for the time left), the wrapped
	// caption, and the snapshot a click queued a job at (a second click before the snapshot shows the job does nothing).
	install::JobId failedId_ = 0, rateJob_ = 0;
	install::RateEstimator rate_;
	static int captionFont() { return textsize::pt(textsize::Role::Caption); }
	detaillayout::BlockInput blockIn_; // what block_ was laid out from
	detaillayout::Block block_;
	uint32_t guardSeq_ = 0;
	bool guarded_ = false;
	static constexpr Uint32 kWrapSliceMs = 6;
	std::unique_ptr<textwrap::Wrapper> wrap_;
	const AppEntry* wrappedFor_ = nullptr; // the entry, width and point size the lines belong to
	int wrappedW = -1, wrappedPt_ = 0;
	Uint32 wrapMs_ = 0;
	int wrapFrames_ = 0;
	scrollpane::State scroll_; // the description's
	detailfocus::Description focus_;
};
} // namespace

std::unique_ptr<Screen> makeDetailScreen(const AppEntry& app) { return std::make_unique<DetailScreen>(app); }
