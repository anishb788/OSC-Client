// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SettingsRows.h"
#include "ui/ScrollPane.h"

#include <algorithm>
#include <cmath>

#include "core/I18n.h"
#include "gfx/GlyphText.h"
#include "gfx/Theme.h"

namespace settingsrows {

const char* sectionTitle(Section s) {
	switch (s) {
	case Section::Top: return "";
	case Section::Audio: return trc("settings.section.audio");
	case Section::Downloads: return trc("settings.section.downloads");
	case Section::Display: return trc("settings.section.display");
	case Section::Catalog: return trc("settings.section.catalog");
	case Section::Advanced: return trc("settings.section.advanced");
	case Section::Info: return trc("settings.section.info");
	}
	return "";
}

SettingRow makeMusicRow(MusicRowHooks h) {
	SettingRow r;
	r.id = "music";
	r.icon = Icon::Note;
	r.title = tr("settings.music.title");
	r.section = Section::Top;
	r.kind = Kind::Navigate;
	auto playing = [h] { // the name to show, or "" when the subtitle is something else
		const bool on = h.hasMusic && h.hasMusic() && h.musicOn && h.musicOn();
		return on && h.nowPlaying ? h.nowPlaying() : std::string();
	};
	r.subtitle = [h, playing] {
		if (!h.hasMusic || !h.hasMusic()) return std::string(tr("settings.music.no_file"));
		if (!h.musicOn || !h.musicOn()) return std::string(tr("settings.music.off"));
		const std::string p = playing();
		return p.empty() ? std::string(tr("settings.music.loading")) : trf("settings.music.now_playing", {trackDisplayName(p)});
	};
	r.oneLine = [playing] { return !playing().empty(); };
	r.action = h.open;
	return r;
}

SettingRow makeHelpRow(std::function<void()> open) {
	SettingRow r;
	r.id = "help";
	r.icon = Icon::Help;
	r.title = tr("help.title");
	r.section = Section::Info;
	r.kind = Kind::Navigate;
	r.subtitle = [] { return std::string(tr("settings.help.subtitle")); };
	r.action = std::move(open);
	return r;
}

SettingRow makeCreditsRow(std::function<void()> open) {
	SettingRow r;
	r.id = "credits";
	r.icon = Icon::Heart;
	r.title = tr("credits.title");
	r.section = Section::Info;
	r.kind = Kind::Navigate;
	r.subtitle = [] { return std::string(tr("settings.credits.subtitle")); };
	r.action = std::move(open);
	return r;
}

SettingRow makeTextSizeRow(TextSizeHooks h) {
	SettingRow r;
	r.id = "textsize";
	r.icon = Icon::TextSize;
	r.title = tr("settings.text.title");
	r.section = Section::Display;
	r.kind = Kind::Cycler;
	r.options = {trc("settings.text.normal"), trc("settings.text.large")};
	// Narrower than a Cycler's usual 96 px, so the subtitle fits in two lines at 640 with Normal text.
	r.labelW = textsize::box(64, 76);
	auto saved = [h] { return h.savedLarge && h.savedLarge(); };
	r.subtitle = [saved] { return std::string(tr(saved() == textsize::large() ? "settings.text.subtitle" : "settings.text.restart")); };
	r.otherSubtitles = {trc("settings.text.subtitle"), trc("settings.text.restart")};
	r.value = [saved] { return saved() ? 1 : 0; };
	r.set = [h](int i) { if (h.setLarge) h.setLarge(i == 1); };
	return r;
}

float columnInset(float W) {
	if (W >= 800) return 120;
	if (textsize::large()) return 40;
	return std::max(24.0f, std::round(W * 0.08f)); // 51 at 640
}

AppsDev appsDeviceTarget(const AppsDeviceView& v) {
	if (v.resolved == AppsDev::Sd) return v.usbMounted ? AppsDev::Usb : AppsDev::None;
	if (v.resolved == AppsDev::Usb) return v.sdMounted ? AppsDev::Sd : AppsDev::None;
	return AppsDev::None;
}

bool appsDeviceCanSwitch(const AppsDeviceView& v) { return !v.busy && appsDeviceTarget(v) != AppsDev::None; }

std::string appsDeviceSubtitle(const AppsDeviceView& v) {
	if (v.busy) return std::string(tr("settings.apps.busy"));
	if (v.notSaved) return std::string(tr("settings.apps.not_saved"));
	if (v.resolved == AppsDev::None) return std::string(tr("settings.apps.none"));
	if (appsDeviceTarget(v) == AppsDev::None) return std::string(tr(v.resolved == AppsDev::Sd ? "settings.apps.no_usb" : "settings.apps.no_sd"));
	return std::string(tr("settings.apps.subtitle"));
}

SettingRow makeAppsDeviceRow(AppsDeviceHooks h) {
	SettingRow r;
	r.id = "appsdevice";
	r.icon = Icon::Storage;
	r.title = tr("settings.apps.title");
	r.section = Section::Downloads;
	r.kind = Kind::Switch;
	auto view = [h] { return h.view ? h.view() : AppsDeviceView{}; };
	r.subtitle = [view] { return appsDeviceSubtitle(view()); };
	r.get = [view] { return view().resolved == AppsDev::Usb; };
	r.switchLabel = [view] { return view().resolved == AppsDev::Usb ? trc("settings.apps.usb") : trc("settings.apps.sd"); };
	r.labelW = textsize::box(kSwitchLabelWideW, 100);
	r.enabled = [view] { return appsDeviceCanSwitch(view()); };
	r.ownPressSound = true; // Select or Error, by what becomes of the switch
	r.toggle = [h, view] {
		const AppsDeviceView v = view();
		if (!appsDeviceCanSwitch(v)) { if (h.refused) h.refused(); } // busy or no other device: nothing is asked of App
		else if (h.switchTo) h.switchTo(appsDeviceTarget(v));
	};
	return r;
}

SettingRow makeCheckDownloadsRow(CheckDownloadsHooks h) {
	SettingRow r;
	r.id = "checkdownloads";
	r.icon = Icon::Checksum;
	r.title = tr("settings.check.title");
	r.section = Section::Downloads;
	r.kind = Kind::Switch;
	auto on = [h] { return !h.get || h.get(); }; // no getter: the default, on
	r.subtitle = [on] { return std::string(tr(on() ? "settings.check.on" : "settings.check.off")); };
	r.get = on;
	r.warn = [on] { return !on(); };
	r.toggle = [h, on] {
		const auto& act = on() ? h.askTurnOff : h.turnOn;
		if (act) act();
	};
	return r;
}

namespace {
SettingRow makeCatalogRow(const char* id, Icon icon, const char* titleKey, const char* subtitleKey, ShowAppsHooks h) {
	SettingRow r;
	r.id = id;
	r.icon = icon;
	r.title = tr(titleKey);
	r.section = Section::Catalog;
	r.kind = Kind::Switch;
	auto on = [h] { return !h.get || h.get(); }; // no getter: the default, on
	r.subtitle = [subtitleKey] { return std::string(tr(subtitleKey)); };
	r.get = on;
	r.toggle = [h, on] { if (h.set) h.set(!on()); };
	return r;
}
} // namespace

SettingRow makeShowDeprecatedRow(ShowAppsHooks h) {
	return makeCatalogRow("showdeprecated", Icon::Deprecated, "settings.deprecated.title", "settings.deprecated.subtitle", std::move(h));
}

SettingRow makeShowUnsupportedRow(ShowAppsHooks h) {
	return makeCatalogRow("showunsupported", Icon::Console, "settings.unsupported.title", "settings.unsupported.subtitle", std::move(h));
}

SettingRow makeDebugOverlayRow(DebugOverlayHooks h) {
	SettingRow r;
	r.id = "debugoverlay";
	r.icon = Icon::Chart;
	r.title = tr("settings.overlay.title");
	r.section = Section::Advanced;
	r.kind = Kind::Switch;
	auto on = [h] { return h.get && h.get(); }; // no getter: the default, off
	r.subtitle = [] { return std::string(tr("settings.overlay.subtitle")); };
	r.get = on;
	r.toggle = [h, on] { if (h.set) h.set(!on()); };
	return r;
}

float trailingWidth(Kind kind, float labelW) {
	switch (kind) {
	case Kind::Switch: return kSwitchW + kSwitchLabelGap + (labelW > 0 ? labelW : kSwitchLabelW);
	case Kind::Stepper: return 3 * kStepBtn + 2 * kStepGap;
	case Kind::Cycler: return 2 * kCyclerBtn + (labelW > 0 ? labelW : kCyclerLabelW);
	case Kind::Navigate: break;
	}
	return kChevron;
}

float textWidth(float rowW, Kind kind, float labelW) {
	return std::max(0.0f, rowW - kPadL - kIconSlot - kIconGap - trailingWidth(kind, labelW) - kPadR - kIconGap);
}

bool SettingRow::adjust(int delta) const {
	if (!isEnabled() || !value || !set) return false;
	const int now = value();
	int to = now;
	if (kind == Kind::Stepper) to = std::clamp(now + delta, minValue, maxValue);
	else if (kind == Kind::Cycler && !options.empty()) {
		const int n = (int)options.size();
		to = ((now + delta) % n + n) % n;
	}
	if (to == now) return false;
	set(to);
	return true;
}

StepRects stepRects(const Rect& card, Kind kind, float labelW) {
	if (kind != Kind::Stepper && kind != Kind::Cycler) return {};
	const float x = card.right() - kPadR - trailingWidth(kind, labelW), y = card.cy() - kStepBtn / 2;
	if (kind == Kind::Stepper)
		return {{x, y, kStepBtn, kStepBtn}, {x + kStepBtn + kStepGap, y, kStepBtn, kStepBtn}, {x + 2 * (kStepBtn + kStepGap), y, kStepBtn, kStepBtn}};
	const float lw = labelW > 0 ? labelW : kCyclerLabelW;
	return {{x, y, kCyclerBtn, kStepBtn}, {x + kCyclerBtn, y, lw, kStepBtn}, {x + kCyclerBtn + lw, y, kCyclerBtn, kStepBtn}};
}

int clickDelta(const SettingRow& row, const Rect& card, float px, float py) {
	const StepRects s = stepRects(card, row.kind, row.labelW);
	if (row.kind == Kind::Stepper) return s.dec.contains(px, py) ? -1 : s.inc.contains(px, py) ? 1 : 0;
	if (row.kind == Kind::Cycler) return s.dec.contains(px, py) ? -1 : 1;
	return 0;
}

Rect scrollBarCard(const Layout& lay, float W) {
	const float cx = std::max(W - (float)theme::margin - scrollpane::kBarFromRight, lay.colX + lay.colW + scrollpane::kBarHitW / 2);
	return {0, lay.viewTop, cx + scrollpane::kBarFromRight, lay.viewBottom - lay.viewTop};
}

float scrollPage(float viewH) {
	const float pitch = textsize::box(kRowH, kRowLargeH) + kRowGap;
	return std::max(pitch, viewH - pitch);
}

int firstRowInView(const Layout& lay) {
	for (int i : lay.order)
		if (lay.rect[i].y >= lay.viewTop - 0.5f && lay.rect[i].bottom() <= lay.viewBottom + 0.5f) return i;
	return lay.order.empty() ? -1 : lay.order.front();
}

std::string trackDisplayName(const std::string& path) {
	return glyphtext::stripReserved(path.compare(0, 6, "music/") == 0 ? path.substr(6) : path); // a file's name can't draw a button
}

namespace {
bool has(const AudioRowHooks& h) { return h.hasMusic && h.hasMusic(); }

SettingRow makeAudioRow(const char* id, std::string_view title, Kind kind) {
	SettingRow r;
	r.id = id;
	r.icon = Icon::Speaker;
	r.title = title;
	r.section = Section::Audio;
	r.kind = kind;
	return r;
}

// The Cycler's order (In order, Shuffle, Repeat one) is not the enum's.
constexpr musiclib::PlayMode kModes[] = {musiclib::PlayMode::InOrder, musiclib::PlayMode::Shuffle, musiclib::PlayMode::One};
} // namespace

SettingRow makeMusicVolumeRow(AudioRowHooks h) {
	SettingRow r = makeAudioRow("musicvolume", tr("music.volume"), Kind::Stepper);
	r.enabled = [h] { return has(h); };
	r.value = [h] { return h.musicVolume ? h.musicVolume() : musiclib::kVolumeSteps; };
	r.set = h.setMusicVolume;
	r.maxValue = musiclib::kVolumeSteps;
	return r;
}

SettingRow makeSfxVolumeRow(AudioRowHooks h) {
	SettingRow r = makeAudioRow("sfxvolume", tr("music.sfx_volume"), Kind::Stepper);
	r.value = [h] { return h.sfxVolume ? h.sfxVolume() : musiclib::kVolumeSteps; };
	r.set = h.setSfxVolume;
	r.maxValue = musiclib::kVolumeSteps;
	return r;
}

SettingRow makePlayModeRow(AudioRowHooks h) {
	SettingRow r = makeAudioRow("playmode", "", Kind::Cycler);
	r.enabled = [h] { return has(h); };
	r.options = {trc("music.mode.in_order"), trc("music.mode.shuffle"), trc("music.mode.one")};
	r.value = [h] {
		const musiclib::PlayMode m = h.playMode ? h.playMode() : musiclib::PlayMode::InOrder;
		return m == musiclib::PlayMode::Shuffle ? 1 : m == musiclib::PlayMode::One ? 2 : 0;
	};
	r.set = [h](int i) { if (h.setPlayMode && i >= 0 && i < 3) h.setPlayMode(kModes[i]); };
	return r;
}

SettingRow makeResetRow(std::function<void()> ask) {
	SettingRow r;
	r.id = "reset";
	r.icon = Icon::Refresh;
	r.title = tr("settings.reset.title");
	r.section = Section::Advanced;
	r.kind = Kind::Navigate;
	r.subtitle = [] { return std::string(tr("settings.reset.subtitle")); };
	r.action = std::move(ask);
	return r;
}

int pickerPerPage(float H) {
	const float room = H - (float)theme::bottomBarH - 8 - kPickTop;
	return std::max(1, (int)((room + kPickGap) / (kPickH + kPickGap)));
}

int pickerPages(int count, int perPage) { return count <= 0 ? 1 : (count + perPage - 1) / std::max(1, perPage); }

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
				y += headingHeight();
			}
			first = false;
			raw.top[i] = y;
			const float h = rowHeight(rows[i]);
			l.rect[i] = {l.colX, y, l.colW, h};
			l.order.push_back(i);
			y += h + kRowGap;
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
	const float bottom = raw.top[index] + rowHeight(rows[index]);
	if (top - s < raw.lay.viewTop + pad) s = top - raw.lay.viewTop - pad;
	if (bottom - s > raw.lay.viewBottom - pad) s = bottom - raw.lay.viewBottom + pad;
	return std::clamp(s, 0.0f, raw.lay.maxScroll);
}

} // namespace settingsrows
