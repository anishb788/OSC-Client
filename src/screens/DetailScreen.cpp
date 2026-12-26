#include <algorithm>
#include <memory>

#include "App.h"
#include "audio/Audio.h"
#include "core/Log.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "gfx/Wrap.h"
#include "install/Messages.h"
#include "install/ProgressText.h"
#include "platform/Platform.h"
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
		Rect iconCard{m, top, lw, 112};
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
		drawCaption(ui, pv, m, pr.bottom() + 6, lw);

		// Delete (Increment 12): under the primary capsule and its caption, only for an app on the apps device with no job of its own in the line
		// (a Delete job shows as the capsule above). Never the default focus; D-pad Down from the primary capsule reaches it.
		const bool cancelledAsk = app.takeDeleteCancelled();
		if (const install::InstalledApp* ia = app.installed().find(a.slug); ia && pv.kind != install::PrimaryKind::Working && pv.kind != install::PrimaryKind::Queued) {
			const float lh = captionLineH(ui);
			const float dy = pr.bottom() + 6 + lh * (float)capLines_.size() + 10;
			const Rect dr{m, dy, lw, 44};
			const Id delId = makeId("detail:delete");
			if (pillButton(ui, delId, dr, "Delete",
			               {.style = Pill::Normal, .icon = Icon::Trash, .fontSize = textsize::pt(Role::Emphasis), .iconColor = kDeleteRed, .labelColor = kDeleteRed}))
				app.requestDelete({a.slug, a.name, "", true, a.uncompressedSize ? formatSize(a.uncompressedSize) : std::string()});
			if (cancelledAsk && !ui.pointerMode()) ui.setFocus(delId); // a cancelled Delete question puts the focus back here
			float cy = dr.bottom() + 5;
			const std::string where = std::string(install::deviceId(app.appsDevice())) + ":/apps/" + (ia->facts.dirs.empty() ? ia->dir : ia->facts.dirs[0]) +
			                          (ia->facts.dirs.size() > 1 ? " +" + std::to_string(ia->facts.dirs.size() - 1) : std::string()) +
			                          (a.uncompressedSize ? " · " + formatSize(a.uncompressedSize) : std::string());
			ui.t.drawIn(Font::Medium, captionFont(), where, {m, cy, lw, lh}, theme::textMuted, Align::Center);
			cy += lh;
			if (!pv_deleteFailure_.empty()) {
				for (const std::string& ln : ui.t.wrap(Font::Medium, captionFont(), pv_deleteFailure_, (int)lw, 2)) {
					ui.t.draw(Font::Medium, captionFont(), ln, m + lw / 2, cy, theme::orange, Align::Center);
					cy += lh;
				}
			}
		}

		// Right: info and description.
		float rx = m + lw + 22, rw = W - rx - m;
		// Increment 9: fixed boxes and row steps (top + 28, + 58, 42) down the right column; the description takes what is left.
		ui.t.drawIn(Font::Bold, textsize::pt(Role::ScreenTitle), a.name, {rx, top - 2, rw, 30}, theme::text);
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Body), "by " + a.author, {rx, top + 28, rw, 20}, theme::textMuted);

		float iy = top + 58, colW = rw / 2;
		std::string version = a.version.empty() ? "—" : a.version;
		info(ui, rx, iy, colW, "Version", version);
		info(ui, rx + colW, iy, colW, "Released", formatDate(a.releaseDate));
		iy += 42;
		// Three short values share the second row, so Controllers (the longest value: "Wii Remote, Nunchuk, Classic
		// Controller") gets the whole width of the third instead of being cut off at 4:3.
		const float col3 = rw / 3;
		info(ui, rx, iy, col3, "Downloads", formatCount(a.downloads));
		info(ui, rx + col3, iy, col3, "Works on", platforms(a));
		info(ui, rx + 2 * col3, iy, col3, "Size on SD", formatSize(a.uncompressedSize));
		iy += 42;
		info(ui, rx, iy, rw, "Controllers", peripherals(a));
		iy += 46;

		// Flags (Increment 15 review): chips that flow left to right and wrap inside the right column, between the facts and the description, so they can
		// never end up behind the bottom bar however many there are (up to four: not for this console, system memory, deprecated, AI-assisted; the two
		// long ones share the first row, the two short ones the second) and the left column is free for the capsule, its caption and Delete.
		// The description panel is what gives way. A row that would leave it less than kMinBox is skipped (the confirmation dialogs carry every warning).
		{
			const float rowPitch = 26, kMinBox = 56;
			float fx = rx, fy = iy - 4;
			auto chip = [&](std::string_view label, Color c, std::optional<Icon> icon) {
				const float cw = chipWidth(ui, label, icon.has_value());
				if (fx > rx && fx + cw > rx + rw) { fx = rx; fy += rowPitch; }
				if (bottom - (fy + rowPitch + 2) < kMinBox) return;
				drawChip(ui, fx, fy, label, c, icon);
				fx += cw + 6;
				iy = std::max(iy, fy + rowPitch + 2);
			};
			if (consolerules::unsupported(a.platforms, platform::console())) chip("Not for this console", theme::warn, Icon::Warning);
			if (a.hasFlag("WRITES_TO_NAND")) chip("Changes system memory", theme::warn, Icon::Warning);
			if (a.hasFlag("DEPRECATED")) chip("Deprecated", theme::muted, std::nullopt);
			if (a.hasFlag("AI_ASSISTED")) chip("AI-assisted", theme::accentDark, std::nullopt);
		}

		// Description panel with scrolling.
		Rect box{rx, iy, rw, bottom - iy};
		ui.g.fillRoundRect(box.inset(-1), 13, theme::border.withAlpha(0.6f));
		ui.g.fillRoundRect(box, 12, theme::panel);
		const int fs = textsize::pt(Role::Body);
		float lh = (float)ui.t.lineHeight(Font::Medium, fs);
		// The wrapped lines are keyed on the entry, the width and the point size. The wrap runs a few ms per frame (the live catalog has
		// descriptions of 27 KB), so the panel fills in over a few frames instead of stalling one.
		if (!wrap_ || wrappedFor_ != &a || wrappedW != (int)box.w || wrappedPt_ != fs) {
			wrappedFor_ = &a;
			wrappedW = (int)box.w;
			wrappedPt_ = fs;
			Text* text = &ui.t;
			const std::string& src = a.longDesc.empty() ? a.shortDesc : a.longDesc;
			wrap_ = std::make_unique<textwrap::Wrapper>([text, fs](std::string_view s) { return text->width(Font::Medium, fs, s); }, src,
			                                            wrappedW - 56);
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
		int visible = std::max(1, (int)((box.h - 20) / lh));
		int maxScroll = std::max(0, (int)lines.size() - visible);
		bool canScroll = maxScroll > 0;
		if (canScroll) {
			// Horizontal capsules 32x24 (the old circles were 26 across), clear of the text column (ends 40 px in).
			const float aw = 32, ah = 24, ax = box.right() - 18 - aw / 2;
			if (scroll > 0 && arrowButton(ui, makeId("detail:up"), {ax, box.y + 20 - ah / 2, aw, ah}, Icon::ChevronUp, textsize::kIconScroll))
				scroll -= visible - 1;
			if (scroll < maxScroll &&
			    arrowButton(ui, makeId("detail:down"), {ax, box.bottom() - 20 - ah / 2, aw, ah}, Icon::ChevronDown, textsize::kIconScroll))
				scroll += visible - 1;
			scroll -= ui.wheel() * 3;
			if (ui.pressed(BTN_PLUS)) scroll += visible - 1;
			if (ui.pressed(BTN_MINUS)) scroll -= visible - 1;
			scroll = std::clamp(scroll, 0, maxScroll);
		}
		ui.g.pushClip(box.inset(4));
		for (int i = 0; i < visible + 1 && scroll + i < (int)lines.size(); i++)
			ui.t.draw(Font::Medium, fs, lines[scroll + i], box.x + 16, box.y + 10 + i * lh, theme::text);
		ui.g.popClip();
		if (canScroll) {
			// Scroll position indicator.
			float trackY = box.y + 40, trackH = box.h - 80;
			float thumbH = std::max(16.0f, trackH * visible / lines.size());
			float thumbY = trackY + (trackH - thumbH) * scroll / maxScroll;
			ui.g.fillRoundRect({box.right() - 20, trackY, 4, trackH}, 2, theme::border.withAlpha(0.6f));
			ui.g.fillRoundRect({box.right() - 20, thumbY, 4, thumbH}, 2, theme::accent);
		}

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		// The scroll hint wins over "Next in queue".
		if (canScroll) {
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), "Press + / - to scroll", {W - m - 260, H - theme::bottomBarH + 12, 260, 40}, theme::textMuted,
			            Align::Right);
		} else if (const install::JobView* next = nextInLine(app)) {
			const float x0 = m + 132 + 24, w = W - m - x0;
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), "Next in queue: " + next->name, {x0, H - theme::bottomBarH + 12, w, 40}, theme::textMuted,
			            Align::Right);
		}
	}

private:
	void info(Ui& ui, float x, float y, float w, std::string_view label, std::string_view value) {
		// Increment 9: label and value sit at fixed offsets (16).
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), label, {x, y, w - 10, 16}, theme::textMuted);
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Item), value, {x, y + 16, w - 10, 22}, theme::text);
	}

	static std::string platforms(const AppEntry& a) {
		std::string s;
		for (auto& p : a.platforms) s += (s.empty() ? "" : ", ") + platformName(p);
		return s.empty() ? "Unknown" : s;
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
		return s.empty() ? "None listed" : s;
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
				in.leftoverPath = std::string(install::deviceId(app.appsDevice())) + ":/apps/" + ia->dir;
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
	// pill would ellipsise it, and if it still does not fit the FULL label goes on top of the caption (the pill then shows it cut). Returns
	// the font size. The text is measured the way pillButton lays it out (icon, gap, label, 12 px padding each side).
	static int fitUpdateLabel(Ui& ui, install::PrimaryView& pv, float pillW) {
		auto fits = [&](int fs) { return ui.t.width(Font::Bold, fs, pv.label) + fs * 1.15f + 8 <= pillW - 24 - 6; };
		const int usual = textsize::pt(Role::Control), smaller = textsize::pt(Role::Body);
		if (fits(usual)) return usual;
		if (fits(smaller)) return smaller;
		pv.caption.insert(pv.caption.begin(), install::CaptionLine{pv.label});
		return smaller;
	}

	// The font's line height at 13 px is generous (about 20 px with the descender room); the caption sets lines 2 px tighter so five of
	// them and two rows of chips fit above the bottom bar.
	static float captionLineH(Ui& ui) { return (float)ui.t.lineHeight(Font::Medium, captionFont()) - 2; }

	// One caption line broken into screen lines: at its "\n"s, then (when a part is too wide for the column) at its " · " ("11.0 MB
	// download" over "34.0 MB on SD card"), then by word wrap, in at most `maxLines` lines.
	static std::vector<std::string> breakCaption(Ui& ui, const std::string& text, int w, int maxLines) {
		std::vector<std::string> parts, out;
		for (size_t at = 0, nl = 0; at <= text.size(); at = nl + 1) {
			nl = text.find('\n', at);
			if (nl == std::string::npos) nl = text.size();
			const std::string seg = text.substr(at, nl - at);
			if (ui.t.width(Font::Medium, captionFont(), seg) > w) {
				for (size_t b = 0, e = 0; b <= seg.size(); b = e + 4) {
					e = seg.find(" · ", b);
					if (e == std::string::npos) e = seg.size();
					parts.push_back(seg.substr(b, e - b));
					if (e == seg.size()) break;
				}
			} else {
				parts.push_back(seg);
			}
			if (nl == text.size()) break;
		}
		for (const std::string& part : parts)
			for (std::string& ln : ui.t.wrap(Font::Medium, captionFont(), part, w, std::max(1, maxLines - (int)out.size())))
				if ((int)out.size() < maxLines) out.push_back(std::move(ln));
		return out;
	}

	// The lines under the capsule, wrapped to the column in at most kCaptionMaxLines lines and kept until the PrimaryView's caption (or
	// the width) changes; the caption is quantised, so that is a few times a second at most, and a frame that changes nothing only
	// compares strings. An optional line (the "Nothing was changed" reassurance) is dropped, whole, when the reason leaves no room.
	void drawCaption(Ui& ui, const install::PrimaryView& pv, float x, float y, float w) {
		bool same = capW_ == (int)w && capPt_ == captionFont() && capView_.size() == pv.caption.size();
		for (size_t i = 0; same && i < pv.caption.size(); i++)
			same = capView_[i].warn == pv.caption[i].warn && capView_[i].optional == pv.caption[i].optional && capView_[i].text == pv.caption[i].text;
		if (!same) {
			capW_ = (int)w;
			capPt_ = captionFont();
			capView_ = pv.caption;
			capLines_.clear();
			// Required lines first (each keeps room for the required lines after it), then the optional ones that still fit whole.
			std::vector<std::vector<std::string>> broken(pv.caption.size());
			int budget = install::kCaptionMaxLines, required = 0;
			for (const install::CaptionLine& l : pv.caption) required += l.optional ? 0 : 1;
			for (size_t i = 0; i < pv.caption.size(); i++) {
				if (pv.caption[i].optional) continue;
				required--;
				broken[i] = breakCaption(ui, pv.caption[i].text, (int)w, std::max(1, budget - required));
				budget -= (int)broken[i].size();
			}
			for (size_t i = 0; i < pv.caption.size(); i++) {
				if (!pv.caption[i].optional) continue;
				std::vector<std::string> b = breakCaption(ui, pv.caption[i].text, (int)w, install::kCaptionMaxLines);
				if ((int)b.size() <= budget) {
					budget -= (int)b.size();
					broken[i] = std::move(b);
				}
			}
			for (size_t i = 0; i < pv.caption.size(); i++)
				for (std::string& ln : broken[i]) capLines_.push_back({std::move(ln), pv.caption[i].warn});
		}
		const float lh = captionLineH(ui);
		for (const auto& [text, warn] : capLines_) {
			ui.t.draw(Font::Medium, captionFont(), text, x + w / 2, y, warn ? theme::orange : theme::textMuted, Align::Center);
			y += lh;
		}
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
			notice(app, std::string(update ? "Can't update " : "Can't download ") + a.name, why);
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
	int capW_ = -1, capPt_ = 0;                             // the width and point size capLines_ was wrapped for
	std::vector<install::CaptionLine> capView_;                // the caption capLines_ was wrapped from
	std::vector<std::pair<std::string, bool>> capLines_;
	uint32_t guardSeq_ = 0;
	bool guarded_ = false;
	static constexpr Uint32 kWrapSliceMs = 6;
	std::unique_ptr<textwrap::Wrapper> wrap_;
	const AppEntry* wrappedFor_ = nullptr; // the entry, width and point size the lines belong to
	int wrappedW = -1, wrappedPt_ = 0;
	Uint32 wrapMs_ = 0;
	int wrapFrames_ = 0;
	int scroll = 0;
};
} // namespace

std::unique_ptr<Screen> makeDetailScreen(const AppEntry& app) { return std::make_unique<DetailScreen>(app); }
