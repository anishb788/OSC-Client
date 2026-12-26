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
#include "gfx/TextSize.h"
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
			const std::vector<std::string> v = t.wrap(Font::Medium, install::replaceBodyPt(), part, install::kReplaceBodyW, 0);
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
// M4 Increment 8: every role is today's size at scale 1, and setScale() reaches pt(), the pure layouts and the default button label.
void testTextSizeRoles() {
	using textsize::Role;
	const std::pair<Role, int> sizes[] = {{Role::Tiny, 11}, {Role::Micro, 12}, {Role::Caption, 13}, {Role::Hint, 14}, {Role::Body, 15}, {Role::Item, 16},
	                                      {Role::Control, 17}, {Role::Emphasis, 18}, {Role::Prominent, 19}, {Role::Action, 20}, {Role::DialogTitle, 22},
	                                      {Role::ScreenTitle, 24}, {Role::Headline, 26}, {Role::Logo, 40}};
	CHECK(textsize::scale() == 1.0f);
	for (const auto& [role, pt] : sizes) CHECK(textsize::pt(role) == pt);
	CHECK(licenselayout::lineH() == 20.0f);
	textsize::setScale(1.2f);
	CHECK(textsize::pt(Role::Body) == 18);
	CHECK(settingsrows::subtitlePt() == 17);
	CHECK(licenselayout::lineH() == std::round(17 * 1.4f));
	CHECK(PillSpec{}.fontSize == 22);
	textsize::setScale(1.0f);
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
	CHECK(env.t.wrap(Font::Medium, subtitlePt(), sub, w854, 0).size() == 2); // the approved look: two lines at 16:9
	CHECK(env.t.wrap(Font::Medium, subtitlePt(), sub, w640, 0).size() <= 2); // 4:3: nothing cut
	CHECK(env.t.width(Font::Bold, titlePt(), row.title) <= w640);
}

// M4 Increment 28: the Show apps on row's two labels fit their column, and its subtitles fit two lines, at 4:3 and 16:9 with the real font.
void testAppsDeviceRowFits() {
	using namespace settingsrows;
	Env env;
	for (float W : {854.0f, 640.0f}) {
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Switch, kSwitchLabelWideW);
		for (const char* sub : {kAppsDeviceSubtitle, kAppsDeviceNoUsb, kAppsDeviceNoSd, kAppsDeviceNone, kAppsDeviceBusy, kAppsDeviceNotSaved})
			CHECK(env.t.wrap(Font::Medium, subtitlePt(), sub, tw, 0).size() <= 2);
		CHECK(env.t.width(Font::Bold, titlePt(), "Show apps on") <= tw);
	}
	for (const char* label : {"SD card", "USB drive"}) CHECK(env.t.width(Font::Bold, labelPt(), label) <= kSwitchLabelWideW);
}

// M4 Increment 27: the Catalog rows' titles fit their column (never cut with "...") and their subtitles fit two lines, at 4:3 and 16:9.
void testCatalogRowsFit() {
	using namespace settingsrows;
	Env env;
	for (float W : {854.0f, 640.0f}) {
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Switch);
		for (const SettingRow& r : {makeShowDeprecatedRow({}), makeShowUnsupportedRow({})}) {
			const int titleW = env.t.width(Font::Bold, titlePt(), r.title);
			const size_t lines = env.t.wrap(Font::Medium, subtitlePt(), r.subtitleText(), tw, 0).size();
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
	CHECK(env.t.wrap(Font::Medium, subtitlePt(), kCreditsSubtitle, w640, 0).size() <= 2);
	CHECK(env.t.width(Font::Bold, titlePt(), "Credits") <= w640);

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
	auto flowMeasure = [text](std::string_view str) { return text->width(Font::Medium, licenselayout::pointSize(), str); };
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
					if (!f.lines()[(size_t)k].text.empty()) env.t.draw(Font::Medium, licenselayout::pointSize(), f.lines()[(size_t)k].text, 0, 0, theme::text);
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

// M4 Increment 6: a Stepper and a Cycler through the real Ui: left / right on the focused row, A, the pointer on - and +, and a pointer-only item
// (the scroll arrows) that the D-pad never moves to.
void testStepAndCycle() {
	using namespace settingsrows;
	Env env;
	int v = 5, mode = 0;
	SettingRow step;
	step.id = "step";
	step.title = "Music volume";
	step.kind = Kind::Stepper;
	step.value = [&] { return v; };
	step.set = [&](int n) { v = n; };
	SettingRow cyc;
	cyc.id = "cyc";
	cyc.title = "Play mode";
	cyc.kind = Kind::Cycler;
	cyc.options = {"In order", "Shuffle", "Repeat one"};
	cyc.value = [&] { return mode; };
	cyc.set = [&](int n) { mode = n; };
	const Rect r1{51, 84, 538, 76}, r2{51, 174, 538, 76}, arrow{597, 64, 36, 56};
	const Id a = makeId("t:step"), b = makeId("t:cyc"), c = makeId("t:arrow");
	bool arrowHit = false;
	auto frame = [&](Input in) {
		env.ui.beginFrame(in, 1.0f / 60);
		CHECK(!settingRow(env.ui, a, r1, step)); // never asks the screen to activate
		CHECK(!settingRow(env.ui, b, r2, cyc));
		env.ui.pointerOnlyNext();
		if (arrowButton(env.ui, c, arrow, Icon::ChevronUp)) arrowHit = true;
		env.ui.setDefaultFocus(a);
		env.t.endFrame();
	};
	auto press = [&](uint32_t bits) {
		Input in;
		in.pressed = in.repeat = bits;
		frame(in);
	};
	frame(Input{});
	press(BTN_DOWN); // the D-pad arrives on the default row
	CHECK(env.ui.focused(a) && v == 5);
	press(BTN_RIGHT);
	CHECK(v == 6 && env.ui.focused(a)); // the arrow to the right did not take the focus
	audio::gPlays = 0;
	press(BTN_LEFT);
	CHECK(v == 5 && audio::gPlays == 1 && audio::gLastSfx == audio::Sfx::Select);
	audio::gPlays = 0;
	press(BTN_CONFIRM); // A does nothing on a Stepper, silently
	CHECK(v == 5 && audio::gPlays == 0);
	press(BTN_DOWN);
	CHECK(env.ui.focused(b));
	press(BTN_CONFIRM);
	CHECK(mode == 1);
	press(BTN_LEFT);
	CHECK(mode == 0);
	press(BTN_LEFT);
	CHECK(mode == 2);
	press(BTN_UP);
	press(BTN_UP);
	CHECK(env.ui.focused(a)); // never the arrow above
	// The pointer: - and + of the Stepper, and the arrow.
	auto click = [&](float x, float y) {
		frame(env.pointerAt(x, y, true));
		Input in = env.pointerAt(x, y, false);
		in.pressed = BTN_CONFIRM;
		frame(in);
	};
	const StepRects s = stepRects(r1, Kind::Stepper);
	click(s.inc.cx(), s.inc.cy());
	CHECK(v == 6);
	click(s.dec.cx(), s.dec.cy());
	CHECK(v == 5);
	click(r1.x + 100, r1.cy());
	CHECK(v == 5);
	const StepRects cs = stepRects(r2, Kind::Cycler);
	click(cs.inc.cx(), cs.inc.cy());
	CHECK(mode == 0);
	click(cs.dec.cx(), cs.dec.cy());
	CHECK(mode == 2);
	click(arrow.cx(), arrow.cy());
	CHECK(arrowHit);
	press(BTN_DOWN); // D-pad after the pointer rested on the arrow: the default row
	CHECK(env.ui.focused(a));
}

// The player's texts at 4:3 and 16:9 with the real font: labels fit, the hint fits two lines on the name button and in the Music row.
void testPlayerTextFits() {
	using namespace settingsrows;
	Env env;
	for (float W : {854.0f, 640.0f}) {
		const player::Layout l = player::layout(W, 480);
		for (const char* label : {kPlayModeInOrder, kPlayModeShuffle, kPlayModeOne}) CHECK(env.t.width(Font::Bold, 14, label) <= l.modeLabel.w);
		for (const char* label : {kMusicVolumeTitle, kSfxVolumeTitle}) CHECK(env.t.width(Font::Bold, 15, label) <= l.music.label.w);
		CHECK(env.t.wrap(Font::Medium, 14, kMusicHintNoFile, (int)l.name.w - 64, 0).size() <= 2);
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Navigate);
		CHECK(env.t.wrap(Font::Medium, subtitlePt(), kMusicHintNoFile, tw, 0).size() <= 2);
		for (const SettingRow& r : {makeMusicRow({}), makeResetRow({})}) CHECK(env.t.width(Font::Bold, titlePt(), r.title) <= tw);
		const std::string cut = env.t.ellipsize(Font::Medium, subtitlePt(), kNowPlaying + kLong + kLong + ".mp3", tw);
		CHECK(env.t.width(Font::Medium, subtitlePt(), cut) <= tw);
	}
}

// A volume row through the real Ui: - and +, a click on the track, dragging until release, left / right when focused, and disabled.
void testVolumeRow() {
	using namespace settingsrows;
	Env env;
	int v = 5, drag = -1;
	bool live = true;
	SettingRow model;
	model.title = "Sound effects";
	model.kind = Kind::Stepper;
	model.value = [&] { return v; };
	model.set = [&](int n) { v = n; };
	model.enabled = [&] { return live; };
	const player::VolumeRects r = player::layout(640, 480).sfx;
	const Id id = makeId("t:volume");
	auto frame = [&](Input in) {
		env.ui.beginFrame(in, 1.0f / 60);
		volumeRow(env.ui, id, r, model, drag, 1, true);
		env.ui.setDefaultFocus(id);
		env.t.endFrame();
	};
	auto at = [&](float x, float y, uint32_t pressed, uint32_t held) {
		Input in = env.pointerAt(x, y, true);
		in.pressed = pressed;
		in.held = held;
		frame(in);
	};
	auto click = [&](float x, float y) {
		at(x, y, 0, 0);
		at(x, y, BTN_CONFIRM, BTN_CONFIRM);
		at(x, y, 0, 0);
	};
	click(r.plus.cx(), r.plus.cy());
	CHECK(v == 6 && drag == -1);
	click(r.minus.cx(), r.minus.cy());
	CHECK(v == 5);
	click(player::thumbCentre(r.track, 9), r.track.cy());
	CHECK(v == 9 && drag == -1);
	click(r.label.cx(), r.label.cy()); // elsewhere on the card: nothing
	CHECK(v == 9);
	// Drag: press on the track, move (also off the card), release, then moving does nothing.
	at(player::thumbCentre(r.track, 2), r.track.cy(), 0, 0);
	at(player::thumbCentre(r.track, 2), r.track.cy(), BTN_CONFIRM, BTN_CONFIRM);
	CHECK(v == 2 && drag == 1);
	audio::gPlays = 0;
	at(player::thumbCentre(r.track, 7), r.track.cy() - 90, 0, BTN_CONFIRM);
	CHECK(v == 7 && audio::gPlays >= 1); // the sound effects row blips while dragged
	at(-50, 10, 0, BTN_CONFIRM);
	CHECK(v == 0);
	at(player::thumbCentre(r.track, 4), r.track.cy(), 0, 0);
	CHECK(drag == -1);
	const int released = v;
	at(player::thumbCentre(r.track, 10), r.track.cy(), 0, 0);
	CHECK(v == released);
	// The D-pad.
	v = 5;
	Input right;
	right.pressed = right.repeat = BTN_RIGHT;
	frame(right);
	CHECK(env.ui.focused(id) && v == 6);
	Input left;
	left.pressed = left.repeat = BTN_LEFT;
	frame(left);
	CHECK(v == 5);
	live = false;
	frame(right);
	CHECK(v == 5);
	audio::gPlays = 0;
	click(r.plus.cx(), r.plus.cy());
	CHECK(v == 5 && audio::gLastSfx == audio::Sfx::Error);
}

// The player's D-pad grid through the real Ui: the links win over the nearest item, and a blocked direction is left to the control.
void testPlayerGrid() {
	using player::Ctl;
	Env env;
	const player::Layout l = player::layout(640, 480);
	const Rect back{24, 428, 132, 40};
	const std::pair<Ctl, Rect> items[] = {{Ctl::Name, l.name}, {Ctl::List, l.list}, {Ctl::Prev, l.prev},       {Ctl::Play, l.play},
	                                      {Ctl::Next, l.next}, {Ctl::Mode, l.mode}, {Ctl::Music, l.music.card}, {Ctl::Sfx, l.sfx.card}, {Ctl::Back, back}};
	auto idOf = [](Ctl c) { return makeId("t:grid", (uint32_t)c); };
	Ctl at = Ctl::None;
	uint32_t unhandled = 0;
	auto frame = [&](uint32_t dir) {
		Input in;
		in.pressed = in.repeat = dir;
		env.ui.beginFrame(in, 1.0f / 60);
		unhandled = env.ui.unhandledNav();
		at = Ctl::None;
		for (const auto& [c, r] : items) {
			env.ui.item(idOf(c), r);
			if (env.ui.focused(idOf(c))) at = c;
			for (uint32_t d : {(uint32_t)BTN_LEFT, (uint32_t)BTN_RIGHT, (uint32_t)BTN_UP, (uint32_t)BTN_DOWN}) {
				const Ctl to = player::neighbor(c, d);
				env.ui.link(idOf(c), d, to == Ctl::None ? 0 : idOf(to));
			}
		}
		env.ui.setDefaultFocus(idOf(Ctl::Play));
		env.t.endFrame();
	};
	frame(0);
	frame(BTN_DOWN);
	CHECK(at == Ctl::Play); // the first press arrives on play / stop
	const std::pair<uint32_t, Ctl> walk[] = {{BTN_LEFT, Ctl::Prev},   {BTN_LEFT, Ctl::Prev},  {BTN_RIGHT, Ctl::Play}, {BTN_RIGHT, Ctl::Next},
	                                         {BTN_RIGHT, Ctl::Mode},  {BTN_UP, Ctl::List},    {BTN_LEFT, Ctl::Name},  {BTN_DOWN, Ctl::Play},
	                                         {BTN_DOWN, Ctl::Music},  {BTN_LEFT, Ctl::Music}, {BTN_RIGHT, Ctl::Music}, {BTN_DOWN, Ctl::Sfx},
	                                         {BTN_DOWN, Ctl::Back},   {BTN_UP, Ctl::Sfx},     {BTN_UP, Ctl::Music},   {BTN_UP, Ctl::Play}};
	for (const auto& [dir, want] : walk) {
		const Ctl from = at;
		frame(dir);
		CHECK(at == want);
		if (from == want) CHECK(unhandled == dir); // nowhere to go: the control gets the press
	}
}

int main() {
	testTextSizeRoles();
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
	testStepAndCycle();
	testPlayerTextFits();
	testVolumeRow();
	testPlayerGrid();
	return checkReport("widget_test");
}
