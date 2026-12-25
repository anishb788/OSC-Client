// SPDX-License-Identifier: GPL-3.0-or-later
// The Settings screen (M4 Increment 4b), opened from the top bar's gear capsule (App::openSettings). The rows are plain data (ui/SettingsRows.h) laid
// out by the pure layout code and drawn by settingRow, so a later setting (Help, Credits, the debug overlay, ...) is one more entry in rows_ and no
// change to the drawing code. Today: Background music, Show apps on (applies at once), Check downloads (turning it off asks first), the two Catalog filters (applied on leaving), Debug overlay (applies at once), Help and Credits. The switch reads audio::musicEnabled() every frame and a click or A calls
// audio::toggleMusic(), the same state the `1` / F2 button changes (that button is handled globally, never by the row). Leaving the screen
// saves settings.ini through App::saveSettings(), which writes only when something changed.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "App.h"
#include "audio/Audio.h"
#include "core/Version.h"
#include "gfx/Theme.h"
#include "ui/SettingsRows.h"
#include "ui/Widgets.h"

namespace {
using namespace settingsrows;

class SettingsScreen : public Screen {
public:
	explicit SettingsScreen(App& app) {
		rows_.push_back(makeMusicRow({
			[] { return audio::hasMusic(); },
			[] { return audio::musicEnabled(); },
			[&app] { return app.settings().musicOn; },
			[] { audio::toggleMusic(); },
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
		rows_.push_back(makeHelpRow([&app] { app.push(makeHelpScreen()); })); // pushing Help does not save; Back from Settings does
		rows_.push_back(makeCreditsRow([&app] { app.push(makeCreditsScreen()); })); // likewise; Info now has two rows, so the "INFO" heading shows
	}

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		drawTopBar(ui, "Settings"); // no subtitle and no capsules

		// Rows, clipped to the band between the bars.
		Layout lay = layout(rows_, W, H, shown_);
		ui.g.pushClip({0, lay.viewTop, W, lay.viewBottom - lay.viewTop});
		for (const Heading& h : lay.headings) sectionLabel(ui, h.x + 4, h.y + 4, sectionTitle(h.section));
		const Rect band{0, lay.viewTop, W, lay.viewBottom - lay.viewTop}; // the pointer reaches a row only inside the band, not through a bar
		// The "turn off" question was answered: the D-pad focus goes back to its row (a dialog opening and closing forgets the focus).
		if (*refocusCheck_ && !ui.pointerMode()) ui.setFocus(makeId("checkdownloads", kRowIdSalt));
		*refocusCheck_ = false;
		openedDialog_ = false;
		int focusedNow = -1;
		for (int idx : lay.order) {
			const Id id = makeId(rows_[idx].id, kRowIdSalt);
			if (settingRow(ui, id, lay.rect[idx], rows_[idx], band)) rows_[idx].activate();
			if (ui.focused(id)) focusedNow = idx;
		}
		ui.g.popClip();
		if (!lay.order.empty()) ui.setDefaultFocus(makeId(rows_[lay.order.front()].id, kRowIdSalt));

		// Scrolling: the wheel moves it; a focus moved by the D-pad reveals its row (never when the pointer moved it, or the list would slide
		// under a pointer at rest). With one row nothing scrolls, and the same code serves the longer lists to come.
		if (ui.wheel()) target_ = std::clamp(target_ - 60.0f * (float)ui.wheel(), 0.0f, lay.maxScroll);
		if (focusedNow >= 0 && focusedNow != focused_ && !ui.pointerMode()) target_ = scrollToReveal(rows_, W, H, target_, focusedNow);
		focused_ = focusedNow;
		shown_ = approach(shown_, target_, 18.0f, ui.dt);
		if (std::abs(shown_ - target_) < 0.3f) shown_ = target_;

		// Bottom bar: Back on the left, the version on the right.
		drawBottomBar(ui);
		// A row and B can act in the same frame. When the row opened a dialog, Back (still drawn) is ignored: the screen must not leave under its question.
		if (backButton(ui) && !openedDialog_) {
			app.saveSettings(); // writes only if something changed
			app.applyBrowseFilter(); // the screens below re-derive what they show
			app.pop();
		}
		ui.t.drawIn(Font::Medium, 14, versionText_,
		            {W - theme::margin - kVersionBoxW, H - theme::bottomBarH + 12, kVersionBoxW, 40}, theme::textMuted, Align::Right);
	}

private:
	// Turning "Check downloads" off asks first, in the style of Delete's first dialog: Cancel is focused and is B, and Confirm and clicks are ignored for a
	// moment. The callback holds nothing of this screen (the refocus flag is shared), so an answer is harmless even if the screen is gone.
	void askCheckDownloadsOff(App& app) {
		Dialog d;
		d.title = kCheckOffTitle;
		d.message = kCheckOffBody;
		d.buttons = {kCheckOffCancel, kCheckOffConfirm};
		d.cancelIndex = 0;
		d.focusIndex = 0;
		d.destructiveIndex = 1;
		d.maxBodyLines = 12;
		d.noTrim = true; // the whole warning is always shown
		d.armDelayMs = 250;
		d.onChoose = [&app, refocus = refocusCheck_](int i) {
			if (i == 1) app.setCheckDownloads(false);
			*refocus = true;
		};
		app.showDialog(std::move(d));
		openedDialog_ = true;
	}

	static constexpr uint32_t kRowIdSalt = 0x5e77; // keeps these row ids apart from other screens' ids
	static constexpr float kVersionBoxW = 200;  // right-aligned version text box in the bottom bar
	std::vector<SettingRow> rows_;
	std::string versionText_ = std::string(kAppName) + " " + OPENSHOP_VERSION;
	int focused_ = -1;
	std::shared_ptr<bool> refocusCheck_ = std::make_shared<bool>(false); // the "turn off" question was answered
	bool openedDialog_ = false;                                          // a row opened a dialog in this frame
	float shown_ = 0, target_ = 0;
};
} // namespace

std::unique_ptr<Screen> makeSettingsScreen(App& app) { return std::make_unique<SettingsScreen>(app); }
