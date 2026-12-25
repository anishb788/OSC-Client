// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SettingsRows.h"

#include <algorithm>
#include <cmath>

#include "gfx/Theme.h"

namespace settingsrows {

const char* sectionTitle(Section s) {
	switch (s) {
	case Section::Audio: return "AUDIO";
	case Section::Downloads: return "DOWNLOADS";
	case Section::Display: return "DISPLAY";
	case Section::Catalog: return "CATALOG";
	case Section::Advanced: return "ADVANCED";
	case Section::Info: return "INFO";
	}
	return "";
}

SettingRow makeMusicRow(MusicHooks h) {
	SettingRow r;
	r.id = "music";
	r.icon = Icon::Note;
	r.title = "Background music";
	r.section = Section::Audio;
	r.kind = Kind::Switch;
	r.subtitle = [h] { return std::string(h.hasMusic && h.hasMusic() ? kMusicSubtitle : kMusicHintNoFile); };
	r.get = [h] { return h.hasMusic && h.hasMusic() ? (h.enabled && h.enabled()) : (h.stored && h.stored()); };
	r.toggle = [h] { if (h.toggle) h.toggle(); };
	r.enabled = [h] { return h.hasMusic && h.hasMusic(); };
	return r;
}

SettingRow makeHelpRow(std::function<void()> open) {
	SettingRow r;
	r.id = "help";
	r.icon = Icon::Help;
	r.title = "Help";
	r.section = Section::Info;
	r.kind = Kind::Navigate;
	r.subtitle = [] { return std::string(kHelpSubtitle); };
	r.action = std::move(open);
	return r;
}

SettingRow makeCreditsRow(std::function<void()> open) {
	SettingRow r;
	r.id = "credits";
	r.icon = Icon::Heart;
	r.title = "Credits";
	r.section = Section::Info;
	r.kind = Kind::Navigate;
	r.subtitle = [] { return std::string(kCreditsSubtitle); };
	r.action = std::move(open);
	return r;
}

float columnInset(float W) {
	if (W >= 800) return 120;
	return std::max(24.0f, std::round(W * 0.08f)); // 51 at 640
}

AppsDev appsDeviceTarget(const AppsDeviceView& v) {
	if (v.resolved == AppsDev::Sd) return v.usbMounted ? AppsDev::Usb : AppsDev::None;
	if (v.resolved == AppsDev::Usb) return v.sdMounted ? AppsDev::Sd : AppsDev::None;
	return AppsDev::None;
}

bool appsDeviceCanSwitch(const AppsDeviceView& v) { return !v.busy && appsDeviceTarget(v) != AppsDev::None; }

std::string appsDeviceSubtitle(const AppsDeviceView& v) {
	if (v.busy) return kAppsDeviceBusy;
	if (v.notSaved) return kAppsDeviceNotSaved;
	if (v.resolved == AppsDev::None) return kAppsDeviceNone;
	if (appsDeviceTarget(v) == AppsDev::None) return v.resolved == AppsDev::Sd ? kAppsDeviceNoUsb : kAppsDeviceNoSd;
	return kAppsDeviceSubtitle;
}

SettingRow makeAppsDeviceRow(AppsDeviceHooks h) {
	SettingRow r;
	r.id = "appsdevice";
	r.icon = Icon::Storage;
	r.title = "Show apps on";
	r.section = Section::Downloads;
	r.kind = Kind::Switch;
	r.labelW = kSwitchLabelWideW;
	auto view = [h] { return h.view ? h.view() : AppsDeviceView{}; };
	r.subtitle = [view] { return appsDeviceSubtitle(view()); };
	r.get = [view] { return view().resolved == AppsDev::Usb; };
	r.switchLabel = [view] { return view().resolved == AppsDev::Usb ? "USB drive" : "SD card"; };
	r.enabled = [view] { return appsDeviceCanSwitch(view()); };
	r.toggle = [h, view] {
		const AppsDeviceView v = view();
		if (appsDeviceCanSwitch(v) && h.switchTo) h.switchTo(appsDeviceTarget(v)); // busy or no other device: nothing is asked of App
	};
	return r;
}

SettingRow makeCheckDownloadsRow(CheckDownloadsHooks h) {
	SettingRow r;
	r.id = "checkdownloads";
	r.icon = Icon::Checksum;
	r.title = "Check downloads";
	r.section = Section::Downloads;
	r.kind = Kind::Switch;
	auto on = [h] { return !h.get || h.get(); }; // no getter: the default, on
	r.subtitle = [on] { return std::string(on() ? kCheckDownloadsOn : kCheckDownloadsOff); };
	r.get = on;
	r.warn = [on] { return !on(); };
	r.toggle = [h, on] {
		const auto& act = on() ? h.askTurnOff : h.turnOn;
		if (act) act();
	};
	return r;
}

namespace {
SettingRow makeCatalogRow(const char* id, Icon icon, const char* title, const char* subtitle, ShowAppsHooks h) {
	SettingRow r;
	r.id = id;
	r.icon = icon;
	r.title = title;
	r.section = Section::Catalog;
	r.kind = Kind::Switch;
	auto on = [h] { return !h.get || h.get(); }; // no getter: the default, on
	r.subtitle = [subtitle] { return std::string(subtitle); };
	r.get = on;
	r.toggle = [h, on] { if (h.set) h.set(!on()); };
	return r;
}
} // namespace

SettingRow makeShowDeprecatedRow(ShowAppsHooks h) {
	return makeCatalogRow("showdeprecated", Icon::Deprecated, kShowDeprecatedTitle, kShowDeprecatedSubtitle, std::move(h));
}

SettingRow makeShowUnsupportedRow(ShowAppsHooks h) {
	return makeCatalogRow("showunsupported", Icon::Console, kShowUnsupportedTitle, kShowUnsupportedSubtitle, std::move(h));
}

SettingRow makeDebugOverlayRow(DebugOverlayHooks h) {
	SettingRow r;
	r.id = "debugoverlay";
	r.icon = Icon::Chart;
	r.title = kDebugOverlayTitle;
	r.section = Section::Advanced;
	r.kind = Kind::Switch;
	auto on = [h] { return h.get && h.get(); }; // no getter: the default, off
	r.subtitle = [] { return std::string(kDebugOverlaySubtitle); };
	r.get = on;
	r.toggle = [h, on] { if (h.set) h.set(!on()); };
	return r;
}

float textWidth(float rowW, Kind kind, float labelW) {
	const float trailing = kind == Kind::Switch ? kSwitchW + kSwitchLabelGap + (labelW > 0 ? labelW : kSwitchLabelW) : kChevron;
	return std::max(0.0f, rowW - kPadL - kIconSlot - kIconGap - trailing - kPadR - kIconGap);
}

namespace {
struct Raw {
	Layout lay;
	std::vector<float> top;   // unscrolled row tops, by row index
	std::vector<float> headTop; // unscrolled heading top by row index, or -1
};

Raw place(const std::vector<SettingRow>& rows, float W, float H) {
	Raw raw;
	Layout& l = raw.lay;
	const int n = (int)rows.size();
	l.rect.assign(n, Rect{});
	raw.top.assign(n, 0.0f);
	raw.headTop.assign(n, -1.0f);
	const float inset = columnInset(W);
	l.colX = inset;
	l.colW = std::max(0.0f, W - 2 * inset);
	l.viewTop = (float)theme::topBarH;
	l.viewBottom = H - (float)theme::bottomBarH;

	float y = kFirstTop;
	for (int s = 0; s < kSectionCount; s++) {
		int count = 0;
		for (const SettingRow& r : rows) if ((int)r.section == s) count++;
		if (!count) continue;
		bool first = true;
		for (int i = 0; i < n; i++) {
			if ((int)rows[i].section != s) continue;
			// Downloads has no heading even with two rows: they sit directly under Background music (user decision 2026-12-23).
			if (first && count > 1 && rows[i].section != Section::Downloads) {
				raw.headTop[i] = y;
				l.headings.push_back({rows[i].section, l.colX, y});
				y += kHeadingH;
			}
			first = false;
			raw.top[i] = y;
			l.rect[i] = {l.colX, y, l.colW, kRowH};
			l.order.push_back(i);
			y += kRowH + kRowGap;
		}
	}
	const float bottom = n ? y - kRowGap + kBottomPad : kFirstTop;
	l.contentH = bottom - l.viewTop;
	l.maxScroll = std::max(0.0f, bottom - l.viewBottom);
	return raw;
}
} // namespace

Layout layout(const std::vector<SettingRow>& rows, float W, float H, float scroll) {
	Layout l = place(rows, W, H).lay;
	l.scroll = std::clamp(scroll, 0.0f, l.maxScroll);
	for (Rect& r : l.rect) r.y -= l.scroll;
	for (Heading& h : l.headings) h.y -= l.scroll;
	return l;
}

float scrollToReveal(const std::vector<SettingRow>& rows, float W, float H, float scroll, int index) {
	const Raw raw = place(rows, W, H);
	float s = std::clamp(scroll, 0.0f, raw.lay.maxScroll);
	if (index < 0 || index >= (int)rows.size()) return s;
	// The same 28 px as the first row's inset and the bottom padding, so the first row gives scroll 0 and the last gives maxScroll.
	const float pad = kBottomPad;
	const float top = (raw.headTop[index] >= 0 ? raw.headTop[index] : raw.top[index]);
	const float bottom = raw.top[index] + kRowH;
	if (top - s < raw.lay.viewTop + pad) s = top - raw.lay.viewTop - pad;
	if (bottom - s > raw.lay.viewBottom - pad) s = bottom - raw.lay.viewBottom + pad;
	return std::clamp(s, 0.0f, raw.lay.maxScroll);
}

} // namespace settingsrows
