// SPDX-License-Identifier: GPL-3.0-or-later
// The Settings screen (M4 Increment 4b), opened from the top bar's gear capsule (App::openSettings). The rows are plain data (ui/SettingsRows.h) laid
// out by the pure layout code and drawn by settingRow, so a later setting (Help, Credits, the debug overlay, ...) is one more entry in rows_ and no
// change to the drawing code. Today: Music (opens the player), Show apps on (applies at once), Check downloads (turning it off asks first), Text size
// (applies on the next start), the two Catalog filters (applied on leaving), Debug overlay (applies at once), Reset to defaults (asks first), Help and Credits. Arrows in the right margin
// scroll the list for a pointer. Leaving the screen
// saves settings.ini through App::saveSettings(), which writes only when something changed.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "App.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "core/Version.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/SettingsRows.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using namespace settingsrows;

class SettingsScreen : public Screen {
public:
	SettingsScreen(App& app, SettingsStart start) : start_(start) {
		rows_.push_back(makeMusicRow({
			[] { return audio::hasMusic(); },
			[] { return audio::musicEnabled(); },
			[] { return audio::nowPlaying(); },
			[&app] { app.push(makeMusicScreen(app)); },
		}));
		rows_.push_back(makeAppsDeviceRow({
			[&app] {
				AppsDeviceView v;
				v.resolved = app.appsDevice() == install::Device::Sd ? AppsDev::Sd : app.appsDevice() == install::Device::Usb ? AppsDev::Usb : AppsDev::None;
				v.sdMounted = app.appsSdMounted();
				v.usbMounted = app.appsUsbMounted();
				v.busy = app.jobsBusy();
				v.notSaved = app.appsDeviceSaveFailed();
				return v;
			},
			[&app](AppsDev to) {
				// Applies at once: App::setAppsDevice() saves settings.ini and starts the re-scan (Home's My apps reads "Checking..." until it ends).
				std::string why;
				const auto r = app.setAppsDevice(to == AppsDev::Usb ? install::Device::Usb : install::Device::Sd, &why);
				if (r == install::AppsDeviceSetting::SetResult::Refused) audio::play(audio::Sfx::Error);
			},
		}));
		rows_.push_back(makeCheckDownloadsRow({
			[&app] { return app.settings().checkDownloads; },
			[&app] { app.setCheckDownloads(true); },
			[this, &app] { askCheckDownloadsOff(app); },
		}));
		rows_.push_back(makeTextSizeRow({
			[&app] { return app.settings().largeText; },
			[&app](bool on) { app.setLargeText(on); }, // saved on leaving; the size on screen changes on the next start
		}));
		rows_.push_back(makeShowDeprecatedRow({
			[&app] { return app.settings().showDeprecated; },
			[&app](bool on) { app.setShowDeprecated(on); },
		}));
		rows_.push_back(makeShowUnsupportedRow({
			[&app] { return app.settings().showUnsupported; },
			[&app](bool on) { app.setShowUnsupported(on); },
		}));
		rows_.push_back(makeDebugOverlayRow({
			[&app] { return app.settings().debugOverlay; },
			[&app](bool on) { app.setDebugOverlay(on); },
		}));
		rows_.push_back(makeResetRow([this, &app] { askReset(app); }));
		rows_.push_back(makeHelpRow([&app] { app.push(makeHelpScreen()); })); // pushing Help does not save; Back from Settings does
		rows_.push_back(makeCreditsRow([&app] { app.push(makeCreditsScreen()); })); // likewise; Info now has two rows, so the "INFO" heading shows
	}

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		drawTopBar(ui, tr("settings.title")); // no subtitle and no capsules

		// Rows, clipped to the band between the bars. With Large text a subtitle may take three lines, and its row is then taller.
		if (textsize::large())
			for (SettingRow& r : rows_) r.subtitleLines = settingRowSubtitleLines(ui, r, W - 2 * columnInset(W));
		Layout lay = layout(rows_, W, H, shown_);
		if (start_ == SettingsStart::End) { // dev screen "settingsend"
			shown_ = target_ = lay.maxScroll;
			lay = layout(rows_, W, H, shown_);
			start_ = SettingsStart::Top;
		}
		const bool onTop = ui.onTop();
		// Back from a screen or a dialog (both forget the focus): the D-pad focus goes back to the row it was on.
		if (!onTop) wasCovered_ = true;
		else if (wasCovered_) {
			if (returnTo_ && !ui.pointerMode()) ui.setFocus(returnTo_);
			wasCovered_ = false;
		}
		ui.g.pushClip({0, lay.viewTop, W, lay.viewBottom - lay.viewTop});
		for (const Heading& h : lay.headings) sectionLabel(ui, h.x + 4, h.y + 4, sectionTitle(h.section));
		const Rect band{0, lay.viewTop, W, lay.viewBottom - lay.viewTop}; // the pointer reaches a row only inside the band, not through a bar
		openedDialog_ = false;
		int focusedNow = -1;
		for (int idx : lay.order) {
			const Id id = makeId(rows_[idx].id, kRowIdSalt);
			if (settingRow(ui, id, lay.rect[idx], rows_[idx], band)) rows_[idx].activate();
			if (ui.focused(id)) {
				focusedNow = idx;
				if (onTop) returnTo_ = id;
			}
		}
		ui.g.popClip();
		// The D-pad starts at the first row in view, so it never jumps back to the top after the arrows or the wheel moved the list.
		const int first = firstRowInView(lay);
		if (first >= 0) ui.setDefaultFocus(makeId(rows_[first].id, kRowIdSalt));

		// Scrolling: the arrows (pointer only) and the wheel move it; the D-pad keeps the focused row in view (never when the pointer moved the
		// focus, or the list would slide under a pointer at rest).
		const ScrollArrows arrows = scrollArrows(W, H, target_, lay.maxScroll);
		if (arrows.showUp) {
			ui.pointerOnlyNext();
			if (arrowButton(ui, makeId("settings:up"), arrows.up, Icon::ChevronUp)) target_ = arrowScroll(target_, -1, lay.maxScroll);
		}
		if (arrows.showDown) {
			ui.pointerOnlyNext();
			if (arrowButton(ui, makeId("settings:down"), arrows.down, Icon::ChevronDown)) target_ = arrowScroll(target_, 1, lay.maxScroll);
		}
		if (ui.wheel()) target_ = std::clamp(target_ - 60.0f * (float)ui.wheel(), 0.0f, lay.maxScroll);
		const bool dpad = onTop && (ui.in.repeat & BTN_DIRS);
		if (focusedNow >= 0 && (focusedNow != focused_ || dpad) && !ui.pointerMode()) target_ = scrollToReveal(rows_, W, H, target_, focusedNow);
		focused_ = focusedNow;
		shown_ = approach(shown_, target_, theme::anim::kScrollRate, ui.dt);
		if (std::abs(shown_ - target_) < 0.3f) shown_ = target_;
		if (start_ == SettingsStart::Reset && onTop) { // dev screen "settingsreset"
			start_ = SettingsStart::Top;
			askReset(app);
		}

		// Bottom bar: Back on the left, the version on the right.
		drawBottomBar(ui);
		// A row and B can act in the same frame. When the row opened a dialog, Back (still drawn) is ignored: the screen must not leave under its question.
		if (backButton(ui) && !openedDialog_) {
			app.saveSettings(); // writes only if something changed
			app.applyBrowseFilter(); // the screens below re-derive what they show
			app.pop();
		}
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), versionText_,
		            {W - theme::margin - kVersionBoxW, H - theme::bottomBarH + 12, kVersionBoxW, 40}, theme::textMuted, Align::Right);
	}

private:
	// Turning "Check downloads" off asks first, in the style of Delete's first dialog: Cancel is focused and is B, and Confirm and clicks are ignored for a
	// moment. The callback holds nothing of this screen, so an answer is harmless even if the screen is gone.
	void askCheckDownloadsOff(App& app) {
		Dialog d;
		d.title = trc("settings.check.ask_title");
		d.message = trc("settings.check.ask_body");
		d.buttons = {trc("button.cancel"), trc("settings.check.confirm")};
		d.cancelIndex = 0;
		d.focusIndex = 0;
		d.destructiveIndex = 1;
		d.maxBodyLines = 12;
		d.noTrim = true; // the whole warning is always shown
		d.armDelayMs = 250;
		d.onChoose = [&app](int i) {
			if (i == 1) app.setCheckDownloads(false);
		};
		app.showDialog(std::move(d));
		openedDialog_ = true;
	}

	// "Reset to defaults" asks first, the same way: Cancel is focused and is B. The callback holds nothing of this screen.
	void askReset(App& app) {
		Dialog d;
		d.title = trc("settings.reset.ask_title");
		d.message = trc("settings.reset.body");
		d.buttons = {trc("button.cancel"), trc("settings.reset.confirm")};
		d.cancelIndex = 0;
		d.focusIndex = 0;
		d.destructiveIndex = 1;
		d.armDelayMs = 250;
		d.onChoose = [&app](int i) {
			if (i == 1) app.resetToDefaults();
		};
		app.showDialog(std::move(d));
		openedDialog_ = true;
	}

	static constexpr uint32_t kRowIdSalt = 0x5e77; // keeps these row ids apart from other screens' ids
	static constexpr float kVersionBoxW = 200;  // right-aligned version text box in the bottom bar
	std::vector<SettingRow> rows_;
	std::string versionText_ = std::string(kAppName) + " " + OPENSHOP_VERSION;
	int focused_ = -1;
	SettingsStart start_;                                                // where a dev start screen opens it
	Id returnTo_ = 0;                                                    // the row last focused, focused again when this screen is uncovered
	bool wasCovered_ = false;
	bool openedDialog_ = false;                                          // a row opened a dialog in this frame
	float shown_ = 0, target_ = 0;
};
} // namespace

std::unique_ptr<Screen> makeSettingsScreen(App& app, SettingsStart start) { return std::make_unique<SettingsScreen>(app, start); }
