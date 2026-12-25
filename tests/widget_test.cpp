// SPDX-License-Identifier: GPL-3.0-or-later
// Increment 18 Part 4, the text cache and the hover-width fixes through the REAL Text and widgets (software renderer, no display):
//  - hovering a pill or a progress capsule whose label does not fit makes no new text textures (the label is cut to the control at rest, not to the
//    rectangle that grows under the pointer; the first version made one texture per frame of the hover animation);
//  - Text::endFrame's age sweep: a string drawn once stays 30 s and is gone soon after; an idle screen that keeps making new strings stays bounded.
// ListScreen's rows and Home's tiles use the same rule but are private to their screens; they were checked by perf=1 on the PC (see the Part 4 notes).
#include <SDL.h>

#include <string>

#include "Check.h"
#include "audio/Audio.h"
#include "gfx/Gfx.h"
#include "gfx/Text.h"
#include "install/Messages.h"
#include "screens/CreditsContent.h"
#include "screens/LicenseContent.h"
#include "ui/CreditsLayout.h"
#include "ui/LicenseLayout.h"
#include "ui/ScrollPane.h"
#include "ui/SettingsRows.h"
#include "ui/Ui.h"
#include "ui/Widgets.h"

namespace audio {
int gPlays = 0;
Sfx gLastSfx = Sfx::Hover;
void play(Sfx s) { gPlays++; gLastSfx = s; }
} // namespace audio

namespace {
constexpr int kW = 640, kH = 480;

struct Env {
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, kW, kH, 32, SDL_PIXELFORMAT_RGBA32);
	SDL_Renderer* r = SDL_CreateSoftwareRenderer(s);
	Gfx g;
	Text t;
	Ui ui{g, t};
	Env() {
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		g.attachForTest(r, kW, kH, 1.0f);
		CHECK(t.init(r, 1.0f));
		ui.inputEnabled = true;
	}
	~Env() {
		t.shutdown();
		g.shutdown();
		SDL_FreeSurface(s);
	}
	Input pointerAt(float x, float y, bool moved) {
		Input in;
		in.pointerValid = true;
		in.px = x;
		in.py = y;
		in.pointerMoved = moved;
		return in;
	}
};

const std::string kLong = "An application name that is much too long to fit in the little button it is drawn in";

void testHoverMakesNoText() {
	const Rect r{100, 100, 160, 44};
	const Id id = makeId("test:pill");
	for (bool progress : {false, true}) {
		Env env;
		auto step = [&](const Input& in) {
			env.ui.beginFrame(in, 1.0f / 60);
			if (progress) progressCapsule(env.ui, id, r, kLong, 0.4f, "40%", 16);
			else pillButton(env.ui, id, r, kLong, {.fontSize = 17});
			env.t.endFrame();
		};
		for (int i = 0; i < 3; i++) step(env.pointerAt(5, 5, i == 0)); // pointer elsewhere: the control at rest
		const size_t rest = env.t.cacheCount();
		CHECK(rest >= 1);
		for (int i = 0; i < 40; i++) step(env.pointerAt(180, 120, i == 0)); // pointer over it: the hover animation runs
		CHECK(env.ui.hover(id) > 0.9f);
		CHECK(env.t.cacheCount() == rest); // no new text texture while the control grew
		for (int i = 0; i < 40; i++) step(env.pointerAt(5, 5, i == 0));
		CHECK(env.ui.hover(id) < 0.1f && env.t.cacheCount() == rest);
	}
}

// The mechanism, for contrast: the same label cut at the widths a growing control would give makes a new texture for each width that cuts differently.
void testGrowingWidthMakesText() {
	Env env;
	std::string seen;
	size_t before = 0;
	for (int w = 120; w <= 130; w++) {
		env.t.drawIn(Font::Bold, 17, kLong, {10, 10, (float)w, 30}, Color{0, 0, 0});
		env.t.endFrame();
		if (w == 120) before = env.t.cacheCount();
	}
	CHECK(env.t.cacheCount() > before); // several widths, several strings: what hovering used to do on every frame
}

void testAgeSweep() {
	Env env;
	env.t.draw(Font::Medium, 16, "kept for a while", 10, 10, Color{0, 0, 0});
	CHECK(env.t.cacheCount() == 1);
	for (int i = 0; i < 1790; i++) env.t.endFrame(); // not drawn again: still cached after almost 30 s (a trip to a detail page and back)
	CHECK(env.t.cacheCount() == 1);
	for (int i = 0; i < 100; i++) env.t.endFrame();   // past 1800 frames and a sweep (every 60 frames)
	CHECK(env.t.cacheCount() == 0);
	CHECK(env.t.cacheBytes() == 0);

	// An idle screen that makes a new string every 40 frames (the debug log screen) for 10 minutes: bounded near 30 s of strings.
	size_t peak = 0;
	for (int f = 1; f <= 36000; f++) {
		if (f % 40 == 0) env.t.draw(Font::Medium, 14, "line number " + std::to_string(f) + " of an endless log", 10, 10, Color{0, 0, 0});
		env.t.endFrame();
		peak = std::max(peak, env.t.cacheCount());
	}
	CHECK(peak <= (1800 + 60) / 40 + 2 && peak >= 40);
}

// Increment 19 (user decision 2026-12-18): the Replace question is NEVER trimmed. install::replaceTextFits uses a width that must never be below the real one; here it
// is checked against the REAL Text::wrap (maxLines = 0 never cuts): whatever it calls "fits" wraps into at most kReplaceBodyLines lines (the footnote into one) at the
// dialog's body width, so the dialog's " ..." marker can never appear. Names are made of the widest and narrowest letters, digits, spaces and non-ASCII characters.
std::string wrappedTrim(Text& t, const install::ConfirmText& c, size_t* bodyLines, size_t* footLines) {
	size_t total = 0, at = 0;
	std::string all;
	for (;;) {
		const size_t br = c.message.find("\n\n", at);
		const std::string part = c.message.substr(at, br == std::string::npos ? br : br - at);
		if (!part.empty()) {
			const std::vector<std::string> v = t.wrap(Font::Medium, install::kReplaceBodyPt, part, install::kReplaceBodyW, 0);
			total += v.size();
			for (const std::string& l : v) all += l;
		}
		if (br == std::string::npos) break;
		at = br + 2;
	}
	*bodyLines = total;
	*footLines = t.wrap(Font::Medium, 15, c.footnote, install::kReplaceBodyW, 0).size();
	return all;
}

void testReplaceNeverTrimmed() {
	Env env;
	unsigned seed = 12345;
	auto rnd = [&](unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; };
	const char* alphabets[] = {"WMwm@%", "iIl1.,:;' ", "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", "aA _-.WiMl", "a\xc3\xa9\xe6\x97\xa5 b"};
	auto word = [&](size_t len) {
		const char* a = alphabets[rnd(6)];
		std::string al = a, out;
		// the non-ASCII alphabet is handled as whole characters
		std::vector<std::string> chars;
		for (size_t i = 0; i < al.size();) {
			size_t n = (unsigned char)al[i] < 0x80 ? 1 : (unsigned char)al[i] < 0xE0 ? 2 : 3;
			chars.push_back(al.substr(i, n));
			i += n;
		}
		for (size_t i = 0; i < len; i++) out += chars[rnd((unsigned)chars.size())];
		return out;
	};
	// the measure itself: never below the real width, for words of any shape, at the body size and at the notice's 17 pt
	for (int pt : {15, 17})
		for (int i = 0; i < 3000; i++) {
			const std::string w = word(1 + rnd(60));
			const int real = env.t.width(Font::Medium, pt, w), est = install::replaceWidthUpperBound(w, pt);
			CHECK(est >= real);
			if (est < real) std::printf("DBG width est=%d real=%d pt=%d [%s]\n", est, real, pt, w.c_str());
		}
	size_t fitted = 0, refused = 0;
	for (int i = 0; i < 4000; i++) {
		install::ReplaceOwner o;
		o.slug = "x";
		o.name = word(1 + rnd(90));
		const size_t nShared = 1 + rnd(5);
		for (size_t k = 0; k < nShared; k++) o.shared.push_back(word(1 + rnd(24)));
		const std::string newName = word(1 + rnd(90));
		const bool dl = rnd(2) == 0;
		const install::ConfirmText c = install::replaceConfirmText(newName, o, install::Device::Sd, "sd", dl, rnd(3), 3);
		if (!install::replaceTextFits(c)) { refused++; continue; }
		fitted++;
		size_t body = 0, foot = 0;
		wrappedTrim(env.t, c, &body, &foot);
		CHECK(body <= (size_t)install::kReplaceBodyLines && foot == 1);
		if (!(body <= (size_t)install::kReplaceBodyLines && foot == 1)) std::printf("DBG body=%zu foot=%zu\n%s\n%s\n", body, foot, c.message.c_str(), c.footnote.c_str());
	}
	CHECK(fitted > 200 && refused > 200); // both outcomes happen: the check is neither always-yes nor always-no
	// the longest name that is still allowed through, for several letter shapes, wraps within the limit; one more is refused or also fits
	for (const char* ch : {"x", "W", "i", "m", "a"}) {
		size_t last = 0;
		for (size_t n = 1; n < 500; n++) {
			install::ReplaceOwner o;
			o.slug = "x";
			o.name = std::string(n, ch[0]);
			o.shared = {"wiimc"};
			const install::ConfirmText c = install::replaceConfirmText("WiiMC-SS", o, install::Device::Sd, "sd");
			if (!install::replaceTextFits(c)) break;
			last = n;
			size_t body = 0, foot = 0;
			wrappedTrim(env.t, c, &body, &foot);
			CHECK(body <= (size_t)install::kReplaceBodyLines && foot == 1);
		}
		CHECK(last >= 40);
	}
}
} // namespace

// M4 Increment 4a: the Settings row through the real Text. The music subtitle wraps to two lines at 854 and still fits two lines at 640 (never cut with
// "..."), the row activates on A and on a click but never on 1, and a disabled row plays the error sound instead.
settingsrows::SettingRow musicRow(bool* on, bool enabled) {
	settingsrows::SettingRow r;
	r.id = "music";
	r.icon = Icon::Note;
	r.title = "Background music";
	r.subtitle = [] { return std::string("Plays bgm.mp3 from the OpenShop folder. Press 1 anywhere to switch it."); };
	r.kind = settingsrows::Kind::Switch;
	r.get = [on] { return *on; };
	r.toggle = [on] { *on = !*on; };
	r.enabled = [enabled] { return enabled; };
	return r;
}

void testSettingRowSubtitle() {
	using namespace settingsrows;
	Env env;
	bool on = true;
	const SettingRow row = musicRow(&on, true);
	const std::string sub = row.subtitleText();
	const int w854 = (int)textWidth(854 - 2 * columnInset(854), Kind::Switch);
	const int w640 = (int)textWidth(640 - 2 * columnInset(640), Kind::Switch);
	CHECK(env.t.wrap(Font::Medium, kSubtitlePt, sub, w854, 0).size() == 2); // the approved look: two lines at 16:9
	CHECK(env.t.wrap(Font::Medium, kSubtitlePt, sub, w640, 0).size() <= 2); // 4:3: nothing cut
	CHECK(env.t.width(Font::Bold, kTitlePt, row.title) <= w640);
	// The help hint for a missing music file and the longest planned subtitles also fit two lines at 4:3.
	CHECK(env.t.wrap(Font::Medium, kSubtitlePt, "Put bgm.mp3 in the OpenShop folder to play music.", w640, 0).size() <= 2);
}

// M4 Increment 28: the Show apps on row's two labels fit their column, and its subtitles fit two lines, at 4:3 and 16:9 with the real font.
void testAppsDeviceRowFits() {
	using namespace settingsrows;
	Env env;
	for (float W : {854.0f, 640.0f}) {
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Switch, kSwitchLabelWideW);
		for (const char* sub : {kAppsDeviceSubtitle, kAppsDeviceNoUsb, kAppsDeviceNoSd, kAppsDeviceNone, kAppsDeviceBusy, kAppsDeviceNotSaved})
			CHECK(env.t.wrap(Font::Medium, kSubtitlePt, sub, tw, 0).size() <= 2);
		CHECK(env.t.width(Font::Bold, kTitlePt, "Show apps on") <= tw);
	}
	for (const char* label : {"SD card", "USB drive"}) CHECK(env.t.width(Font::Bold, kLabelPt, label) <= kSwitchLabelWideW);
}

// M4 Increment 27: the Catalog rows' titles fit their column (never cut with "...") and their subtitles fit two lines, at 4:3 and 16:9.
void testCatalogRowsFit() {
	using namespace settingsrows;
	Env env;
	for (float W : {854.0f, 640.0f}) {
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Switch);
		for (const SettingRow& r : {makeShowDeprecatedRow({}), makeShowUnsupportedRow({})}) {
			const int titleW = env.t.width(Font::Bold, kTitlePt, r.title);
			const size_t lines = env.t.wrap(Font::Medium, kSubtitlePt, r.subtitleText(), tw, 0).size();
			std::printf("catalog row %s at %g: title %d of %d px, subtitle %zu line(s)\n", r.id.c_str(), W, titleW, tw, lines);
			CHECK(titleW <= tw);
			CHECK(lines <= 2);
		}
	}
}

// M4 Increment 4d: the Credits row's subtitle fits two lines at 4:3; the Credits layout with the REAL font fits its columns at 640 and 854; a licence
// text laid out with the real font never overflows the column, finishes in slices, and drawing a screenful makes only a screenful of text textures.
void testCreditsAndLicenses() {
	using namespace settingsrows;
	Env env;
	const int w640 = (int)textWidth(640 - 2 * columnInset(640), Kind::Navigate);
	CHECK(env.t.wrap(Font::Medium, kSubtitlePt, kCreditsSubtitle, w640, 0).size() <= 2);
	CHECK(env.t.width(Font::Bold, kTitlePt, "Credits") <= w640);

	Text* text = &env.t;
	auto measure = [text](creditslayout::Style st, std::string_view str) {
		const auto sp = creditslayout::spec(st);
		return text->width(sp.bold ? Font::Bold : Font::Medium, sp.pt, str);
	};
	for (float viewW : {392.0f, 606.0f}) {   // the text area of the card at 640 and 854
		const float width = viewW - scrollpane::kScrollGap;
		const creditslayout::Doc d = creditslayout::build(creditscontent::header(), creditscontent::blocks(), creditscontent::fineLine(), width, measure);
		const float colW = std::floor((width - creditslayout::kColGap) / 2);
		for (const creditslayout::Run& r : d.runs) {
			const float w = (float)measure(r.style, r.text);
			CHECK(r.x + w <= width + 1.0f);
			if (r.style == creditslayout::Style::Body) CHECK(w <= colW + 1.0f);
		}
		std::printf("credits layout: view %g wide -> %g high (%zu runs); card text area at 480 high is %d\n", viewW, d.height, d.runs.size(), 480 - 80 - 76 - 36);
	}

	// Every licence text with the real font, at 640 and 854: each line fits, and a screenful of lines makes a screenful of textures.
	auto flowMeasure = [text](std::string_view str) { return text->width(Font::Medium, licenselayout::kPt, str); };
	for (int i = 0; i < licensecontent::count(); i++) {
		for (float screenW : {640.0f, 854.0f}) {
			const float width = screenW - 254 - 24 - 2 * 14 - scrollpane::kScrollGap;   // the Licenses card, less its side padding and the scroll gap (334 - 8 wide at 640)
			licenselayout::Flow f(licensecontent::entry(i).text, width, flowMeasure);
			int steps = 0;
			while (!f.done() && steps < 100000) { f.step([] { return true; }); steps++; }
			CHECK(f.done() && steps > 20);
			float over = 0;
			for (const licenselayout::Line& l : f.lines()) { const float o = (float)flowMeasure(l.text) - (width - l.indent); if (o > 1) std::printf("over %g: [%s]\n", o, l.text.c_str()); over = std::max(over, o); }
			std::printf("licenses: %s at %g wide: widest overshoot %g px, %zu lines, %d slices\n", licensecontent::entry(i).id, width, over, f.lines().size(), steps);
			CHECK(over <= 1.0f);   // each finished line is measured whole and the paragraph wrapped again narrower when one is too wide
			if (i == 0 && screenW == 640.0f) {
				const size_t before = env.t.cacheCount();
				for (int k = 100; k < 100 + 16 && k < (int)f.lines().size(); k++)
					if (!f.lines()[(size_t)k].text.empty()) env.t.draw(Font::Medium, licenselayout::kPt, f.lines()[(size_t)k].text, 0, 0, theme::text);
				CHECK(env.t.cacheCount() - before <= 16);
			}
		}
	}
}

void testSettingRowInput() {
	using namespace settingsrows;
	for (bool enabled : {true, false}) {
		Env env;
		bool on = false;
		const SettingRow row = musicRow(&on, enabled);
		const Rect r{51, 84, 538, 76};
		const Id id = makeId("test:row");
		auto step = [&](Input in) {
			env.ui.beginFrame(in, 1.0f / 60);
			const bool a = settingRow(env.ui, id, r, row);
			env.t.endFrame();
			return a;
		};
		for (int i = 0; i < 3; i++) step(env.pointerAt(300, 120, i == 0)); // the pointer rests on the row: it has focus
		CHECK(env.ui.focused(id));
		// `1` never activates it.
		Input one = env.pointerAt(300, 120, false);
		one.pressed = BTN_ONE;
		audio::gPlays = 0;
		CHECK(!step(one));
		CHECK(audio::gPlays == 0);
		// A activates an enabled row (with the select sound); a disabled row reports nothing and plays the error sound.
		Input a = env.pointerAt(300, 120, false);
		a.pressed = BTN_CONFIRM;
		audio::gPlays = 0;
		const bool got = step(a);
		CHECK(got == enabled);
		CHECK(audio::gPlays == 1);
		CHECK(audio::gLastSfx == (enabled ? audio::Sfx::Select : audio::Sfx::Error));
		// A click outside the row does not reach it.
		Input away = env.pointerAt(5, 5, true);
		away.pressed = BTN_CONFIRM;
		CHECK(!step(away));
	}
}

// Both flat row icons draw something (a non-empty mask), and not the whole box (a real shape).
void testRowIconsDraw() {
	for (Icon icon : {Icon::Help, Icon::Heart, Icon::Storage, Icon::Checksum, Icon::Deprecated, Icon::Console}) {
		Env env;
		SDL_FillRect(env.s, nullptr, 0);
		env.g.icon(icon, {100, 100, 32, 32}, Color{255, 255, 255, 255});
		int lit = 0;
		for (int y = 100; y < 132; y++)
			for (int x = 100; x < 132; x++)
				if (static_cast<const uint8_t*>(env.s->pixels)[y * env.s->pitch + x * 4 + 3] > 0) lit++;
		CHECK(lit > 100 && lit < 32 * 32);
	}
}

void testSettingRowViewBand() {
	using namespace settingsrows;
	Env env;
	bool on = false;
	const SettingRow row = musicRow(&on, true);
	const Rect r{51, 380, 538, 76};               // 380..456; the bottom bar starts at 416
	const Rect band{0, 56, 640, 416 - 56};
	const Id id = makeId("test:clipped");
	auto step = [&](Input in) {
		env.ui.beginFrame(in, 1.0f / 60);
		const bool a = settingRow(env.ui, id, r, row, band);
		env.t.endFrame();
		return a;
	};
	// A pointer inside the bar part of the row: no hover, no click.
	for (int i = 0; i < 3; i++) step(env.pointerAt(300, 440, i == 0));
	CHECK(!env.ui.focused(id));
	CHECK(!step(env.pointerAt(300, 440, true)));
	Input click = env.pointerAt(300, 440, false);
	click.pressed = BTN_CONFIRM;
	CHECK(!step(click));
	// The visible part works.
	for (int i = 0; i < 3; i++) step(env.pointerAt(300, 400, i == 0));
	CHECK(env.ui.focused(id));
	Input ok = env.pointerAt(300, 400, false);
	ok.pressed = BTN_CONFIRM;
	CHECK(step(ok));
	// A row entirely out of view cannot be reached by the pointer, and draws nothing.
	Env e2;
	const Rect gone{51, 500, 538, 76};
	e2.ui.beginFrame(e2.pointerAt(300, 520, true), 1.0f / 60);
	CHECK(!settingRow(e2.ui, id, gone, row, band));
	e2.ui.beginFrame(e2.pointerAt(300, 520, true), 1.0f / 60);
	CHECK(!settingRow(e2.ui, id, gone, row, band));
	CHECK(!e2.ui.focused(id));
}

void testSwitchKnobGlides() {
	Env env;
	// The first call starts at the target (a switch that is on when its screen opens does not slide), then glides to the new one.
	const Id id = makeId("test:knob");
	env.ui.beginFrame(env.pointerAt(5, 5, false), 1.0f / 60);
	CHECK(env.ui.ease(id, 1.0f) == 1.0f);
	float prev = 1.0f;
	for (int i = 0; i < 10; i++) {
		env.ui.beginFrame(env.pointerAt(5, 5, false), 1.0f / 60);
		const float v = env.ui.ease(id, 0.0f);
		CHECK(v < prev && v > 0.0f);
		prev = v;
	}
	for (int i = 0; i < 120; i++) { env.ui.beginFrame(env.pointerAt(5, 5, false), 1.0f / 60); prev = env.ui.ease(id, 0.0f); }
	CHECK(prev < 0.001f);
	// Drawing the switch at either end makes no per-frame textures.
	const size_t masks = (size_t)env.g.masksCreated();
	for (float t : {0.0f, 0.5f, 1.0f}) { toggleSwitch(env.ui, {10, 10, 64, 34}, t > 0.5f, true, t); toggleSwitch(env.ui, {10, 60, 64, 34}, true, false, t); }
	const size_t after = (size_t)env.g.masksCreated();
	for (float t : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) toggleSwitch(env.ui, {10, 10, 64, 34}, t > 0.5f, true, t);
	CHECK((size_t)env.g.masksCreated() == after && after >= masks);
}

int main() {
	SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
	testHoverMakesNoText();
	testGrowingWidthMakesText();
	testAgeSweep();
	testReplaceNeverTrimmed();
	testSettingRowSubtitle();
	testAppsDeviceRowFits();
	testCatalogRowsFit();
	testCreditsAndLicenses();
	testSettingRowInput();
	testSettingRowViewBand();
	testRowIconsDraw();
	testSwitchKnobGlides();
	return checkReport("widget_test");
}
