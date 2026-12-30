// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 4a: the Settings row model and layout (src/ui/SettingsRows.*), pure logic: row rects at 854x480 and 640x480 for 1, 3 and 8 rows, Info rows
// always last, a heading only for a section with more than one row, scroll needed / not needed, the scroll clamp, keep-the-focused-row-visible, and
// that a row added later (a debug overlay row, a Cycler) needs no change in the code under test.
#include <cmath>
#include <string>
#include <vector>

#include "Check.h"
#include "ui/ScrollPane.h"
#include "ui/SettingsRows.h"

using namespace settingsrows;

namespace {
SettingRow row(const std::string& id, Section s, Kind k = Kind::Navigate) {
	SettingRow r;
	r.id = id;
	r.title = id;
	r.section = s;
	r.kind = k;
	return r;
}

std::vector<SettingRow> make(int n) {
	// Rows in a mixed order: the first listed is an Info row.
	const Section secs[] = {Section::Info, Section::Audio, Section::Display, Section::Catalog, Section::Downloads, Section::Audio, Section::Info, Section::Display};
	std::vector<SettingRow> v;
	for (int i = 0; i < n; i++) v.push_back(row("r" + std::to_string(i), secs[i % 8]));
	return v;
}

bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

void testOneRow() {
	std::vector<SettingRow> v{row("music", Section::Audio, Kind::Switch)};
	Layout l = layout(v, 854, 480);
	CHECK(l.rect.size() == 1 && l.order.size() == 1 && l.order[0] == 0);
	CHECK(near(l.rect[0].x, 120) && near(l.rect[0].w, 854 - 240) && near(l.rect[0].y, 84) && near(l.rect[0].h, 76)); // the spec geometry
	CHECK(l.headings.empty()); // a lone row has no heading
	CHECK(!l.scrolls() && near(l.scroll, 0));
	CHECK(near(l.viewTop, 56) && near(l.viewBottom, 480 - 64));

	Layout n = layout(v, 640, 480);
	CHECK(near(n.rect[0].x, columnInset(640)) && near(n.rect[0].w, 640 - 2 * columnInset(640)));
	CHECK(n.rect[0].x < 120 && n.rect[0].x >= 24); // narrower inset at 4:3
	CHECK(near(n.rect[0].y, 84) && !n.scrolls());
	CHECK(near(columnInset(854), 120) && columnInset(320) >= 24);
}

void testThreeRows() {
	// Audio (1), Info (2): Info has a heading, Audio does not; Info rows are last.
	std::vector<SettingRow> v{row("help", Section::Info), row("music", Section::Audio, Kind::Switch), row("credits", Section::Info)};
	for (float W : {854.0f, 640.0f}) {
		Layout l = layout(v, W, 480);
		CHECK(l.order.size() == 3 && l.order[0] == 1 && l.order[1] == 0 && l.order[2] == 2); // Audio, then Info in the list order
		CHECK(l.headings.size() == 1 && l.headings[0].section == Section::Info);
		CHECK(near(l.rect[1].y, 84));                                   // music: no heading above it
		CHECK(near(l.rect[0].y, 84 + 76 + 14 + kHeadingH));             // help: after the heading
		CHECK(near(l.rect[2].y, l.rect[0].y + 76 + 14));                // credits: 14 px below help
		CHECK(near(l.headings[0].y, 84 + 76 + 14));                     // heading sits where the row would have started
		CHECK(l.rect[0].x == l.rect[1].x && l.rect[1].w == l.rect[2].w);
		// 84 + 76 + 14 + 26 + 76 + 14 + 76 + 28 = 394 <= 416: fits without scrolling
		CHECK(!l.scrolls());
	}
}

void testInfoLastAndHeadings() {
	std::vector<SettingRow> v = make(8);
	Layout l = layout(v, 854, 480);
	CHECK(l.order.size() == 8);
	bool seenInfo = false, infoThenOther = false;
	for (int i : l.order) {
		if (v[i].section == Section::Info) seenInfo = true;
		else if (seenInfo) infoThenOther = true;
	}
	CHECK(seenInfo && !infoThenOther);
	// Sections in this list: Audio 2, Display 2, Catalog 1, Downloads 1, Info 2: headings for Audio, Display and Info only.
	CHECK(l.headings.size() == 3);
	CHECK(l.headings[0].section == Section::Audio && l.headings[1].section == Section::Display && l.headings[2].section == Section::Info);
	for (size_t i = 1; i < l.order.size(); i++) CHECK(l.rect[l.order[i]].y > l.rect[l.order[i - 1]].y); // strictly top to bottom
	for (int i : l.order) CHECK(l.rect[i].h == 76 && l.rect[i].w == l.rect[l.order[0]].w);
	// Within a section the list order is kept.
	std::vector<int> audio;
	for (int i : l.order) if (v[i].section == Section::Audio) audio.push_back(i);
	CHECK(audio.size() == 2 && audio[0] < audio[1]);
	// No two rows overlap, and the gap is 14 (or 14 + the heading).
	for (size_t i = 1; i < l.order.size(); i++) {
		const float gap = l.rect[l.order[i]].y - l.rect[l.order[i - 1]].bottom();
		CHECK(near(gap, 14) || near(gap, 14 + kHeadingH));
	}
}

void testScroll() {
	std::vector<SettingRow> v = make(8);
	for (float W : {854.0f, 640.0f}) {
		Layout l = layout(v, W, 480);
		CHECK(l.scrolls() && l.maxScroll > 0);
		CHECK(near(l.contentH - l.maxScroll, l.viewBottom - l.viewTop)); // the content ends exactly at the bottom bar at maxScroll
		// Clamped: negative gives 0, huge gives maxScroll, and rects move by the scroll.
		CHECK(near(layout(v, W, 480, -50).scroll, 0));
		CHECK(near(layout(v, W, 480, 1e6f).scroll, l.maxScroll));
		Layout s = layout(v, W, 480, 40);
		CHECK(near(s.scroll, 40));
		CHECK(near(s.rect[0].y, l.rect[0].y - 40));
		CHECK(near(s.headings[0].y, l.headings[0].y - 40));
		Layout e = layout(v, W, 480, 1e6f);
		const int last = e.order.back();
		CHECK(near(e.rect[last].bottom() + kBottomPad, e.viewBottom)); // the last row rests kBottomPad above the bottom bar
	}
	// The 854x480 and 4:3 content heights are the same (heights do not depend on the width).
	CHECK(near(layout(v, 854, 480).contentH, layout(v, 640, 480).contentH));
	// A taller screen needs no scrolling for the same rows.
	CHECK(!layout(make(3), 854, 480).scrolls());
	CHECK(!layout(v, 854, 1200).scrolls());
}

void testReveal() {
	std::vector<SettingRow> v = make(8);
	for (float W : {854.0f, 640.0f}) {
		const Layout top = layout(v, W, 480);
		// The first row in order: scroll 0 (its heading too).
		CHECK(near(scrollToReveal(v, W, 480, 0, top.order.front()), 0));
		CHECK(near(scrollToReveal(v, W, 480, 123, top.order.front()), 0));
		// The last row: maxScroll.
		CHECK(near(scrollToReveal(v, W, 480, 0, top.order.back()), top.maxScroll));
		// Every row ends up inside the view after revealing it, from any starting scroll; and a row already visible does not move the scroll.
		for (int idx : top.order) {
			for (float from : {0.0f, top.maxScroll / 2, top.maxScroll}) {
				const float s = scrollToReveal(v, W, 480, from, idx);
				const Layout l = layout(v, W, 480, s);
				CHECK(l.rect[idx].y >= l.viewTop - 0.01f && l.rect[idx].bottom() <= l.viewBottom + 0.01f);
				CHECK(s >= 0 && s <= top.maxScroll + 0.01f);
				if (near(s, from) == false) {
					// Moving only as far as needed: calling again is a no-op.
					CHECK(near(scrollToReveal(v, W, 480, s, idx), s));
				}
			}
		}
		// A row that opens a section brings its heading into view too.
		for (const Heading& h : top.headings) {
			int first = -1;
			for (int idx : top.order) if (v[idx].section == h.section) { first = idx; break; }
			const float s = scrollToReveal(v, W, 480, top.maxScroll, first);
			const Layout l = layout(v, W, 480, s);
			for (const Heading& hh : l.headings) if (hh.section == h.section) CHECK(hh.y >= l.viewTop - 0.01f);
		}
		// Out of range: only clamps.
		CHECK(near(scrollToReveal(v, W, 480, 1e6f, -1), top.maxScroll));
		CHECK(near(scrollToReveal(v, W, 480, -5, 99), 0));
	}
	std::vector<SettingRow> few{row("a", Section::Audio)};
	CHECK(near(scrollToReveal(few, 854, 480, 50, 0), 0)); // nothing to scroll
}

void testExtensible() {
	// "Adding a row is one entry": a Display Switch row (the debug overlay row of a later increment) and a Cycler land in their sections with no code change.
	std::vector<SettingRow> v{row("help", Section::Info), row("music", Section::Audio, Kind::Switch)};
	Layout before = layout(v, 854, 480);
	SettingRow overlay = row("overlay", Section::Display, Kind::Switch);
	overlay.get = [] { return true; };
	overlay.enabled = [] { return false; };
	overlay.subtitle = [] { return std::string("hint"); };
	CHECK(!overlay.isEnabled() && overlay.isOn() && overlay.subtitleText() == "hint");
	v.push_back(overlay);
	v.push_back(row("sort", Section::Display, Kind::Cycler));
	Layout after = layout(v, 854, 480);
	CHECK(after.order.size() == 4);
	CHECK(v[after.order[0]].id == "music" && v[after.order[1]].id == "overlay" && v[after.order[2]].id == "sort" && v[after.order[3]].id == "help");
	CHECK(after.headings.size() == 1 && after.headings[0].section == Section::Display); // Display now has two rows
	CHECK(before.headings.empty());
	// A row with no getters is safe: enabled, off, no subtitle.
	SettingRow bare;
	CHECK(bare.isEnabled() && !bare.isOn() && bare.subtitleText().empty());
	CHECK(std::string(sectionTitle(Section::Info)) == "INFO" && std::string(sectionTitle(Section::Audio)) == "AUDIO");
}

void testActivate() {
	int toggled = 0, acted = 0;
	for (Kind k : {Kind::Switch, Kind::Navigate, Kind::Cycler, Kind::Stepper}) {
		toggled = acted = 0;
		SettingRow r = row("x", Section::Audio, k);
		r.toggle = [&] { toggled++; };
		r.action = [&] { acted++; };
		r.activate();
		CHECK(toggled == (k == Kind::Switch ? 1 : 0) && acted == (k == Kind::Navigate ? 1 : 0)); // a Cycler steps (testCycler), a Stepper does nothing
		SettingRow empty = row("y", Section::Audio, k); // no functions set: nothing happens, nothing throws
		empty.activate();
	}
}

void testEmptyList() {
	const std::vector<SettingRow> none;
	for (float W : {854.0f, 640.0f}) {
		Layout l = layout(none, W, 480);
		CHECK(l.rect.empty() && l.order.empty() && l.headings.empty());
		CHECK(!l.scrolls() && near(l.scroll, 0) && near(l.maxScroll, 0));
		CHECK(near(l.viewTop, 56) && near(l.viewBottom, 480 - 64));
		CHECK(near(layout(none, W, 480, 300).scroll, 0));
		CHECK(near(scrollToReveal(none, W, 480, 40, 0), 0));
		CHECK(near(scrollToReveal(none, W, 480, 0, -1), 0));
	}
}

void testTextWidth() {
	CHECK(textWidth(614, Kind::Switch) < textWidth(614, Kind::Navigate)); // a switch and its label take more room than a chevron
	CHECK(textWidth(10, Kind::Switch) == 0);
	// The width is what is left of the row: more room in a wider row.
	CHECK(textWidth(614, Kind::Switch) > textWidth(460, Kind::Switch));
	CHECK(textWidth(614, Kind::Switch, kSwitchLabelWideW) < textWidth(614, Kind::Switch)); // a longer label leaves less room for the text
}

void testMusicRow() {
	bool has = true, on = true;
	std::string playing = "music/A song.ogg";
	int opened = 0;
	const SettingRow r = makeMusicRow({[&] { return has; }, [&] { return on; }, [&] { return playing; }, [&] { opened++; }});
	CHECK(r.id == "music" && r.title == "Music" && r.kind == Kind::Navigate && r.section == Section::Top && r.icon == Icon::Note);
	CHECK(r.isEnabled() && r.subtitleText() == "Now playing: A song.ogg" && r.subtitleIsOneLine());
	r.activate();
	CHECK(opened == 1);
	playing = "";
	CHECK(r.subtitleText() == "Loading..." && !r.subtitleIsOneLine());
	on = false;
	playing = "bgm.mp3";
	CHECK(r.subtitleText() == "Music is off." && !r.subtitleIsOneLine());
	// No music: still usable (the sound effects volume is behind it), and the hint wraps.
	has = false;
	CHECK(r.isEnabled() && r.subtitleText() == trc("settings.music.no_file") && !r.subtitleIsOneLine());
	CHECK(std::string(trc("settings.music.no_file")) == "Put .mp3 or .ogg files in the OpenShop music folder to play music.");
	CHECK(trackDisplayName("music/x.ogg") == "x.ogg" && trackDisplayName("bgm.mp3") == "bgm.mp3");
	// Missing callbacks never crash.
	const SettingRow empty = makeMusicRow({});
	CHECK(empty.isEnabled() && empty.subtitleText() == trc("settings.music.no_file"));
	empty.activate();
	std::vector<SettingRow> rows{r};
	CHECK(layout(rows, 854, 480).headings.empty());
}

void testHelpRow() {
	int opened = 0;
	const SettingRow h = makeHelpRow([&] { opened++; });
	CHECK(h.id == "help" && h.title == "Help" && h.kind == Kind::Navigate && h.section == Section::Info && h.icon == Icon::Help);
	CHECK(h.isEnabled() && h.subtitleText() == trc("settings.help.subtitle"));
	h.activate();
	CHECK(opened == 1);
	makeHelpRow({}).activate(); // an empty action never crashes
	// Listed first, it still comes after Background music, and with one row in each section there are no headings (the 4b headings are unchanged).
	const SettingRow m = makeMusicRow({});
	for (float w : {854.0f, 640.0f}) {
		std::vector<SettingRow> rows{h, m};
		const Layout l = layout(rows, w, 480);
		CHECK(l.order.size() == 2 && rows[l.order[0]].id == "music" && rows[l.order[1]].id == "help");
		CHECK(l.headings.empty() && !l.scrolls());
		// The subtitle fits in at most two lines' worth of room at 14 px (about 7 px a character): 53 characters in the text column.
		CHECK(textWidth(l.colW, Kind::Navigate) * 2 >= (float)std::string(trc("settings.help.subtitle")).size() * 7.5f);
	}
}

// M4 Increment 4d: the Credits row is one more entry, Info section, below Help, and the two Info rows now get the "INFO" heading.
void testCreditsRow() {
	int opened = 0;
	const SettingRow c = makeCreditsRow([&] { opened++; });
	CHECK(c.id == "credits" && c.title == "Credits" && c.kind == Kind::Navigate && c.section == Section::Info && c.icon == Icon::Heart);
	CHECK(c.isEnabled() && c.subtitleText() == trc("settings.credits.subtitle"));
	CHECK(std::string(trc("settings.credits.subtitle")) == "The Open Shop Channel, app authors, fonts and libraries");
	c.activate();
	CHECK(opened == 1);
	makeCreditsRow({}).activate(); // an empty action never crashes
	const SettingRow h = makeHelpRow({}), m = makeMusicRow({});
	for (float w : {854.0f, 640.0f}) {
		// Whatever the listing order, Background music, Help, Credits (the list order within Info).
		std::vector<SettingRow> rows{m, h, c};
		const Layout l = layout(rows, w, 480);
		CHECK(l.order.size() == 3 && rows[l.order[0]].id == "music" && rows[l.order[1]].id == "help" && rows[l.order[2]].id == "credits");
		CHECK(l.headings.size() == 1 && l.headings[0].section == Section::Info && std::string(sectionTitle(Section::Info)) == "INFO");
		CHECK(!l.scrolls());   // all three rows and the heading fit between the bars at 480 high
		CHECK(l.rect[2].bottom() <= l.viewBottom);
		CHECK(textWidth(l.colW, Kind::Navigate) * 2 >= (float)std::string(trc("settings.credits.subtitle")).size() * 7.5f);
		// No overlap between the rows.
		CHECK(l.rect[0].bottom() < l.rect[1].y && l.rect[1].bottom() < l.rect[2].y);
	}
}

// M4 Increment 28: the "Show apps on" row.
AppsDeviceView view(AppsDev resolved, bool sd, bool usb, bool busy = false, bool notSaved = false) {
	AppsDeviceView v;
	v.resolved = resolved; v.sdMounted = sd; v.usbMounted = usb; v.busy = busy; v.notSaved = notSaved;
	return v;
}

void testAppsDeviceRow() {
	AppsDeviceView v = view(AppsDev::Sd, true, true);
	std::vector<AppsDev> calls;
	int refused = 0;
	const SettingRow r = makeAppsDeviceRow({[&] { return v; }, [&](AppsDev d) { calls.push_back(d); }, [&] { refused++; }});
	CHECK(r.ownPressSound);
	CHECK(r.id == "appsdevice" && r.title == "Show apps on" && r.kind == Kind::Switch && r.section == Section::Downloads && r.icon == Icon::Storage);
	CHECK(r.labelW == kSwitchLabelWideW);
	// Both mounted, on the SD card: enabled, off, "SD card", the normal subtitle; A asks for the USB drive.
	CHECK(r.isEnabled() && !r.isOn() && std::string(r.switchLabel()) == "SD card" && r.subtitleText() == trc("settings.apps.subtitle"));
	r.activate();
	CHECK(calls.size() == 1 && calls[0] == AppsDev::Usb);
	// On the USB drive: on, "USB drive", and A goes back to the SD card.
	v = view(AppsDev::Usb, true, true);
	CHECK(r.isEnabled() && r.isOn() && std::string(r.switchLabel()) == "USB drive" && r.subtitleText() == trc("settings.apps.subtitle"));
	r.activate();
	CHECK(calls.size() == 2 && calls[1] == AppsDev::Sd);
	// No USB drive (including USB saved and the session fell back): "SD card", disabled, the fallback subtitle, A switches nothing.
	v = view(AppsDev::Sd, true, false);
	CHECK(!r.isEnabled() && !r.isOn() && std::string(r.switchLabel()) == "SD card" && r.subtitleText() == trc("settings.apps.no_usb"));
	r.activate();
	CHECK(calls.size() == 2);
	// No SD card: only "USB drive".
	v = view(AppsDev::Usb, false, true);
	CHECK(!r.isEnabled() && r.isOn() && std::string(r.switchLabel()) == "USB drive" && r.subtitleText() == trc("settings.apps.no_sd"));
	// Neither mounted.
	v = view(AppsDev::None, false, false);
	CHECK(!r.isEnabled() && r.subtitleText() == trc("settings.apps.none") && appsDeviceTarget(v) == AppsDev::None);
	// Busy beats everything: disabled with M3's own wording, whichever device is in use.
	for (AppsDev d : {AppsDev::Sd, AppsDev::Usb}) {
		v = view(d, true, true, true);
		CHECK(!r.isEnabled() && r.subtitleText() == "Finish or cancel downloads first" && r.isOn() == (d == AppsDev::Usb));
		r.activate();
	}
	v = view(AppsDev::Sd, true, false, true);
	CHECK(r.subtitleText() == trc("settings.apps.busy"));
	CHECK(calls.size() == 2); // activate() asks for nothing while busy
	CHECK(refused == 3);      // ... and reports each refusal, the one with no USB drive above included
	// The save failed: the switch worked for this session and the row says so; still switchable.
	v = view(AppsDev::Usb, true, true, false, true);
	CHECK(r.isEnabled() && r.isOn() && r.subtitleText() == trc("settings.apps.not_saved"));
	// Save failed beats the missing-device line.
	v = view(AppsDev::Sd, true, false, false, true);
	CHECK(!r.isEnabled() && r.subtitleText() == trc("settings.apps.not_saved"));
	// With both mounted the subtitle is the normal one on either device (USB with an SD card in included); busy, then not-saved, replace it.
	for (AppsDev d : {AppsDev::Sd, AppsDev::Usb}) {
		v = view(d, true, true);
		CHECK(r.subtitleText() == trc("settings.apps.subtitle"));
		v.notSaved = true;
		CHECK(r.subtitleText() == trc("settings.apps.not_saved"));
		v.busy = true;
		CHECK(r.subtitleText() == trc("settings.apps.busy"));
	}
	// Missing callbacks never crash.
	const SettingRow empty = makeAppsDeviceRow({});
	CHECK(!empty.isEnabled() && !empty.isOn() && empty.subtitleText() == trc("settings.apps.none"));
	empty.activate();
	CHECK(std::string(trc("settings.apps.no_usb")) == "No USB drive found. Showing the SD card.");
	// Placement: directly under Background music with Help and Credits after it, and no heading for a section with one row.
	const SettingRow music = makeMusicRow({});
	std::vector<SettingRow> rows{makeHelpRow({}), r, music, makeCreditsRow({})};
	for (float W : {854.0f, 640.0f}) {
		const Layout l = layout(rows, W, 480);
		CHECK(l.order.size() == 4 && l.order[0] == 2 && l.order[1] == 1 && l.order[2] == 0 && l.order[3] == 3);
		CHECK(l.headings.size() == 1 && l.headings[0].section == Section::Info);
		CHECK(near(l.rect[1].y - l.rect[2].bottom(), 14));
		CHECK(l.rect[1].w == l.rect[2].w && l.rect[1].h == kRowH);
		CHECK(l.scrolls()); // four rows and a heading are taller than the band; D-pad focus scrolls the rest into view
	}
}

// M4 Increment 28a: the "Check downloads" row.
void testCheckDownloadsRow() {
	bool on = true;
	int turnedOn = 0, asked = 0;
	const SettingRow r = makeCheckDownloadsRow({[&] { return on; }, [&] { turnedOn++; on = true; }, [&] { asked++; }});
	CHECK(r.id == "checkdownloads" && r.title == "Check downloads" && r.kind == Kind::Switch && r.section == Section::Downloads && r.icon == Icon::Checksum);
	CHECK(r.labelW == 0 && !r.switchLabel); // the standard On / Off switch
	// On: the normal subtitle, no warning; A only asks, and the setting is unchanged until the question is answered.
	CHECK(r.isEnabled() && r.isOn() && !r.isWarning() && r.subtitleText() == "Compares each download with the shop's checksum. A damaged file isn't installed.");
	r.activate();
	CHECK(asked == 1 && turnedOn == 0 && r.isOn());
	// Off: the warning subtitle; A turns it on with no question.
	on = false;
	CHECK(r.isEnabled() && !r.isOn() && r.isWarning() && r.subtitleText() == "Off: damaged downloads are installed anyway.");
	r.activate();
	CHECK(asked == 1 && turnedOn == 1 && r.isOn() && !r.isWarning());
	// Missing callbacks never crash; with no getter it reads as the default (on).
	const SettingRow empty = makeCheckDownloadsRow({});
	CHECK(empty.isOn() && !empty.isWarning() && empty.isEnabled());
	empty.activate();
	// The question's texts.
	CHECK(std::string(trc("settings.check.ask_title")) == "Turn off download checks?" && std::string(trc("button.cancel")) == "Cancel" && std::string(trc("settings.check.confirm")) == "Turn off");
	CHECK(std::string(trc("settings.check.ask_body")).find("\n\nWith this off, those files are installed anyway.") != std::string::npos);
	// Other rows never warn.
	CHECK(!makeMusicRow({}).isWarning() && !makeAppsDeviceRow({}).isWarning());
	// Placement: Background music, Show apps on, Check downloads, then INFO; two Downloads rows still draw no heading.
	std::vector<SettingRow> rows{makeMusicRow({}), makeAppsDeviceRow({}), r, makeHelpRow({}), makeCreditsRow({})};
	for (float W : {854.0f, 640.0f}) {
		const Layout l = layout(rows, W, 480);
		CHECK((l.order == std::vector<int>{0, 1, 2, 3, 4}));
		CHECK(l.headings.size() == 1 && l.headings[0].section == Section::Info);
		CHECK(near(l.rect[1].y - l.rect[0].bottom(), 14) && near(l.rect[2].y - l.rect[1].bottom(), 14));
		CHECK(l.rect[2].w == l.rect[1].w && l.rect[2].h == kRowH);
		CHECK(near(scrollToReveal(rows, W, 480, 0, 2), l.rect[2].bottom() + kBottomPad - l.viewBottom > 0 ? l.rect[2].bottom() + kBottomPad - l.viewBottom : 0));
	}
}

// M4 Increment 27: the two Catalog rows.
void testCatalogRows() {
	bool deprecated = true, unsupported = true;
	const SettingRow d = makeShowDeprecatedRow({[&] { return deprecated; }, [&](bool v) { deprecated = v; }});
	const SettingRow u = makeShowUnsupportedRow({[&] { return unsupported; }, [&](bool v) { unsupported = v; }});
	CHECK(d.id == "showdeprecated" && d.title == "Show deprecated apps" && d.kind == Kind::Switch && d.section == Section::Catalog && d.icon == Icon::Deprecated);
	CHECK(u.id == "showunsupported" && u.title == "Show apps for other consoles" && u.kind == Kind::Switch && u.section == Section::Catalog && u.icon == Icon::Console);
	CHECK(d.subtitleText() == trc("settings.deprecated.subtitle") && u.subtitleText() == trc("settings.unsupported.subtitle"));
	for (const SettingRow* r : {&d, &u}) CHECK(r->isEnabled() && r->isOn() && !r->isWarning() && r->labelW == 0 && !r->switchLabel);
	d.activate(); // each flips only its own setting, both ways
	CHECK(!deprecated && unsupported && !d.isOn() && u.isOn());
	u.activate();
	CHECK(!deprecated && !unsupported);
	d.activate();
	u.activate();
	CHECK(deprecated && unsupported);
	// Missing callbacks never crash; with no getter a row reads as the default (on).
	for (const SettingRow& r : {makeShowDeprecatedRow({}), makeShowUnsupportedRow({})}) {
		CHECK(r.isOn() && r.isEnabled());
		r.activate();
	}
	// Placement: after the Downloads rows, under a CATALOG heading, above INFO.
	std::vector<SettingRow> rows{makeMusicRow({}), makeAppsDeviceRow({}), makeCheckDownloadsRow({}), d, u, makeHelpRow({}), makeCreditsRow({})};
	for (float W : {854.0f, 640.0f}) {
		const Layout l = layout(rows, W, 480);
		CHECK((l.order == std::vector<int>{0, 1, 2, 3, 4, 5, 6}));
		CHECK(l.headings.size() == 2 && l.headings[0].section == Section::Catalog && l.headings[1].section == Section::Info);
		CHECK(std::string(sectionTitle(Section::Catalog)) == "CATALOG");
		CHECK(near(l.headings[0].y, l.rect[2].bottom() + kRowGap) && near(l.rect[3].y, l.headings[0].y + kHeadingH));
		CHECK(near(l.rect[4].y - l.rect[3].bottom(), kRowGap));
	}
}

// M4 Increment 2: the Debug overlay row.
void testDebugOverlayRow() {
	bool on = false;
	const SettingRow r = makeDebugOverlayRow({[&] { return on; }, [&](bool v) { on = v; }});
	CHECK(r.title == "Debug overlay" && r.subtitleText() == "Shows frame time and memory use at the top of the screen.");
	CHECK(r.icon == Icon::Chart && r.kind == Kind::Switch && r.section == Section::Advanced);
	CHECK(!r.isOn() && r.isEnabled() && !r.isWarning());
	r.activate();
	CHECK(on && r.isOn());
	r.activate();
	CHECK(!on);
	CHECK(!makeDebugOverlayRow({}).isOn()); // no getter: off
	// The last setting row above Help and Credits, whatever order the rows are listed in, and no heading of its own.
	const std::vector<SettingRow> rows{makeHelpRow({}), r, makeMusicRow({}), makeShowDeprecatedRow({}), makeShowUnsupportedRow({}), makeCreditsRow({})};
	for (float W : {854.0f, 640.0f}) {
		const Layout l = layout(rows, W, 480);
		CHECK((l.order == std::vector<int>{2, 3, 4, 1, 0, 5}));
		CHECK(l.headings.size() == 2 && l.headings[0].section == Section::Catalog && l.headings[1].section == Section::Info);
		CHECK(near(l.rect[1].y - l.rect[4].bottom(), kRowGap));
	}
}

} // namespace


// M4 Increment 6: the Stepper and Cycler models (the player's volumes and play mode).
void testStepper() {
	int v = 10, sets = 0;
	bool music = true;
	AudioRowHooks h;
	h.hasMusic = [&] { return music; };
	h.musicVolume = [&] { return v; };
	h.setMusicVolume = [&](int n) { v = n; sets++; };
	const SettingRow r = makeMusicVolumeRow(h);
	CHECK(r.kind == Kind::Stepper && r.title == "Music");
	CHECK(!r.adjust(1) && sets == 0);                 // already at the top: nothing is set
	CHECK(r.adjust(-1) && v == 9 && sets == 1);
	r.activate();                                     // A does nothing on a Stepper
	CHECK(v == 9 && sets == 1);
	CHECK(r.adjust(-20) && v == 0);
	CHECK(!r.adjust(-1) && v == 0);
	CHECK(r.adjust(1) && v == 1);
	music = false;
	CHECK(!r.isEnabled() && !r.adjust(1) && v == 1);
	// Sound effects need no music file.
	int sfx = 4;
	h.sfxVolume = [&] { return sfx; };
	h.setSfxVolume = [&](int n) { sfx = n; };
	const SettingRow e = makeSfxVolumeRow(h);
	CHECK(e.title == "Sound effects" && e.isEnabled() && e.adjust(1) && sfx == 5);
	// The pointer on a Stepper drawn by settingRow: only - and + do anything.
	const Rect card{51, 84, 538, 76};
	const StepRects s = stepRects(card, Kind::Stepper);
	CHECK(s.dec.right() <= s.value.x && s.value.right() <= s.inc.x && near(s.inc.right(), card.right() - kPadR));
	CHECK(clickDelta(e, card, s.dec.cx(), s.dec.cy()) == -1 && clickDelta(e, card, s.inc.cx(), s.inc.cy()) == 1);
	CHECK(clickDelta(e, card, s.value.cx(), s.value.cy()) == 0 && clickDelta(e, card, card.x + 100, card.cy()) == 0);
}

void testCycler() {
	using musiclib::PlayMode;
	PlayMode mode = PlayMode::InOrder;
	bool music = true;
	AudioRowHooks h;
	h.hasMusic = [&] { return music; };
	h.playMode = [&] { return mode; };
	h.setPlayMode = [&](PlayMode m) { mode = m; };
	const SettingRow r = makePlayModeRow(h);
	CHECK(r.kind == Kind::Cycler && r.options.size() == 3 && r.value() == 0);
	CHECK(std::string(r.options[0]) == "In order" && std::string(r.options[1]) == "Shuffle" && std::string(r.options[2]) == "Repeat one");
	r.activate();                                        // A goes forward
	CHECK(mode == PlayMode::Shuffle && r.value() == 1);
	CHECK(r.adjust(1) && mode == PlayMode::One);
	CHECK(r.adjust(1) && mode == PlayMode::InOrder);     // wraps
	CHECK(r.adjust(-1) && mode == PlayMode::One);        // and back
	CHECK(!r.adjust(3) && mode == PlayMode::One);        // a full turn changes nothing
	const Rect card{51, 84, 538, 76};
	const StepRects s = stepRects(card, Kind::Cycler);
	CHECK(clickDelta(r, card, s.dec.cx(), s.dec.cy()) == -1 && clickDelta(r, card, s.inc.cx(), s.inc.cy()) == 1);
	CHECK(clickDelta(r, card, card.x + 100, card.cy()) == 1);
	music = false;
	CHECK(!r.adjust(1) && mode == PlayMode::One);
	r.activate();
	CHECK(mode == PlayMode::One);
}

void testResetRow() {
	int asked = 0;
	const SettingRow r = makeResetRow([&] { asked++; });
	CHECK(r.id == "reset" && r.kind == Kind::Navigate && r.section == Section::Advanced && r.isEnabled());
	CHECK(r.title == "Reset to defaults" && r.subtitleText() == trc("settings.reset.subtitle"));
	r.activate();
	CHECK(asked == 1);
}

// The screen's real order: Music, the two Downloads rows (no headings), CATALOG, ADVANCED, INFO.
std::vector<SettingRow> allRows() {
	std::vector<SettingRow> rows;
	rows.push_back(makeMusicRow({}));
	rows.push_back(makeAppsDeviceRow({}));
	rows.push_back(makeCheckDownloadsRow({}));
	rows.push_back(makeShowDeprecatedRow({}));
	rows.push_back(makeShowUnsupportedRow({}));
	rows.push_back(makeDebugOverlayRow({}));
	rows.push_back(makeResetRow({}));
	rows.push_back(makeHelpRow({}));
	rows.push_back(makeCreditsRow({}));
	return rows;
}

void testFullOrderAndTrackClicks() {
	const std::vector<SettingRow> rows = allRows();
	for (float W : {640.0f, 854.0f}) {
		const float H = 480;
		const Layout top = layout(rows, W, H, 0);
		for (int i = 0; i < (int)rows.size(); i++) CHECK(top.order[i] == i);
		CHECK(top.headings.size() == 3 && top.headings[0].section == Section::Catalog && top.headings[1].section == Section::Advanced &&
		      top.headings[2].section == Section::Info); // no AUDIO heading: Music is the only audio row
		// A pointer alone, clicking the bar's track (a view less a row each time), gets every row wholly into view (M5 H5b).
		std::vector<bool> seen(rows.size(), false);
		float s = 0;
		int presses = 0;
		for (;; presses++) {
			const Layout l = layout(rows, W, H, s);
			for (size_t i = 0; i < rows.size(); i++)
				if (l.rect[i].y >= l.viewTop && l.rect[i].bottom() <= l.viewBottom) seen[i] = true;
			const int first = firstRowInView(l);
			CHECK(first >= 0 && l.rect[first].y >= l.viewTop - 0.5f && l.rect[first].bottom() <= l.viewBottom + 0.5f);
			if (s >= l.maxScroll - 0.5f) break;
			s = std::min(l.maxScroll, s + scrollPage(l.viewBottom - l.viewTop));
		}
		for (size_t i = 0; i < rows.size(); i++) CHECK(seen[i]);
		CHECK(presses > 0 && presses < 8);
	}
}

// M5 H5b: the Settings bar sits in the right margin, inside the view, clear of the rows at both sizes and widths.
void testScrollBarPlace() {
	const std::vector<SettingRow> rows = allRows();
	for (float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		for (float W : {640.0f, 854.0f}) {
			const Layout l = layout(rows, W, 480);
			const Rect card = scrollBarCard(l, W);
			const float viewH = l.viewBottom - l.viewTop;
			const scrollpane::Bar b = scrollpane::barGeom(card, 0, viewH, l.contentH, scrollpane::kBarWideW);
			CHECK(b.shows() && near(b.maxScroll, l.maxScroll));
			CHECK(b.hit.x >= l.colX + l.colW && b.hit.right() <= W);
			CHECK(b.track.y >= l.viewTop && b.track.bottom() <= l.viewBottom);
			CHECK(scrollPage(viewH) > 0 && scrollPage(viewH) < viewH);
		}
	}
	textsize::setScale(1.0f);
}

// M4 Increment 9: the Text size row shows the saved choice, says so while it differs from the running size, and sits under Check downloads.
void testTextSizeRow() {
	bool saved = false;
	int sets = 0;
	const SettingRow r = makeTextSizeRow({[&] { return saved; }, [&](bool v) { saved = v; sets++; }});
	CHECK(r.id == "textsize" && r.title == "Text size" && r.kind == Kind::Cycler && r.section == Section::Display && r.icon == Icon::TextSize && r.isEnabled());
	CHECK(r.options.size() == 2 && std::string(r.options[0]) == "Normal" && std::string(r.options[1]) == "Large");
	CHECK(r.value() == 0 && r.subtitleText() == "Makes the text easier to read. A change applies the next time you start OpenShop.");
	r.activate();
	CHECK(saved && sets == 1 && r.value() == 1 && r.subtitleText() == "Restart OpenShop to use the new text size.");
	CHECK(textsize::scale() == 1.0f); // nothing on screen changes size
	CHECK(r.otherSubtitles == (std::vector<std::string>{trc("settings.text.subtitle"), trc("settings.text.restart")})); // the row is sized for both
	CHECK(r.adjust(1) && !saved && r.value() == 0 && r.subtitleText() == trc("settings.text.subtitle"));
	CHECK(r.adjust(-1) && saved);
	// running Large: the saved Large is the running one, Normal is the pending one
	textsize::setScale(textsize::kLargeScale);
	CHECK(r.subtitleText() == trc("settings.text.subtitle"));
	saved = false;
	CHECK(r.subtitleText() == trc("settings.text.restart"));
	textsize::setScale(1.0f);
	CHECK(std::string(trc("settings.reset.body")) ==
	      "Music, volume, download checks, app lists, text size and the debug overlay go back to how they started. Show apps on stays as it is.");
}

// The whole list at both sizes: the order, the headings, and Large's geometry.
void testLargeGeometry() {
	std::vector<SettingRow> rows = allRows();
	rows.insert(rows.begin() + 3, makeTextSizeRow({}));
	for (float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		const bool large = scale > 1;
		if (large) rows[3].subtitleLines = 3;
		for (float W : {640.0f, 854.0f}) {
			const Layout l = layout(rows, W, 480);
			for (int i = 0; i < (int)rows.size(); i++) CHECK(l.order[i] == i);
			CHECK(l.headings.size() == 3 && l.headings[0].section == Section::Catalog); // Text size adds no heading
			CHECK(near(l.rect[3].y - l.rect[2].bottom(), kRowGap));
			CHECK(near(l.rect[0].x, W < 800 ? (large ? 40 : 51) : 120));
			CHECK(near(l.rect[0].h, large ? 90 : 76) && near(l.rect[3].h, large ? 112 : 76));
			// every row can be brought wholly into view
			for (int i = 0; i < (int)rows.size(); i++) {
				const Layout s = layout(rows, W, 480, scrollToReveal(rows, W, 480, 0, i));
				CHECK(s.rect[i].y >= s.viewTop && s.rect[i].bottom() <= s.viewBottom);
			}
		}
	}
	textsize::setScale(1.0f);
}

void testPicker() {
	CHECK(pickerPerPage(480) == 6);
	CHECK(pickerPages(0, 6) == 1 && pickerPages(6, 6) == 1 && pickerPages(7, 6) == 2 && pickerPages(200, 6) == 34);
	CHECK(kPickTop + 6 * kPickH + 5 * kPickGap <= 480 - 64);
}

int main() {
	testDebugOverlayRow();
	testCatalogRows();
	testCheckDownloadsRow();
	testAppsDeviceRow();
	testCreditsRow();
	testHelpRow();
	testMusicRow();
	testOneRow();
	testThreeRows();
	testInfoLastAndHeadings();
	testScroll();
	testReveal();
	testExtensible();
	testActivate();
	testEmptyList();
	testTextWidth();
	testStepper();
	testCycler();
	testResetRow();
	testFullOrderAndTrackClicks();
	testScrollBarPlace();
	testTextSizeRow();
	testLargeGeometry();
	testPicker();
	return checkReport("settings_rows_test");
}
