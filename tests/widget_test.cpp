// SPDX-License-Identifier: GPL-3.0-or-later
// Increment 18 Part 4, the text cache and the hover-width fixes through the REAL Text and widgets (software renderer, no display):
//  - hovering a pill or a progress capsule whose label does not fit makes no new text textures (the label is cut to the control at rest, not to the
//    rectangle that grows under the pointer; the first version made one texture per frame of the hover animation);
//  - Text::endFrame's age sweep: a string drawn once stays 30 s and is gone soon after; an idle screen that keeps making new strings stays bounded.
// ListScreen's rows and Home's tiles use the same rule but are private to their screens; they were checked by perf=1 on the PC (see the Part 4 notes).
#include <SDL.h>

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <algorithm>
#include <vector>
#include <cmath>

#include "Check.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "core/Version.h"
#include "gfx/Gfx.h"
#include "gfx/GlyphText.h"
#include "gfx/Text.h"
#include "gfx/TextSize.h"
#include "gfx/TextRuns.h"
#include "gfx/Wrap.h"
#include "gfx/Theme.h"
#include "catalog/Catalog.h"
#include "install/MetaXml.h"
#include "install/VersionLabel.h"
#include "install/Messages.h"
#include "screens/CreditsContent.h"
#include "screens/HelpContent.h"
#include "screens/LicenseContent.h"
#include "install/ProgressText.h"
#include "ui/CreditsLayout.h"
#include "ui/DetailLayout.h"
#include "ui/DialogLayout.h"
#include "ui/Paging.h"
#include "ui/LicenseLayout.h"
#include "ui/ScrollPane.h"
#include "ui/SettingsRows.h"
#include "ui/BarLayout.h"
#include "ui/HelpLayout.h"
#include "ui/Toasts.h"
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

// M5 H6b: glyphs inside text, through the real Text and Gfx.
struct GlyphEnv : Env {
	GlyphEnv() {
		g.loadGlyphs();
		t.setGlyphs(&g);
	}
};

struct NoGlyphs : glyphs::Painter {
	bool hasGlyph(glyphs::ControllerFamily, glyphs::Button, int) override { return false; }
	void paintGlyph(glyphs::ControllerFamily, glyphs::Button, int, float, float, float, float, Uint8) override { CHECK(false); }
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
// The layout the dialog shows `c` with: Large text where it fits that way, else Normal size (M4 9).
struct ReplaceShape { int pt, width, lines; };
ReplaceShape replaceShape(const install::ConfirmText& c) {
	if (install::replaceShownLarge(c)) return {textsize::pt(textsize::Role::Body), install::kReplaceLargeBodyW, install::kReplaceLargeBodyLines};
	return {textsize::basePt(textsize::Role::Body), install::kReplaceBodyW, install::kReplaceBodyLines};
}

// Every character of `s` as its own string.
std::vector<std::string> characters(const std::string& s) {
	std::vector<std::string> out;
	for (size_t i = 0; i < s.size(); i = textwrap::charEnd(s, i)) out.push_back(s.substr(i, textwrap::charEnd(s, i) - i));
	return out;
}

std::string wrappedTrim(Text& t, const install::ConfirmText& c, size_t* bodyLines, size_t* footLines) {
	const ReplaceShape shape = replaceShape(c);
	size_t total = 0, at = 0;
	std::string all;
	for (;;) {
		const size_t br = c.message.find("\n\n", at);
		const std::string part = c.message.substr(at, br == std::string::npos ? br : br - at);
		if (!part.empty()) {
			const std::vector<std::string> v = t.wrap(Font::Medium, shape.pt, part, shape.width, 0);
			total += v.size();
			for (const std::string& l : v) all += l;
		}
		if (br == std::string::npos) break;
		at = br + 2;
	}
	*bodyLines = total;
	*footLines = t.wrap(Font::Medium, shape.pt, c.footnote, shape.width, 0).size();
	return all;
}

// M4 9 (user decision 2026-12-26): Large never refuses a question Normal allows; one that only fits at Normal size is shown at Normal size.
void testReplaceLargeNeverRefusesMore() {
	size_t large = 0, normalOnly = 0, refusedBoth = 0;
	for (size_t n = 1; n < 400; n++)
		for (const char* ch : {"x", "W", "i", "m", "a ", "word "}) {
			install::ReplaceOwner o;
			o.slug = "x";
			while (o.name.size() < n) o.name += ch;
			o.shared = {"wiimc", "wiimc-extras"};
			for (bool dl : {false, true}) {
				const install::ConfirmText c = install::replaceConfirmText("WiiMC-SS", o, install::Device::Sd, "sd", dl);
				const bool atNormal = install::replaceTextFits(c);
				CHECK(!install::replaceShownLarge(c));
				textsize::setScale(textsize::kLargeScale);
				const bool atLarge = install::replaceTextFits(c), shownLarge = install::replaceShownLarge(c);
				textsize::setScale(1.0f);
				CHECK(atLarge || !atNormal);
				if (shownLarge) large++;
				else if (atLarge) normalOnly++;
				else refusedBoth++;
			}
		}
	std::printf("replace at Large: %zu shown large, %zu shown at Normal size, %zu refused\n", large, normalOnly, refusedBoth);
	CHECK(large > 100 && normalOnly > 100 && refusedBoth > 100);
}

void testReplaceNeverTrimmed(const std::string& fallback = "") {
	Env env;
	if (!fallback.empty()) env.t.setFallbackPath(fallback);
	unsigned seed = 12345;
	auto rnd = [&](unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; };
	const char* alphabets[] = {"かなカナ漢字（）ＷＭ、。", "「』っゃー。、？！あ", "한글🎮 ab", "WMwm@%", "iIl1.,:;' ", "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", "aA _-.WiMl", "a\xc3\xa9\xe6\x97\xa5 b",
	                           "\xe2\x85\xb7", "\xd1\xb9\xe2\x88\xb0 ", "\xc7\x84 a"}; // glyphs wider than 16 px
	auto word = [&](size_t len) {
		const char* a = alphabets[rnd((unsigned)std::size(alphabets))];
		std::string al = a, out;
		// the non-ASCII alphabet is handled as whole characters
		std::vector<std::string> chars;
		chars = characters(al);
		for (size_t i = 0; i < len; i++) out += chars[rnd((unsigned)chars.size())];
		return out;
	};
	// the measure itself: never below the real width, for words of any shape, at the body size and at the notice's 17 pt
	for (int pt : {15, 17, 18, 20}) // Normal and Large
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
		CHECK(body <= (size_t)replaceShape(c).lines && foot == 1);
		if (!(body <= (size_t)replaceShape(c).lines && foot == 1)) std::printf("DBG body=%zu foot=%zu\n%s\n%s\n", body, foot, c.message.c_str(), c.footnote.c_str());
	}
	CHECK(fitted > 200 && refused > 200); // both outcomes happen: the check is neither always-yes nor always-no
	// the longest name that is still allowed through, for several letter shapes, wraps within the limit; one more is refused or also fits
	for (const char* ch : {"x", "W", "i", "m", "a", "\xe2\x85\xb7", "\xd1\xb9", "\xe2\x88\xb0", "\xc7\x84"}) {
		size_t last = 0;
		for (size_t n = 1; n < 500; n++) {
			install::ReplaceOwner o;
			o.slug = "x";
			for (size_t i = 0; i < n; i++) o.name += ch;
			o.shared = {"wiimc"};
			const install::ConfirmText c = install::replaceConfirmText("WiiMC-SS", o, install::Device::Sd, "sd");
			if (!install::replaceTextFits(c)) break;
			last = n;
			size_t body = 0, foot = 0;
			wrappedTrim(env.t, c, &body, &foot);
			CHECK(body <= (size_t)replaceShape(c).lines && foot == 1);
		}
		CHECK(last >= (ch[1] ? 15 : 40));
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

// M4 Increment 9: a size's Normal size comes back exactly, and a label that only fits at Normal is drawn there.
void testFitPt() {
	Env env;
	using textsize::Role;
	const std::string label = "Sound effects";
	const int nw = env.t.width(Font::Bold, 15, label);
	CHECK(env.t.fitPt(Font::Bold, 15, label, (float)nw - 20) == 15); // Normal: never changed
	textsize::setScale(textsize::kLargeScale);
	for (int i = 0; i <= (int)Role::Logo; i++) CHECK(textsize::normalPt(textsize::pt((Role)i)) == textsize::basePt((Role)i));
	const int lw = env.t.width(Font::Bold, 18, label);
	CHECK(lw > nw);
	CHECK(env.t.fitPt(Font::Bold, 18, label, (float)lw) == 18);
	CHECK(env.t.fitPt(Font::Bold, 18, label, (float)nw) == 15);
	CHECK(env.t.fitPt(Font::Bold, 18, label, (float)nw - 1) == 18); // cut at Normal too: it stays Large
	// The keyboard's Search key (104 px at 640): the icon grows with the label, so the Normal size is tried with the Normal icon.
	CHECK(pillLabelPt(env.t, textsize::pt(Role::Item), "Search", 104, true, false) == textsize::basePt(Role::Item));
	textsize::setScale(1.0f);
	CHECK(pillLabelPt(env.t, textsize::pt(Role::Item), "Search", 40, true, false) == textsize::basePt(Role::Item));
}

// ---- M4 Increments 14 and 15: the font chain ----
// The fallback font, the file the package ships.
const std::string kFallback = "assets/fonts/fallback/fallback.ttf";

// The pixels `s` leaves on a black 640x480 surface at (10, 10).
std::vector<Uint32> pixelsOf(Env& env, Font f, int pt, const std::string& s) {
	SDL_SetRenderDrawColor(env.r, 0, 0, 0, 255);
	SDL_RenderClear(env.r);
	env.t.draw(f, pt, s, 10, 10, Color{255, 255, 255});
	SDL_RenderFlush(env.r);
	const Uint32* p = (const Uint32*)env.s->pixels;
	return std::vector<Uint32>(p, p + (size_t)env.s->pitch / 4 * kH);
}

// Runs `fn` with stderr in a file and returns what LOG wrote there.
std::string logged(const std::function<void()>& fn) {
	std::fflush(stderr);
	std::FILE* tmp = std::tmpfile();
	const int keep = dup(2);
	dup2(fileno(tmp), 2);
	fn();
	std::fflush(stderr);
	dup2(keep, 2);
	close(keep);
	std::rewind(tmp);
	std::string out;
	for (int c; (c = std::fgetc(tmp)) != EOF;) out += (char)c;
	std::fclose(tmp);
	return out;
}

const std::string kMixed = "Mixed text かな、漢字 and 한글 🎮 too";

// Mixed strings: the width is the sum of the runs, and ellipsize and wrap stay inside their boxes, at both text sizes, in both weights.
void checkMixedFits(Env& env) {
	const std::string solid = "これは長い日本語の説明文で、空白がありません。한글🎮漢字かなカナ（）「」！？これは長い日本語の説明文です。";
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		for (const Font f : {Font::Medium, Font::Bold}) {
			const int pt = textsize::pt(textsize::Role::Body);
			for (int w = 60; w <= 420; w += 13) {
				for (const std::string& s : {kMixed, solid}) {
					const std::string cut = env.t.ellipsize(f, pt, s, w);
					CHECK(env.t.width(f, pt, cut) <= w);
					if (env.t.width(f, pt, s) > w) CHECK(cut.size() >= 3 && cut.compare(cut.size() - 3, 3, "\xE2\x80\xA6") == 0);
					else CHECK(cut == s);
				}
				std::string joined;
				for (const std::string& l : env.t.wrap(f, pt, solid, w, 0)) {
					CHECK(env.t.width(f, pt, l) <= w);
					if (env.t.width(f, pt, l) > w) std::printf("DBG wrap scale=%.1f bold=%d w=%d got=%d [%s]\n", scale, f == Font::Bold, w, env.t.width(f, pt, l), l.c_str());
					joined += l;
				}
				CHECK(joined == solid);
				for (const std::string& l : env.t.wrap(f, pt, kMixed + " " + kMixed, w, 0)) {
					CHECK(env.t.width(f, pt, l) <= w);
					if (env.t.width(f, pt, l) > w) std::printf("DBG mixed scale=%.1f bold=%d w=%d got=%d [%s]\n", scale, f == Font::Bold, w, env.t.width(f, pt, l), l.c_str());
				}
				const std::vector<std::string> two = env.t.wrap(f, pt, solid, w, 2);
				CHECK(two.size() <= 2);
				for (const std::string& l : two) CHECK(env.t.width(f, pt, l) <= w);
			}
		}
	}
	textsize::setScale(1.0f);
}

void testBoxes() {
	Env env; // no fallback: everything the built-in font lacks is a box
	for (const Font f : {Font::Medium, Font::Bold})
		for (const int pt : {11, 15, 18, 24}) {
			const int ab = env.t.width(f, pt, "ab"), cd = env.t.width(f, pt, "cd");
			CHECK(env.t.width(f, pt, "abかなcd") == ab + 2 * textruns::boxAdvance(0x304B, pt) + cd);
			CHECK(env.t.width(f, pt, "ab🎮\xEF\xB8\x8F" "cd") == ab + textruns::boxAdvance(0x1F3AE, pt) + cd);
			CHECK(env.t.width(f, pt, "한글") == 2 * pt);
			CHECK(env.t.draw(f, pt, "abかなcd", 10, 10, Color{0, 0, 0}) == env.t.width(f, pt, "abかなcd"));
		}
	// The box: an outline with an empty middle, inside its advance and the line.
	const int pt = 24, adv = textruns::boxAdvance(0x3042, pt), h = env.t.lineHeight(Font::Medium, pt);
	const std::vector<Uint32> px = pixelsOf(env, Font::Medium, pt, "あ");
	const int stride = env.s->pitch / 4;
	const Uint32 black = px[0];
	int x0 = kW, x1 = -1, y0 = kH, y1 = -1;
	for (int y = 0; y < kH; y++)
		for (int x = 0; x < kW; x++)
			if (px[(size_t)y * stride + x] != black) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
	CHECK(x0 > 10 && x1 < 10 + adv && y0 > 10 && y1 < 10 + h && x1 - x0 > adv / 2 && y1 - y0 > pt / 2);
	CHECK(px[(size_t)((y0 + y1) / 2) * stride + (x0 + x1) / 2] == black);
	CHECK(px[(size_t)y0 * stride + (x0 + x1) / 2] != black && px[(size_t)((y0 + y1) / 2) * stride + x0] != black);
	// An ideographic space is room, not a box.
	const std::vector<Uint32> blank = pixelsOf(env, Font::Medium, pt, "\xE3\x80\x80");
	CHECK(env.t.width(Font::Medium, pt, "\xE3\x80\x80") == pt && std::all_of(blank.begin(), blank.end(), [&](Uint32 v) { return v == black; }));
	checkMixedFits(env);
}

// A string the built-in font covers is measured and drawn exactly as without the chain, and never opens the fallback.
void testLatinUntouched() {
	Env env;
	std::vector<std::vector<Uint32>> before;
	const std::vector<std::string> latin = {"Download", "WiiMC-SS 1.2 \xC2\xB7 12.5 MB\xE2\x80\xA6", "tab\tand control", "Ap\xC3\xA9ritif"};
	for (const std::string& s : latin) before.push_back(pixelsOf(env, Font::Bold, 18, s));
	const size_t bytes = env.t.cacheBytes();
	env.t.setFallbackPath(kFallback);
	CHECK(env.t.cacheCount() == 0);
	const std::string log = logged([&] {
		for (size_t i = 0; i < latin.size(); i++) {
			CHECK(pixelsOf(env, Font::Bold, 18, latin[i]) == before[i]);
			env.t.width(Font::Medium, 15, latin[i]);
		}
	});
	CHECK(log.find("Fallback font") == std::string::npos);
	CHECK(env.t.cacheBytes() == bytes);
}

void testMissingFallback() {
	Env env;
	const int boxes = env.t.width(Font::Medium, 15, "かな");
	env.t.setFallbackPath("/nonexistent/fallback.ttf");
	const std::string log = logged([&] {
		for (const int pt : {13, 15, 18, 24})
			for (const Font f : {Font::Medium, Font::Bold}) {
				CHECK(env.t.width(f, pt, "かな") == 2 * pt);
				CHECK(env.t.draw(f, pt, "漢字 text", 10, 10, Color{0, 0, 0}) > 0);
			}
	});
	CHECK(env.t.width(Font::Medium, 15, "かな") == boxes);
	size_t lines = 0;
	for (size_t at = log.find("Fallback font"); at != std::string::npos; at = log.find("Fallback font", at + 1)) lines++;
	CHECK(lines == 1);
	CHECK(log.find("boxes") != std::string::npos);
}

// The Replace question's width bound is never below what Text draws, for every character of the built-in font, of the fallback, and boxes.
void checkReplaceBound(Env& env) {
	size_t checked = 0;
	for (uint32_t cp = 0x20; cp < 0x30000; cp++) {
		if (cp >= 0xD800 && cp < 0xE000) continue;
		char u[5] = {};
		if (cp < 0x80) u[0] = (char)cp;
		else if (cp < 0x800) { u[0] = (char)(0xC0 | cp >> 6); u[1] = (char)(0x80 | (cp & 63)); }
		else if (cp < 0x10000) { u[0] = (char)(0xE0 | cp >> 12); u[1] = (char)(0x80 | (cp >> 6 & 63)); u[2] = (char)(0x80 | (cp & 63)); }
		else { u[0] = (char)(0xF0 | cp >> 18); u[1] = (char)(0x80 | (cp >> 12 & 63)); u[2] = (char)(0x80 | (cp >> 6 & 63)); u[3] = (char)(0x80 | (cp & 63)); }
		for (const int pt : {15, 18}) {
			const int real = env.t.width(Font::Medium, pt, u), bound = install::replaceWidthUpperBound(u, pt);
			CHECK(bound >= real);
			if (bound < real) std::printf("DBG U+%04X pt=%d real=%d bound=%d\n", cp, pt, real, bound);
		}
		checked++;
	}
	CHECK(checked > 0x20000);
}

void testFallbackFont() {
	Env env;
	const std::vector<Uint32> boxMedium = pixelsOf(env, Font::Medium, 24, "あ");
	env.t.setFallbackPath(kFallback);
	const std::vector<Uint32> medium = pixelsOf(env, Font::Medium, 24, "あ"), bold = pixelsOf(env, Font::Bold, 24, "あ");
	CHECK(medium != boxMedium);
	const auto inked = [](const std::vector<Uint32>& v) { return std::count_if(v.begin(), v.end(), [&](Uint32 p) { return p != v[0]; }); };
	CHECK(inked(bold) > inked(medium)); // synthesized bold
	CHECK(pixelsOf(env, Font::Medium, 24, "あ") == medium); // and Medium again after it
	// Hangul and emoji stay boxes; the mixed width is the sum of its runs.
	CHECK(env.t.width(Font::Medium, 15, "한") == 15 && env.t.width(Font::Medium, 15, "🎮") == 15);
	for (const Font f : {Font::Medium, Font::Bold})
		CHECK(env.t.width(f, 15, "abかな한cd") == env.t.width(f, 15, "ab") + env.t.width(f, 15, "かな") + env.t.width(f, 15, "한") + env.t.width(f, 15, "cd"));
	checkMixedFits(env);
	checkReplaceBound(env);
}

// The Replace fit check's allowance, character by character and without its flat slack: 40 copies of every glyph either font has, at the dialog's
// body sizes, are no wider than 40 allowances; and every character given more than 16 px needs it. OPENSHOP_WIDE_GLYPHS=1 prints the list.
void testWideGlyphs() {
	Env env;
	env.t.setFallbackPath(kFallback);
	TTF_Font* primary = TTF_OpenFont("assets/fonts/RoundedMplus-Medium.ttf", 15);
	TTF_Font* fallback = TTF_OpenFont(kFallback.c_str(), 15);
	CHECK(primary && fallback);
	if (!primary || !fallback) return;
	const int normal = textsize::basePt(textsize::Role::Body);
	textsize::setScale(textsize::kLargeScale);
	const int large = textsize::pt(textsize::Role::Body);
	textsize::setScale(1.0f);
	std::vector<uint32_t> wider;
	size_t checked = 0;
	for (uint32_t cp = 0x80; cp < 0x30000; cp++) {
		if ((cp >= 0xD800 && cp < 0xE000) || textruns::invisible(cp)) continue;
		if (!TTF_GlyphIsProvided32(primary, cp) && !TTF_GlyphIsProvided32(fallback, cp)) continue;
		std::string u;
		if (cp < 0x800) u = {(char)(0xC0 | cp >> 6), (char)(0x80 | (cp & 63))};
		else if (cp < 0x10000) u = {(char)(0xE0 | cp >> 12), (char)(0x80 | (cp >> 6 & 63)), (char)(0x80 | (cp & 63))};
		else u = {(char)(0xF0 | cp >> 18), (char)(0x80 | (cp >> 12 & 63)), (char)(0x80 | (cp >> 6 & 63)), (char)(0x80 | (cp & 63))};
		std::string forty;
		for (int i = 0; i < 40; i++) forty += u;
		const int adv = install::replaceCharAdvance15(cp);
		bool over16 = false;
		for (const int pt : {normal, large}) {
			const int w = env.t.width(Font::Medium, pt, forty);
			CHECK(w * 15 <= 40 * adv * pt);
			if (w * 15 > 40 * adv * pt) std::printf("DBG U+%04X pt=%d width of 40=%d, allowance %d\n", cp, pt, w, adv);
			over16 = over16 || w * 15 > 40 * 16 * pt;
		}
		if (over16) wider.push_back(cp);
		CHECK(adv == (over16 ? 23 : 16));
		checked++;
	}
	CHECK(checked > 5000 && wider.size() >= 20);
	for (const uint32_t cp : {0xD55Cu, 0x1F3AEu, 0x0E01u}) CHECK(install::replaceCharAdvance15(cp) == 16 && textruns::boxAdvance(cp, large) * 15 <= 16 * large);
	if (std::getenv("OPENSHOP_WIDE_GLYPHS")) {
		for (const uint32_t cp : wider) std::printf("0x%04X, ", cp);
		std::printf("\n");
	}
	TTF_CloseFont(primary);
	TTF_CloseFont(fallback);
}

// The box of the ink `s` leaves, from (10, 10).
SDL_Rect inkBox(Env& env, int pt, const std::string& s) {
	const std::vector<Uint32> px = pixelsOf(env, Font::Medium, pt, s);
	int x0 = kW, y0 = kH, x1 = -1, y1 = -1;
	for (int y = 0; y < kH; y++)
		for (int x = 0; x < kW; x++)
			if (px[(size_t)y * kW + x] != px.back()) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
	return {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

// A combining mark only the fallback has is drawn on its base character. (The pairs a font has a precomposed glyph for: M PLUS has no mark
// positioning, so a pair without one, such as x with an acute, keeps the mark beside the letter.)
void testCombining() {
	Env env;
	env.t.setFallbackPath(kFallback);
	const std::string nfd = "Cafe\xCC\x81", nfc = "Caf\xC3\xA9";
	for (const int pt : {15, 18, 24}) {
		CHECK(std::abs(env.t.width(Font::Medium, pt, nfd) - env.t.width(Font::Medium, pt, nfc)) <= 2);
		const SDL_Rect a = inkBox(env, pt, nfd), b = inkBox(env, pt, nfc), plain = inkBox(env, pt, "Cafe");
		CHECK(std::abs(a.w - b.w) <= 2 && std::abs(a.y - b.y) <= 2 && a.w <= plain.w + 2);
		CHECK(std::abs(inkBox(env, pt, "man\xCC\x83" "ana").w - inkBox(env, pt, "ma\xC3\xB1" "ana").w) <= 2);
	}
}

// A size that will not open shows boxes and is tried again later; only a file that opens at no size is given up.
void testFallbackRetry() {
	const std::string kana = "\xE3\x81\x8B\xE3\x81\xAA";
	{
		Env env;
		int tries = 0;
		bool fail = true;
		env.t.failOpen = [&](int size) { if (size == 15) tries++; return fail && size == 15; };
		env.t.setFallbackPath(kFallback);
		const std::vector<Uint32> boxes = pixelsOf(env, Font::Medium, 15, kana);
		const std::string log = logged([&] {
			for (int i = 0; i < 100; i++) env.t.width(Font::Medium, 15, kana), env.t.endFrame();
		});
		CHECK(tries == 1); // not every frame
		CHECK(pixelsOf(env, Font::Medium, 17, kana) != pixelsOf(env, Font::Medium, 15, kana));
		env.t.testTicks += 1100;
		env.t.endFrame();
		CHECK(tries == 2);
		env.t.testTicks += 1100; // the second wait is twice the first
		env.t.endFrame();
		CHECK(tries == 2);
		fail = false;
		env.t.testTicks += 1100;
		env.t.endFrame();
		CHECK(tries == 3);
		CHECK(pixelsOf(env, Font::Medium, 15, kana) != boxes); // drawn again, not the cached boxes
		CHECK(log.find("usable") == std::string::npos);
	}
	{
		Env env;
		int tries = 0;
		env.t.failOpen = [&](int) { tries++; return true; };
		env.t.setFallbackPath(kFallback);
		const std::string log = logged([&] {
			for (const int pt : {13, 15, 18}) env.t.width(Font::Medium, pt, kana);
			for (int i = 0; i < 50; i++) env.t.testTicks += 60000, env.t.endFrame();
		});
		CHECK(tries == 9); // three sizes, three times each
		CHECK(log.find("is not a usable font") != std::string::npos);
		size_t cant = 0;
		for (size_t at = log.find("can't open at"); at != std::string::npos; at = log.find("can't open at", at + 1)) cant++;
		CHECK(cant == 3); // once per size
		CHECK(env.t.width(Font::Medium, 24, kana) == 48 && tries == 9);
	}
	{
		char path[] = "/tmp/openshop-notafont-XXXXXX";
		const int fd = mkstemp(path);
		CHECK(fd >= 0 && write(fd, "this is not a font file", 23) == 23);
		close(fd);
		Env env;
		int tries = 0;
		env.t.failOpen = [&](int) { tries++; return false; };
		env.t.setFallbackPath(path);
		const std::string log = logged([&] { CHECK(env.t.width(Font::Medium, 15, kana) == 30); });
		CHECK(log.find("is not a usable font") != std::string::npos && tries == 0);
		unlink(path);
	}
}

} // namespace

// M4 Increment 9: with Large text no wrapped line is wider than its box. Summed word widths run short of the real line, so Wrap.h measures near the edge.
void testLargeWrapStaysInside() {
	Env env;
	textsize::setScale(textsize::kLargeScale);
	size_t lines = 0;
	for (int topic = 0; topic < helpcontent::kTopicCount; topic++)
		for (const helpcontent::Block& b : helpcontent::topicBlocks((helpcontent::Topic)topic)) {
			if (b.kind == helpcontent::BlockKind::Table) continue;
			const int pt = textsize::pt(b.kind == helpcontent::BlockKind::Heading ? textsize::Role::Control : textsize::Role::Body);
			const Font f = b.kind == helpcontent::BlockKind::Heading ? Font::Bold : Font::Medium;
			for (int w = 200; w <= 560; w += 7)
				for (const std::string& l : env.t.wrap(f, pt, b.text, w, 0)) {
					CHECK(env.t.width(f, pt, l) <= w);
					lines++;
				}
		}
	CHECK(lines > 1000);
	// A long word with no space is broken inside its column.
	std::string solid;
	for (int i = 0; i < 6; i++) solid += "sd:/apps/WWWWiiiiAVAVfolder_name.without.any.space/0123456789";
	for (int w = 120; w <= 560; w += 7) {
		std::string joined;
		for (const std::string& l : env.t.wrap(Font::Medium, textsize::pt(textsize::Role::Body), solid, w, 0)) {
			CHECK(env.t.width(Font::Medium, textsize::pt(textsize::Role::Body), l) <= w);
			joined += l;
		}
		CHECK(joined == solid);
	}
	textsize::setScale(1.0f);
}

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
	GlyphEnv env;
	for (float W : {854.0f, 640.0f}) {
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Switch, kSwitchLabelWideW);
		for (const char* sub : {trc("settings.apps.subtitle"), trc("settings.apps.no_usb"), trc("settings.apps.no_sd"), trc("settings.apps.none"), trc("settings.apps.busy"), trc("settings.apps.not_saved")})
			CHECK(env.t.wrap(Font::Medium, subtitlePt(), sub, tw, 0).size() <= (glyphtext::hasMarks(sub) ? 3u : 2u)); // M5 H6c: "Press (A)" takes a third
		CHECK(env.t.width(Font::Bold, titlePt(), "Show apps on") <= tw);
	}
	for (const char* label : {"SD card", "USB drive"}) CHECK(env.t.width(Font::Bold, labelPt(), label) <= kSwitchLabelWideW);
}

// M4 Increment 27: the Catalog rows' titles fit their column (never cut with "...") and their subtitles fit two lines, at 4:3 and 16:9.
void testCatalogRowsFit() {
	using namespace settingsrows;
	GlyphEnv env;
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

// M4 Increment 9: every Settings row, in every state its subtitle has, at Normal and Large, 4:3 and 16:9, with the real font: the title is never cut,
// the subtitle is whole (two lines; three at most with Large text, or at either size when it names a button, M5 H6c) and the text block, glyph lines
// included, fits the row's height. Sized as SettingsScreen does it.
void testSettingsRowsAtBothSizes() {
	using namespace settingsrows;
	GlyphEnv env;
	for (float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		std::vector<std::pair<SettingRow, std::vector<std::string>>> rows;
		auto add = [&](SettingRow r, std::vector<std::string> subs = {}) {
			if (subs.empty()) subs = {r.subtitleText()};
			rows.push_back({std::move(r), std::move(subs)});
		};
		add(makeMusicRow({}), {trc("settings.music.no_file"), trc("settings.music.off"), trc("settings.music.loading")});
		add(makeAppsDeviceRow({}), {trc("settings.apps.subtitle"), trc("settings.apps.no_usb"), trc("settings.apps.no_sd"), trc("settings.apps.none"), trc("settings.apps.busy"), trc("settings.apps.not_saved")});
		add(makeCheckDownloadsRow({}), {trc("settings.check.on"), trc("settings.check.off")});
		add(makeTextSizeRow({}), {trc("settings.text.subtitle"), trc("settings.text.restart")});
		add(makeShowDeprecatedRow({}));
		add(makeShowUnsupportedRow({}));
		add(makeDebugOverlayRow({}));
		add(makeResetRow({}));
		add(makeHelpRow({}));
		add(makeCreditsRow({}));
		for (float W : {640.0f, 854.0f}) {
			for (auto& [row, subs] : rows) {
				const float rowW = W - 2 * columnInset(W);
				const int tw = (int)textWidth(rowW, row.kind, row.labelW);
				CHECK(env.t.width(Font::Bold, titlePt(), row.title) <= tw);
				for (const std::string& sub : subs) {
					row.subtitle = [sub] { return sub; };
					const int sw = tw - (row.isWarning() ? (int)(kWarnIcon + kWarnIconGap) : 0);
					const std::vector<std::string> lines = env.t.wrap(Font::Medium, subtitlePt(), sub, sw, 0);
					const bool buttons = settingRowHasGlyphs(row) || glyphtext::hasMarks(sub);
					CHECK(lines.size() <= (scale > 1 || buttons ? 3u : 2u));
					row.subtitleLines = scale > 1 || settingRowHasGlyphs(row) ? settingRowSubtitleLines(env.ui, row, rowW) : 2;
					row.glyphRoom = settingRowGlyphRoom(env.ui, row, rowW);
					CHECK((size_t)row.subtitleLines >= lines.size());
					float block = (float)env.t.lineHeight(Font::Bold, titlePt()) + 2;
					for (const std::string& l : lines) block += (float)env.t.lineHeight(Font::Medium, subtitlePt(), l);
					if (block > rowHeight(row)) std::printf("  row %s at %g x%g: %g px in %g\n", row.id.c_str(), W, scale, block, rowHeight(row));
					CHECK(block <= rowHeight(row));
				}
			}
			for (const char* label : {trc("settings.text.normal"), trc("settings.text.large")}) CHECK(env.t.width(Font::Bold, labelPt(), label) <= textsize::box(64, 76));
			for (const char* label : {"SD card", "USB drive"}) CHECK(env.t.width(Font::Bold, labelPt(), label) <= textsize::box(kSwitchLabelWideW, 100));
		}
	}
	textsize::setScale(1.0f);
}

// M4 Increment 4d: the Credits row's subtitle fits two lines at 4:3; the Credits layout with the REAL font fits its columns at 640 and 854; a licence
// text laid out with the real font never overflows the column, finishes in slices, and drawing a screenful makes only a screenful of text textures.
void testCreditsAndLicenses() {
	using namespace settingsrows;
	Env env;
	const int w640 = (int)textWidth(640 - 2 * columnInset(640), Kind::Navigate);
	CHECK(env.t.wrap(Font::Medium, subtitlePt(), trc("settings.credits.subtitle"), w640, 0).size() <= 2);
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
	for (Icon icon : {Icon::Help, Icon::Heart, Icon::Storage, Icon::Checksum, Icon::Deprecated, Icon::Console, Icon::SquareRefresh,
	                  Icon::SquareSettings}) {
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

// The moving ring between two Settings rows is cut at the rows' band, so it never crosses a bar while the list scrolls to the row.
void testSettingRowRingClip() {
	using namespace settingsrows;
	Env env;
	env.ui.animate = true;
	bool on = false;
	const SettingRow row = musicRow(&on, true);
	const Rect r1{51, 320, 538, 76}, r2{51, 404, 538, 76}; // the second is under the bottom bar
	const Rect band{0, 56, 640, 416 - 56};
	const Id a = makeId("test:ring1"), b = makeId("test:ring2");
	auto step = [&](uint32_t button) {
		Input in;
		in.pressed = in.repeat = button;
		env.ui.beginFrame(in, 1.0f / 60);
		settingRow(env.ui, a, r1, row, band);
		settingRow(env.ui, b, r2, row, band);
		env.ui.setDefaultFocus(a);
		env.t.endFrame();
	};
	step(0);
	step(BTN_DOWN);
	step(BTN_DOWN);
	Ui::Ring ring;
	CHECK(env.ui.focused(b) && env.ui.movingRing(ring));
	CHECK(ring.clip && ring.clip->y == band.y && ring.clip->h == band.h);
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
		if (arrowButton(env.ui, c, arrow, Icon::ChevronRight)) arrowHit = true;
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
		for (const char* label : {trc("music.mode.in_order"), trc("music.mode.shuffle"), trc("music.mode.one")}) CHECK(env.t.width(Font::Bold, 14, label) <= l.modeLabel.w);
		for (const char* label : {trc("music.volume"), trc("music.sfx_volume")}) CHECK(env.t.width(Font::Bold, 15, label) <= l.music.label.w);
		CHECK(env.t.wrap(Font::Medium, 14, trc("settings.music.no_file"), (int)l.name.w - 64, 0).size() <= 2);
		const int tw = (int)textWidth(W - 2 * columnInset(W), Kind::Navigate);
		CHECK(env.t.wrap(Font::Medium, subtitlePt(), trc("settings.music.no_file"), tw, 0).size() <= 2);
		for (const SettingRow& r : {makeMusicRow({}), makeResetRow({})}) CHECK(env.t.width(Font::Bold, titlePt(), r.title) <= tw);
		const std::string cut = env.t.ellipsize(Font::Medium, subtitlePt(), trf("settings.music.now_playing", {kLong + kLong + ".mp3"}), tw);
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

namespace {
// ---- M4 Increment 9 review: Detail's column and chips, the Update label, the dialog fallback, paging ----

// Detail's geometry (DetailScreen::draw): the capsule column, where the caption starts and where the bar begins.
detaillayout::Measure detailMeasure(Text& t) {
	Text* text = &t;
	return {[text](int pt, std::string_view s) { return text->width(Font::Medium, pt, s); },
	        [text](int pt) { return (float)text->lineHeight(Font::Medium, pt) - 2; },
	        [text](int pt, std::string_view s, int w, int n, bool whole) { return text->wrap(Font::Medium, pt, s, w, n, whole); }};
}

detaillayout::BlockInput detailInput(const install::PrimaryView& pv, bool hasDelete, const std::string& deleteFailure, float screenW) {
	detaillayout::BlockInput in;
	in.caption = pv.caption;
	in.hasDelete = hasDelete;
	in.deleteFailure = deleteFailure;
	in.colW = (int)std::round(screenW * 0.34f);
	const float top = theme::topBarH + 16;
	in.capTop = top + textsize::box(112, 96) + 16 + 54 + 6;
	in.barTop = 480 - theme::bottomBarH;
	in.bottom = in.barTop - 14;
	in.pt = textsize::pt(textsize::Role::Caption);
	in.normalPt = textsize::normalPt(in.pt);
	return in;
}

// Every install failure, on an installed app and not, with a long name, at both sizes and widths: nothing Normal shows is lost at Large,
// and nothing reaches the bottom bar.
void testDetailFailures() {
	Env env;
	const detaillayout::Measure m = detailMeasure(env.t);
	const std::string name = "wiimc-extras-with-a-very-long-application-name-indeed";
	std::vector<std::string> texts{install::kJournalRestartText, install::kJournalUnreadableText, "Something went wrong."};
	for (int e = 0; e <= (int)install::InstallError::Interrupted; e++)
		for (const std::string& n : {std::string(), std::string("wiimc-extras"), name, std::string("/a, /b, /a-much-longer-folder-name")})
			texts.push_back(install::installErrorText((install::InstallError)e, install::Device::Usb, 123456789, 1000, n));
	for (int e = 1; e <= (int)HttpError::Cancelled; e++) texts.push_back(install::downloadErrorText((HttpError)e, 503));
	size_t fellBack = 0, stayedLarge = 0;
	for (const std::string& text : texts)
		for (float W : {640.0f, 854.0f})
			for (int flags = 0; flags < 4; flags++) { // a failed install never shows with a failed delete: the newest job is the one shown
				const bool installed = flags & 1, maybeChanged = flags & 2;
				install::PrimaryInput in;
				in.device = install::Device::Sd;
				in.last = install::PrimaryInput::Last::Failed;
				in.lastError = text;
				in.lastCardMaybeChanged = maybeChanged;
				if (installed) in.index = install::PrimaryInput::Index::Current;
				const install::PrimaryView pv = install::primaryView(in);
				textsize::setScale(1.0f);
				const detaillayout::Block ref = detaillayout::layoutBlock(detailInput(pv, installed, {}, W), m);
				textsize::setScale(textsize::kLargeScale);
				const detaillayout::BlockInput bin = detailInput(pv, installed, {}, W);
				const detaillayout::Block big = detaillayout::layoutBlock(bin, m);
				textsize::setScale(1.0f);
				for (const detaillayout::Block* b : {&ref, &big}) {
					CHECK(b->end <= 480 - theme::bottomBarH);
					if (installed) CHECK(b->deleteY + b->deleteH <= b->end);
				}
				CHECK(!big.cut || ref.cut);
				CHECK(big.optionalLost <= ref.optionalLost);
				// Normal cuts only the very long made-up names; no shipped-length message.
				CHECK(!ref.cut || text.size() > 150);
				if (big.pt == bin.pt) {
					stayedLarge++;
					CHECK(big.end <= bin.bottom);
					for (const auto& l : big.lines) CHECK(env.t.width(Font::Medium, big.pt, l.first) <= bin.colW);
				} else {
					fellBack++;
					CHECK(big.pt == bin.normalPt && big.lines.size() >= ref.lines.size() - (size_t)ref.optionalLost);
				}
			}
	CHECK(fellBack > 20 && stayedLarge > 100);
	// The review's cases: the two long replace failures on an installed app at 640 are drawn at Normal size, whole.
	textsize::setScale(textsize::kLargeScale);
	for (install::InstallError e : {install::InstallError::FolderOwned, install::InstallError::ReplaceBlocked, install::InstallError::ReplaceShared}) {
		install::PrimaryInput in;
		in.device = install::Device::Sd;
		in.index = install::PrimaryInput::Index::Current;
		in.last = install::PrimaryInput::Last::Failed;
		in.lastError = install::installErrorText(e, install::Device::Sd, 0, 0, "wiimc-extras");
		const detaillayout::Block b = detaillayout::layoutBlock(detailInput(install::primaryView(in), true, {}, 640), m);
		CHECK(!b.cut && b.pt == textsize::basePt(textsize::Role::Caption) && b.end <= 480 - theme::bottomBarH);
	}
	textsize::setScale(1.0f);
}

// A failed Delete leaves the app installed (or with an update): its reason goes under the folder line. Every delete message, with every kind
// of damage, at both sizes and widths: nothing reaches the bottom bar, the folder line has its place, and Large cuts nothing Normal shows.
void testDetailDeleteFailures() {
	Env env;
	const detaillayout::Measure m = detailMeasure(env.t);
	std::vector<std::string> texts;
	for (int e = 0; e <= (int)install::DeleteError::AlreadyDeleting; e++)
		for (install::Device dev : {install::Device::Sd, install::Device::Usb})
			for (int damage = 0; damage < 6; damage++) {
				install::DeleteDamage d;
				if (damage == 1 || damage == 5) d.records = {"apps/OpenShop/installed/a-rather-long-record-name.json"};
				if (damage == 2 || damage == 5) d.listing = true;
				if (damage == 3 || damage == 5) d.tooMany = true;
				if (damage == 4 || damage == 5) d.journal = true;
				texts.push_back(install::deleteErrorText((install::DeleteError)e, dev, d));
			}
	size_t states = 0;
	for (const std::string& text : texts)
		for (float W : {640.0f, 854.0f})
			for (int state = 0; state < 3; state++) { // installed, an update, an update whose label the pill cuts
				const bool update = state > 0;
				install::PrimaryInput in;
				in.device = install::Device::Sd;
				in.index = update ? install::PrimaryInput::Index::UpdateAvailable : install::PrimaryInput::Index::Current;
				in.installedVersion = "0.0.1";
				in.catalogVersion = state == 2 ? "1.2.3-a-very-long-version-name" : "1.2.1";
				in.archiveSize = 123456789;
				install::PrimaryView pv = install::primaryView(in);
				if (state == 2) detaillayout::addLabelLine(pv.caption, pv.label, true);
				textsize::setScale(1.0f);
				const detaillayout::Block ref = detaillayout::layoutBlock(detailInput(pv, true, text, W), m);
				textsize::setScale(textsize::kLargeScale);
				const detaillayout::Block big = detaillayout::layoutBlock(detailInput(pv, true, text, W), m);
				textsize::setScale(1.0f);
				for (const detaillayout::Block* b : {&ref, &big}) {
					CHECK(b->end <= 480 - theme::bottomBarH);
					CHECK(!b->failure.empty() && b->whereY >= b->deleteY + b->deleteH && b->failureY >= b->whereY + b->lineH);
				}
				CHECK(!big.cut || ref.cut);
				states++;
			}
	CHECK(states == texts.size() * 6);
	std::vector<install::CaptionLine> caption{{"v0.0.1 installed"}};
	detaillayout::addLabelLine(caption, "Update to v1.2.1", false);
	CHECK(caption.size() == 2 && caption[0].text == "Update to v1.2.1");
}

// M5 H5a: the scroll bar's geometry at 640 and 854: thumb size and place, no bar when nothing scrolls, the hit area, drag and track click.
void testScrollBarGeometry() {
	using namespace scrollpane;
	for (float W : {640.0f, 854.0f}) {
		const Rect card{254, 76, W - 254 - theme::margin, 480 - 80 - 76};
		const float viewH = card.h - 20, contentH = viewH * 4;
		const Bar b = barGeom(card, 0, viewH, contentH);
		CHECK(b.shows() && b.maxScroll == contentH - viewH);
		CHECK(b.track.y == card.y + kTrackPad && b.track.h == card.h - 2 * kTrackPad && b.track.w == kBarW);
		CHECK(std::abs(b.thumb.h - b.track.h / 4) < 0.01f && b.thumb.y == b.track.y);
		CHECK(std::abs(barGeom(card, b.maxScroll, viewH, contentH).thumb.bottom() - b.track.bottom()) < 0.01f);
		CHECK(std::abs(barGeom(card, b.maxScroll / 2, viewH, contentH).thumb.cy() - b.track.cy()) < 0.01f);
		CHECK(barGeom(card, 0, viewH, viewH * 1000).thumb.h == kMinThumb);
		// The hit area: wider than the widened bar, the same at both widths, clear of the text column and on the screen.
		const Bar wide = barGeom(card, 0, viewH, contentH, kBarWideW);
		CHECK(b.hit.w == kBarHitW && wide.hit.x == b.hit.x && wide.hit.h == b.hit.h);
		CHECK(wide.thumb.x >= b.hit.x && wide.thumb.right() <= b.hit.right() && wide.thumb.right() <= card.right());
		CHECK(b.hit.right() <= W && b.hit.x >= card.right() - 14 - 8 - 2);
		CHECK(besideBar(card).right() == b.hit.x && besideBar(card).x == card.x);
		// Nothing to scroll: no bar.
		for (float content : {viewH, viewH - 40, 0.0f}) {
			const Bar none = barGeom(card, 0, viewH, content);
			CHECK(!none.shows() && none.hit.w == 0 && none.thumb.h == 0);
		}
		// Drag: the pointer's travel maps to the scroll, from where the thumb was taken, and clamps.
		const float grab = 5, travel = b.track.h - b.thumb.h;
		CHECK(dragScroll(b, b.track.y + grab, grab) == 0);
		CHECK(std::abs(dragScroll(b, b.track.y + grab + travel / 2, grab) - b.maxScroll / 2) < 0.01f);
		CHECK(dragScroll(b, 1e5f, grab) == b.maxScroll && dragScroll(b, -1e5f, grab) == 0);
		// Track click: a page toward the click, clamped.
		const Bar mid = barGeom(card, b.maxScroll / 2, viewH, contentH);
		const float page = pageStep(viewH, 20);
		CHECK(page == viewH - 30 && pageStep(40, 30) == 30);
		CHECK(pageToward(mid, b.maxScroll / 2, mid.track.bottom() - 1, page) == b.maxScroll / 2 + page);
		CHECK(pageToward(mid, b.maxScroll / 2, mid.track.y + 1, page) == b.maxScroll / 2 - page);
		CHECK(pageToward(mid, 10, mid.track.y, page) == 0 && pageToward(mid, b.maxScroll - 10, mid.track.bottom(), page) == b.maxScroll);
		CHECK(onThumb(mid, mid.thumb.y - kThumbSlack) && onThumb(mid, mid.thumb.bottom()) && !onThumb(mid, mid.thumb.y - kThumbSlack - 1));
	}
	// A very short card (Detail's one-line panel): the track keeps room to travel.
	const Bar small = barGeom({300, 300, 300, 52}, 0, 52, 120);
	CHECK(small.track.h - small.thumb.h >= 20);
	// Detail's description: scrolls only when the lines do not fit, and a panel too short for a line still scrolls two.
	CHECK(detaillayout::descriptionHeight(3, 20, 100) == 100 && detaillayout::descriptionHeight(10, 20, 100) == 220);
	CHECK(detaillayout::descriptionHeight(1, 24, 40) == 40 && detaillayout::descriptionHeight(2, 24, 40) == 68);
}

// M5 H5a: the bar's input and drawing: press and drag, a track click, the widening, and nothing when nothing scrolls.
void testScrollBarControl() {
	using namespace scrollpane;
	Env env;
	State st;
	const Rect card{254, 76, 362, 324};
	const float viewH = 304;
	float contentH = 1304;
	const Id id = makeId("test:bar");
	auto frame = [&](const Input& in) {
		env.ui.beginFrame(in, 1.0f / 60);
		SDL_SetRenderDrawColor(env.r, 255, 255, 255, 255);
		SDL_RenderClear(env.r);
		st.barInput(env.ui, id, card, viewH, contentH, pageStep(viewH, 20));
		const float off = st.update(env.ui, contentH - viewH, viewH, 20, false);
		drawBar(env.ui, id, card, off, viewH, contentH);
		env.t.endFrame();
	};
	auto held = [&](float x, float y) {
		Input in = env.pointerAt(x, y, true);
		in.held = BTN_CONFIRM;
		return in;
	};
	// How many pixels wide the bar is on a row across the track.
	auto width = [&](int y) {
		int n = 0;
		for (int x = (int)card.right() - 24; x < (int)card.right(); x++) {
			const Uint8* p = static_cast<const Uint8*>(env.s->pixels) + y * env.s->pitch + x * 4;
			if (p[0] != 255 || p[1] != 255 || p[2] != 255) n++;
		}
		return n;
	};
	const Bar b = barGeom(card, 0, viewH, contentH);
	const float cx = card.right() - kBarFromRight, ty = b.thumb.y + 10;
	const int row = (int)b.track.cy();
	for (int i = 0; i < 3; i++) frame(env.pointerAt(5, 5, i == 0));
	CHECK(width(row) == (int)kBarW); // thin at rest
	for (int i = 0; i < 60; i++) frame(env.pointerAt(cx - 12, 300, true)); // over the hit area, off the drawn bar
	CHECK(width(row) == (int)kBarWideW);
	for (int i = 0; i < 60; i++) frame(env.pointerAt(5, 5, true));
	CHECK(width(row) == (int)kBarW);

	// Press on the thumb and drag: the content follows at once, past the ends it clamps, and the bar stays wide off its hit area.
	frame(env.pointerAt(cx, ty, true));
	Input down = held(cx, ty);
	down.pressed = BTN_CONFIRM;
	frame(down);
	CHECK(env.ui.grabbed(id) && st.target == 0);
	const float travel = b.track.h - b.thumb.h;
	frame(held(cx - 300, ty + travel / 2));
	CHECK(std::abs(st.shown - b.maxScroll / 2) < 0.5f && st.shown == st.target);
	for (int i = 0; i < 60; i++) frame(held(cx - 300, ty + travel / 2));
	CHECK(width(row) >= (int)kBarWideW);
	frame(held(cx, 2000));
	CHECK(st.shown == b.maxScroll);
	frame(held(cx, -2000));
	CHECK(st.shown == 0);
	frame(env.pointerAt(cx, 200, true)); // released: moving on does nothing
	frame(env.pointerAt(cx, 300, true));
	CHECK(!env.ui.grabbed(id) && st.target == 0);

	// A click on the track below the thumb pages once, eased; holding it does not repeat.
	Input click = held(cx, b.track.bottom() - 4);
	click.pressed = BTN_CONFIRM;
	frame(click);
	const float page = pageStep(viewH, 20);
	CHECK(st.target == page && st.shown > 0 && st.shown < page && !env.ui.grabbed(id));
	for (int i = 0; i < 60; i++) frame(held(cx, b.track.bottom() - 4));
	CHECK(st.target == page && st.shown == page);

	// Nothing to scroll: nothing drawn, nothing to press.
	contentH = viewH;
	st.reset();
	for (int i = 0; i < 3; i++) frame(env.pointerAt(cx, 200, true));
	CHECK(width(row) == 0 && !env.ui.focused(id));
}

// M5 H5: one press, at most one sound. The Back pill, the page arrows and the scroll bar play nothing of their own: App::pop plays Back, the page
// turn plays Page, and scrolling is silent. A button that opens or does something still plays Select.
void testOneSoundPerPress() {
	Env env;
	scrollpane::State st;
	const Id barId = makeId("test:bar");
	const Rect card{254, 76, 362, 324}, arrow{4, 200, 40, 60}, arrow2{50, 200, 40, 60}, plain{100, 100, 160, 44};
	bool activated = false;
	auto frame = [&](const Input& in, int which) {
		env.ui.beginFrame(in, 1.0f / 60);
		bool a = false;
		if (which == 0) a = backButton(env.ui);
		if (which == 1) a = arrowButton(env.ui, makeId("test:prev"), arrow, Icon::ChevronLeft);
		if (which == 2) a = arrowButton(env.ui, makeId("test:next"), arrow2, Icon::ChevronRight);
		if (which == 3) st.barInput(env.ui, barId, card, 304, 1304, 270);
		if (which == 4 || which == 5) a = pillButton(env.ui, makeId("test:plain"), plain, "Open", {});
		if (which == 5) st.barInput(env.ui, barId, card, 304, 1304, 270);
		activated = activated || a;
		env.t.endFrame();
	};
	// The sounds of the press frame alone (moving onto a widget has its own tick, a frame or more before).
	auto press = [&](int which, float x, float y) {
		for (int i = 0; i < 3; i++) frame(env.pointerAt(x, y, i == 0), which);
		Input in = env.pointerAt(x, y, false);
		in.pressed = in.held = BTN_CONFIRM;
		activated = false;
		audio::gPlays = 0;
		frame(in, which);
		const int n = audio::gPlays;
		for (int i = 0; i < 3; i++) frame(env.pointerAt(x, y, false), which); // released where it was pressed: nothing more
		CHECK(audio::gPlays == n);
		return n;
	};
	CHECK(press(0, theme::margin + 20, kH - theme::bottomBarH + 30) == 0 && activated);
	CHECK(press(1, arrow.cx(), arrow.cy()) == 0 && activated);
	CHECK(press(2, arrow2.cx(), arrow2.cy()) == 0 && activated);
	const float cx = card.right() - scrollpane::kBarFromRight;
	CHECK(press(3, cx, card.y + 30) == 0 && st.target == 0);    // the thumb
	CHECK(press(3, cx, card.bottom() - 20) == 0 && st.target == 270); // the track
	CHECK(press(4, plain.cx(), plain.cy()) == 1 && activated && audio::gLastSfx == audio::Sfx::Select);

	// The thumb dragged off the bar and released over another item: one hover tick, as for any pointer move onto it.
	{
		st.reset();
		for (int i = 0; i < 3; i++) frame(env.pointerAt(cx, card.y + 30, i == 0), 5);
		Input in = env.pointerAt(cx, card.y + 30, false);
		in.pressed = in.held = BTN_CONFIRM;
		frame(in, 5);
		CHECK(env.ui.grabbed(barId));
		Input drag = env.pointerAt(plain.cx(), plain.cy(), true);
		drag.held = BTN_CONFIRM;
		frame(drag, 5);
		audio::gPlays = 0;
		for (int i = 0; i < 3; i++) frame(env.pointerAt(plain.cx(), plain.cy(), false), 5);
		CHECK(!env.ui.grabbed(barId) && env.ui.focused(makeId("test:plain")) && audio::gPlays == 1 && audio::gLastSfx == audio::Sfx::Hover);
	}

	// "Show apps on" refused because a job started between the press and the switch: the Error sound alone. A switch that goes
	// through sounds once too (here the hook plays Select, as SettingsScreen's does).
	using namespace settingsrows;
	bool busy = false, startJob = false;
	const SettingRow apps = makeAppsDeviceRow({
		[&] { AppsDeviceView v; v.resolved = AppsDev::Sd; v.sdMounted = v.usbMounted = true; v.busy = busy; return v; },
		[](AppsDev) { audio::play(audio::Sfx::Select); },
		[] { audio::play(audio::Sfx::Error); },
	});
	const Rect rowRect{120, 84, 400, 76};
	auto rowPress = [&] {
		for (int i = 0; i < 3; i++) { env.ui.beginFrame(env.pointerAt(rowRect.cx(), rowRect.cy(), i == 0), 1.0f / 60); settingRow(env.ui, makeId("test:apps"), rowRect, apps); env.t.endFrame(); }
		Input in = env.pointerAt(rowRect.cx(), rowRect.cy(), false);
		in.pressed = in.held = BTN_CONFIRM;
		audio::gPlays = 0;
		env.ui.beginFrame(in, 1.0f / 60);
		const bool act = settingRow(env.ui, makeId("test:apps"), rowRect, apps);
		if (startJob) busy = true;
		if (act) apps.activate();
		env.t.endFrame();
		CHECK(act);
		return audio::gPlays;
	};
	CHECK(rowPress() == 1 && audio::gLastSfx == audio::Sfx::Select);
	startJob = true;
	CHECK(rowPress() == 1 && audio::gLastSfx == audio::Sfx::Error);
}

void testDetailChips() {
	Env env;
	const char* labels[] = {"Not for this console", "Changes system memory", "Deprecated", "AI-assisted"};
	for (float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		for (float W : {640.0f, 854.0f}) {
			std::vector<float> wide, narrow;
			for (int i = 0; i < 4; i++) {
				wide.push_back(chipWidth(env.ui, labels[i], i < 2));
				narrow.push_back(chipWidth(env.ui, labels[i], i < 2, textsize::large()));
			}
			const float lw = std::round(W * 0.34f), rx = theme::margin + lw + 22, rw = W - rx - theme::margin;
			const float iy = theme::topBarH + 16 + textsize::box(58, 60) + 2 * textsize::box(42, 46) + textsize::box(46, 50);
			const float bottom = 480 - theme::bottomBarH - 14;
			const detaillayout::Chips c = detaillayout::layoutChips(wide, narrow, rx, rw, iy, bottom, textsize::large());
			CHECK(c.at.size() == 4);
			CHECK(bottom - c.end >= (c.normalSize ? detaillayout::kMinDescriptionFallback : detaillayout::kMinDescription));
			const std::vector<float>& used = c.normalSize ? narrow : wide;
			for (size_t i = 0; i < c.at.size(); i++) CHECK(c.at[i].first + used[i] <= rx + rw);
			if (W == 640.0f) CHECK(c.normalSize == textsize::large());
			if (!textsize::large()) CHECK(!c.normalSize);
		}
	}
	textsize::setScale(1.0f);
	// Too many to fit even at Normal: the last row is left out, the description keeps its room.
	const std::vector<float> huge(5, 300.0f);
	const detaillayout::Chips c = detaillayout::layoutChips(huge, huge, 0, 320, 300, 402, true);
	CHECK(c.normalSize && c.at.size() < 5 && 402 - c.end >= detaillayout::kMinDescriptionFallback);
}

void testUpdateLabel() {
	bool caption = false;
	const auto upTo = [](int limit) { return [limit](int pt) { return pt <= limit; }; };
	// Normal (17, 15).
	CHECK(detaillayout::updateLabelPt(upTo(17), 17, 15, false, caption) == 17 && !caption);
	CHECK(detaillayout::updateLabelPt(upTo(15), 17, 15, false, caption) == 15 && !caption);
	CHECK(detaillayout::updateLabelPt(upTo(14), 17, 15, false, caption) == 15 && caption);
	// Large (20, 18): a label that fits at 17 keeps the usual size (the pill draws it at 17), never the 15 Normal would not use.
	textsize::setScale(textsize::kLargeScale);
	CHECK(detaillayout::updateLabelPt(upTo(20), 20, 18, true, caption) == 20 && !caption);
	CHECK(detaillayout::updateLabelPt(upTo(18), 20, 18, true, caption) == 20 && !caption);
	CHECK(detaillayout::updateLabelPt(upTo(17), 20, 18, true, caption) == 20 && !caption);
	CHECK(detaillayout::updateLabelPt(upTo(15), 20, 18, true, caption) == 18 && !caption);
	CHECK(detaillayout::updateLabelPt(upTo(14), 20, 18, true, caption) == 18 && caption);
	textsize::setScale(1.0f);
}

// The Text size row is as tall whichever of its two subtitles it shows.
void testTextSizeRowHeight() {
	using namespace settingsrows;
	Env env;
	textsize::setScale(textsize::kLargeScale);
	for (float W : {640.0f, 854.0f}) {
		bool saved = true;
		const SettingRow row = makeTextSizeRow({[&] { return saved; }, [&](bool v) { saved = v; }});
		const float rowW = W - 2 * columnInset(W);
		const int same = settingRowSubtitleLines(env.ui, row, rowW);
		saved = false;
		CHECK(settingRowSubtitleLines(env.ui, row, rowW) == same);
		if (W == 640.0f) CHECK(same == 3);
	}
	textsize::setScale(1.0f);
}

dialoglayout::Laid layDialog(Text& t, const std::string& message, int normalSizeAsked, float W, int maxLines = 6, int buttons = 2, bool stacked = false) {
	dialoglayout::Content c;
	c.message = message;
	c.bodyPt = textsize::pt(textsize::Role::Control);
	c.maxBodyLines = maxLines;
	c.normalSize = normalSizeAsked != 0;
	c.buttons = buttons;
	c.stacked = stacked;
	return dialoglayout::layout(t, c, W);
}

void testDialogFallback() {
	Env env;
	size_t large = 0, fellBack = 0, tight = 0;
	for (float W : {640.0f, 854.0f})
		for (int maxLines : {6, 14})
			for (int words = 1; words <= 150; words++) {
				std::string msg;
				for (int i = 0; i < words; i++) msg += i % 3 ? "settings " : "download ";
				textsize::setScale(1.0f);
				const dialoglayout::Laid ref = layDialog(env.t, msg, 0, W, maxLines);
				CHECK(!ref.large && !ref.normal && !ref.tight);
				textsize::setScale(textsize::kLargeScale);
				const dialoglayout::Laid got = layDialog(env.t, msg, 0, W, maxLines);
				if (got.large) {
					large++;
					if (got.tight) tight++;
					CHECK(!got.trimmed && got.ph <= 478 && got.pw == std::min(W - 64, 576.0f));
				} else {
					fellBack++;
					// Exactly what Normal shows: its panel, size and lines.
					CHECK(got.normal && got.pw == ref.pw && got.bodyPt == ref.bodyPt && got.paras == ref.paras && got.trimmed == ref.trimmed);
				}
				textsize::setScale(1.0f);
			}
	CHECK(large > 50 && fellBack > 50 && tight > 0);
	textsize::setScale(textsize::kLargeScale);
	const dialoglayout::Laid asked = layDialog(env.t, "Short.", 1, 640);
	CHECK(!asked.large && asked.normal && asked.bodyPt == textsize::basePt(textsize::Role::Control));
	CHECK(layDialog(env.t, "Short.", 0, 640).large);
	CHECK(!layDialog(env.t, "Short.", 0, 640, 6, 7, true).large); // seven stacked buttons: too tall at Large
	textsize::setScale(1.0f);
}

// Downloads and the app lists at both sizes: every row on exactly one page, each page fits, Large holds fewer, the last page is the rest.
void testPaging() {
	std::vector<install::DlRow> rows;
	for (int i = 0; i < 16; i++) {
		install::DlRow r;
		r.section = i == 0 ? install::DlSection::Now : i < 11 ? install::DlSection::UpNext : install::DlSection::Finished;
		rows.push_back(r);
	}
	const float avail = 480 - theme::bottomBarH - 2 - (theme::topBarH + 8);
	size_t pagesAt[2] = {0, 0};
	for (int large = 0; large < 2; large++) {
		textsize::setScale(large ? textsize::kLargeScale : 1.0f);
		for (size_t n = 0; n <= rows.size(); n++) {
			const std::vector<install::DlRow> some(rows.begin(), rows.begin() + (long)n);
			const std::vector<size_t> starts = paging::downloadPageStarts(some, avail);
			CHECK(!starts.empty() && starts[0] == 0);
			for (size_t p = 0; p < starts.size(); p++) {
				const size_t end = p + 1 < starts.size() ? starts[p + 1] : n;
				CHECK(n == 0 || (starts[p] < end && end <= n));
				float h = 0;
				for (size_t i = starts[p]; i < end; i++) {
					if (i == starts[p] || some[i].section != some[i - 1].section) h += paging::dlHeadH() + (i == starts[p] ? 0 : paging::kDlSecGap);
					h += paging::dlRowHeight(some[i].section) + (i + 1 < end ? paging::kDlRowGap : 0);
				}
				CHECK(h <= avail);
			}
		}
		pagesAt[large] = paging::downloadPageStarts(rows, avail).size();
		const int per = paging::listPerPage();
		CHECK(per == (large ? 4 : 5));
		CHECK(paging::pageCount(0, per) == 1 && paging::pageCount(per, per) == 1 && paging::pageCount(per + 1, per) == 2);
		for (int n = 1; n <= 65; n++) {
			const int pages = paging::pageCount(n, per), last = n - (pages - 1) * per;
			CHECK(last >= 1 && last <= per);
		}
	}
	CHECK(pagesAt[1] > pagesAt[0]);
	textsize::setScale(1.0f);
}

// A list page turned to a shorter last page: focus stays on the same row where there is one, else goes to the first row.
void testListFocusKept() {
	for (int from : {1, 3}) {
		Env env;
		auto frame = [&](int shown) {
			env.ui.beginFrame(Input{}, 1.0f / 60);
			for (int i = 0; i < shown; i++) {
				const Id id = makeId("list:row", (uint32_t)i);
				env.ui.item(id, {52, 100.0f + 70 * i, 500, 62});
				if (i == 0) env.ui.setDefaultFocus(id);
			}
			env.t.endFrame();
		};
		frame(4);
		env.ui.focusForDpad(makeId("list:row", (uint32_t)from));
		frame(4);
		CHECK(env.ui.focused(makeId("list:row", (uint32_t)from)));
		for (int i = 0; i < 3; i++) frame(2);
		if (from < 2) {
			CHECK(env.ui.focused(makeId("list:row", (uint32_t)from)));
		} else {
			// The focused row is not on this page: nothing is highlighted until the next D-pad press, which takes the first row.
			Input down;
			down.repeat = BTN_DOWN;
			env.ui.beginFrame(down, 1.0f / 60);
			CHECK(env.ui.focused(makeId("list:row", 0)));
		}
	}
}
} // namespace

// M4 Increment 18: a row or pill drawn moved (an entrance, a page slide) is still hit at its resting place, and only there; a press during
// the movement activates it.
void testPosedHitArea() {
	Env env;
	const Rect r{100, 100, 160, 40};
	const Id id = makeId("posed:pill");
	const auto frame = [&](float px, float py, bool press) {
		Input in;
		in.pointerValid = in.pointerMoved = true;
		in.px = px;
		in.py = py;
		if (press) in.pressed = BTN_CONFIRM;
		env.ui.beginFrame(in, 1.0f / 60);
		const PosedDraw posed(env.ui, {72, 10, 0.3f});
		return pillButton(env.ui, id, r, "Label");
	};
	frame(110, 120, false);
	CHECK(frame(110, 120, true)); // the resting place, though the pill is drawn 72 px to the right
	frame(300, 130, false);
	CHECK(!frame(300, 130, true)); // where it is drawn right now
	CHECK(env.g.mod.dx == 0 && env.g.mod.alpha == 1 && env.t.mod.dy == 0); // the scope put it back
}

// M4 Increment 16: a lang file that makes the Replace question longer. The queue check measures the translated text: every question it lets through draws in
// full with the real Text (nothing trimmed, inside the screen), and one that would not is refused (TooLong), never cut.
void testReplaceTranslated(const char* fallback, const char* filler) {
	Env env;
	if (fallback) env.t.setFallbackPath(fallback);
	install::ReplaceOwner o;
	o.slug = "old";
	o.name = "Old App";
	o.shared = {"old"};
	const std::vector<install::ReplaceOwner> owners{o};
	for (const char* key : {"replace.downloaded", "install.to_sd"}) {
		size_t asked = 0;
		bool refused = false;
		for (const bool paragraphs : {false, true}) {
			std::string extra;
			for (int n = 0; n < 200; n++) {
				extra += paragraphs && std::string(key) == "replace.downloaded" && n % 3 == 0 ? std::string("\\n\\n") + filler : std::string(" ") + filler;
				const std::string base = std::string(key) == "replace.downloaded" ? "Replacing {1} removes it from your card, then installs {0}." : "Installs to: SD card";
				i18n::applyOverride(std::string(key) + "=" + base + extra + "\n");
				const install::ReplaceStep st = install::nextReplaceStep("New App", owners, {}, install::Device::Sd, "sd");
				if (st.action == install::ReplaceStep::Action::TooLong) {
					refused = true;
					break;
				}
				CHECK(st.action == install::ReplaceStep::Action::Ask);
				asked++;
				const install::ConfirmText later = install::replaceConfirmText("New App", o, install::Device::Sd, "sd", true, 0, 1);
				for (const install::ConfirmText* t : {&st.text, &later})
					for (const float W : {640.0f, 854.0f}) {
						dialoglayout::Content c;
						c.message = t->message;
						c.footnote = t->footnote;
						c.bodyPt = textsize::pt(textsize::Role::Body);
						c.maxBodyLines = install::kReplaceBodyLines;
						c.normalSize = !install::replaceShownLarge(*t);
						c.noTrim = true;
						c.buttons = 2;
						const dialoglayout::Laid L = dialoglayout::layout(env.t, c, W);
						CHECK(!L.trimmed && L.ph <= 480 && L.footLines.size() <= 1 && L.bodyPt == (L.large ? textsize::pt(textsize::Role::Body) : textsize::basePt(textsize::Role::Body)));
						std::string drawn, wanted;
						for (const auto& para : L.paras)
							for (const std::string& line : para) drawn += line;
						for (const std::string& line : L.footLines) drawn += line;
						for (const char ch : t->message + t->footnote)
							if (ch != ' ' && ch != '\n') wanted += ch;
						drawn.erase(std::remove(drawn.begin(), drawn.end(), ' '), drawn.end());
						CHECK(drawn == wanted);
					}
			}
		}
		CHECK(asked > 0 && refused);
		i18n::reset();
	}
}

// A translated warning that must never be trimmed (Settings' check-off question) and is far too long steps its size down until it fits the screen.
void testNoTrimShrinks() {
	Env env;
	bool shrunk = false;
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		for (const int words : {20, 100, 160}) { // the English question has under 40
			std::string msg;
			for (int i = 0; i < words; i++) msg += "settings ";
			dialoglayout::Content c;
			c.message = msg;
			c.bodyPt = textsize::pt(textsize::Role::Control);
			c.noTrim = true;
			c.buttons = 2;
			const dialoglayout::Laid L = dialoglayout::layout(env.t, c, 640);
			CHECK(!L.trimmed && L.ph <= 480);
			if (L.bodyPt < textsize::basePt(textsize::Role::Control)) shrunk = true;
		}
		textsize::setScale(1.0f);
	}
	CHECK(shrunk);
}

// M5 H1a: the top bar's square buttons. Every screen title that has them fits beside them at Normal and Large, the pointer reaches the
// whole square, and A and the D-pad reach all three.
void testTopBarSquares() {
	TopBarButtons buttons;
	for (auto& b : buttons.b) b.visible = true;
	buttons[TopBarAction::Downloads].active = true;
	buttons[TopBarAction::Downloads].progress = 0.42f;
	buttons[TopBarAction::Downloads].badge = Badge{"2"};
	const topbar::Layout lay = topbar::layout((float)kW, theme::margin, {true, true, true});
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		Env env;
		for (const float width : {640.0f, 854.0f}) {
			const float room = topbar::layout(width, theme::margin, {true, true, true}).titleRight - theme::margin;
			for (const std::string_view title : {std::string_view(kAppName), tr("search.title"), std::string_view("My apps"),
			                                     std::string_view("Widgets preview"), std::string_view("Network test")})
				CHECK(env.t.width(Font::Bold, textsize::pt(textsize::Role::ScreenTitle), title) <= (int)room);
		}
		textsize::setScale(1.0f);
	}

	Env env;
	std::optional<TopBarAction> got;
	auto step = [&](const Input& in) {
		env.ui.beginFrame(in, 1.0f / 60);
		got = drawTopBar(env.ui, kLong, "a subtitle", &buttons);
		env.t.endFrame();
	};
	// The square's top and bottom rows of pixels, outside the slot, still click.
	for (int i = 0; i < topbar::kCount; i++) {
		const topbar::Box sq = topbar::square(lay.rect[i]);
		for (const float y : {sq.y + 0.5f, sq.y + sq.h - 0.5f}) {
			step(env.pointerAt(sq.x + sq.w / 2, y, true));
			Input press = env.pointerAt(sq.x + sq.w / 2, y, false);
			press.pressed = BTN_CONFIRM;
			step(press);
			CHECK(got && (int)*got == i);
		}
	}
	// D-pad: left to Downloads, then right across the three, A on each.
	Env pad;
	auto key = [&](uint32_t b) {
		Input in;
		in.pressed = in.repeat = b;
		pad.ui.beginFrame(in, 1.0f / 60);
		got = drawTopBar(pad.ui, kAppName, {}, &buttons);
		pad.t.endFrame();
	};
	key(0);
	key(BTN_RIGHT);
	key(BTN_LEFT);
	key(BTN_LEFT);
	for (int i = 0; i < topbar::kCount; i++) {
		CHECK(anyTopBarFocused(pad.ui));
		key(BTN_CONFIRM);
		CHECK(got && (int)*got == i);
		key(BTN_RIGHT);
	}
}

// squareButton on its own: the pointer reaches `hit` (also where it is outside the D-pad rect and the face), A activates.
void testSquareButton() {
	const Rect nav{100, 108, 52, 38}, hit{100, 105, 52, 44}, face{104, 105, 44, 44};
	const Id id = makeId("test:square");
	Env env;
	bool got = false;
	auto step = [&](const Input& in) {
		env.ui.beginFrame(in, 1.0f / 60);
		got = squareButton(env.ui, id, nav, hit, face, Icon::Download);
		env.t.endFrame();
	};
	for (const float y : {105.5f, 148.5f}) {
		step(env.pointerAt(126, y, true));
		Input press = env.pointerAt(126, y, false);
		press.pressed = BTN_CONFIRM;
		step(press);
		CHECK(got);
	}
	Input away = env.pointerAt(126, 160, true);
	away.pressed = BTN_CONFIRM;
	step(away);
	CHECK(!got);
}

// The badge leaves the Download arrow whole and stays on the bar, and a one-character badge stays off the Refresh square (a wider
// one does not: no position clears both the arrow and Refresh, open with the user): at 640 and 854 (squeezed to 640 as on the
// Wii), Normal and Large, with and without the progress strip.
void testSquareBadgeClear() {
	for (const float width : {640.0f, 854.0f})
		for (const float scale : {1.0f, textsize::kLargeScale})
			for (const bool progress : {false, true}) {
				textsize::setScale(scale);
				Env env;
				const float sx = (float)kW / width;
				env.g.attachForTest(env.r, (int)width, kH, sx);
				const topbar::Layout lay = topbar::layout(width, theme::margin, {true, true, true});
				const topbar::Box sq = topbar::square(lay.rect[0]), next = topbar::square(lay.rect[1]);
				TopBarButtons buttons;
				for (auto& b : buttons.b) b.visible = true;
				if (progress) buttons[TopBarAction::Downloads].progress = 0.42f;
				auto draw = [&](const std::string& badge) {
					if (badge.empty()) buttons[TopBarAction::Downloads].badge.reset();
					else buttons[TopBarAction::Downloads].badge = Badge{badge};
					SDL_FillRect(env.s, nullptr, 0);
					env.ui.beginFrame(Input{}, 1.0f / 60);
					drawTopBar(env.ui, "x", {}, &buttons);
					env.t.endFrame();
					SDL_RenderFlush(env.r);
					const uint8_t* p = static_cast<const uint8_t*>(env.s->pixels);
					return std::vector<uint8_t>(p, p + (size_t)env.s->h * env.s->pitch);
				};
				const std::vector<uint8_t> bare = draw("");
				for (const char* text : {"2", "!", "12"}) {
					const std::vector<uint8_t> with = draw(text);
					int arrow = 0, kept = 0;
					for (int y = (int)sq.y; y < (int)(sq.y + sq.h); y++)
						for (int x = (int)(sq.x * sx); x < (int)((sq.x + sq.w) * sx); x++) {
							const size_t i = (size_t)y * env.s->pitch + x * 4;
							const Color c = theme::squareGlyph;
							if (std::abs(bare[i] - c.r) > 12 || std::abs(bare[i + 1] - c.g) > 12 || std::abs(bare[i + 2] - c.b) > 12) continue;
							arrow++;
							if (bare[i] == with[i] && bare[i + 1] == with[i + 1] && bare[i + 2] == with[i + 2]) kept++;
						}
					const Rect rim = squareBadgeRect(env.ui, {sq.x, sq.y, sq.w, sq.h}, Badge{text}).inset(-2);
					CHECK(arrow > 50 && kept == arrow);
					CHECK(rim.y >= 0 && rim.bottom() <= theme::topBarH);
					if (std::string_view(text).size() == 1) CHECK(rim.right() < next.x);
				}
				textsize::setScale(1.0f);
			}
}

// The rows and columns of `s` that differ from white: {x0, y0, x1, y1}, x1 / y1 past the end; x1 = 0 for none.
SDL_Rect inkBox(SDL_Surface* s) {
	int x0 = s->w, y0 = s->h, x1 = 0, y1 = 0;
	for (int y = 0; y < s->h; y++) {
		const Uint8* p = (const Uint8*)s->pixels + y * s->pitch;
		for (int x = 0; x < s->w; x++, p += 4)
			if (p[0] != 255 || p[1] != 255 || p[2] != 255) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
	}
	return {x0, y0, x1, y1};
}

void testGlyphText() {
	using glyphs::Button;
	const auto fam = glyphs::ControllerFamily::WiiRemote;
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		GlyphEnv env;
		const int pt = textsize::pt(textsize::Role::Hint);
		const std::string b = glyphtext::mark(Button::B), a = glyphtext::mark(Button::A), s = "Press " + b + " to cancel";
		const int bw = glyphs::extent(fam, Button::B, pt).w;
		CHECK(env.t.width(Font::Medium, pt, s) == env.t.width(Font::Medium, pt, "Press ") + bw + env.t.width(Font::Medium, pt, " to cancel"));
		CHECK(env.t.width(Font::Medium, pt, a + a) == 2 * glyphs::extent(fam, Button::A, pt).w);
		// A small glyph leaves the line as it is; the large ones grow it, by an even number.
		const int lh = env.t.lineHeight(Font::Medium, pt);
		CHECK(env.t.lineHeight(Font::Medium, pt, "no button") == lh && env.t.bleed(Font::Medium, pt, "no button") == 0);
		CHECK(env.t.lineHeight(Font::Medium, pt, glyphtext::mark(Button::Home)) <= lh + 2); // a small one: the line as it is, or nearly
		const int tall = env.t.lineHeight(Font::Medium, pt, s + a);
		CHECK(tall > lh && (tall - lh) % 2 == 0 && tall >= glyphs::extent(fam, Button::A, pt).h + 4 && env.t.bleed(Font::Medium, pt, a) * 2 == tall - lh);
		// Ellipsis: a glyph is kept whole or left out, never cut.
		const std::string line = "ab " + a + " cd " + b + " ef";
		for (int w = 1; w <= env.t.width(Font::Medium, pt, line); w++) {
			std::string e = env.t.ellipsize(Font::Medium, pt, line, w);
			if (e == line) continue;
			CHECK(e.size() >= 3);
			e.resize(e.size() - 3); // "…"
			CHECK(line.compare(0, e.size(), e) == 0);
			for (size_t i = 0; i < e.size(); i++)
				if (e[i] == '\xEF') CHECK(glyphtext::markAt(e, i) >= 0);
		}
		// Wrap: every line fits and no glyph is lost or cut, at every width; a glyph can start and end a line.
		const std::string para = a + " first, then hold " + b + " and drag, then press " + a;
		bool startsAndEnds = false;
		for (int w = 60; w <= 320; w += 7) {
			const std::vector<std::string> lines = env.t.wrap(Font::Medium, pt, para, w);
			int marks = 0;
			for (const std::string& l : lines) {
				CHECK(env.t.width(Font::Medium, pt, l) <= w + 2);
				for (size_t at = glyphtext::findMark(l); at != std::string::npos; at = glyphtext::findMark(l, at + 3)) marks++;
			}
			CHECK(marks == 3);
			startsAndEnds = startsAndEnds || (lines.size() > 1 && glyphtext::markAt(lines.front(), 0) >= 0 && glyphtext::markAt(lines.back(), lines.back().size() - 3) >= 0);
		}
		CHECK(startsAndEnds);
		// No painter, or one that can't draw the glyph: the bracketed name, as plain text.
		NoGlyphs none;
		for (glyphs::Painter* p : {(glyphs::Painter*)nullptr, (glyphs::Painter*)&none}) {
			env.t.setGlyphs(p);
			CHECK(env.t.width(Font::Medium, pt, s) == env.t.width(Font::Medium, pt, "Press [B] to cancel"));
			CHECK(env.t.lineHeight(Font::Medium, pt, a) == lh);
			env.t.draw(Font::Medium, pt, s, 10, 10, Color{0, 0, 0});
		}
		CHECK(env.t.cacheCount() == 1); // drawn as the very string "Press [B] to cancel"
		env.t.draw(Font::Medium, pt, "Press [B] to cancel", 10, 10, Color{0, 0, 0});
		CHECK(env.t.cacheCount() == 1);
		env.t.setGlyphs(&env.g);
		CHECK(env.t.cacheCount() == 0);
		env.t.draw(Font::Medium, pt, a, 10, 10, Color{0, 0, 0});
		env.t.draw(Font::Medium, pt, b, 10, 40, Color{0, 0, 0});
		CHECK(env.t.cacheCount() == 2); // the key has the button
		CHECK(glyphtext::plain(s) == "Press [B] to cancel");
	}
	textsize::setScale(1.0f);
}

// Nothing of any glyph, shadow included, reaches outside the line the text asks for, at any size; its colours are its own and it fades with the text.
void testGlyphInLine() {
	using textsize::Role;
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		GlyphEnv env;
		for (Role role : {Role::Caption, Role::Hint, Role::Body, Role::Control, Role::Emphasis, Role::DialogTitle})
			for (int i = 0; i < glyphs::kButtons; i++) {
				const int pt = textsize::pt(role);
				const std::string m = glyphtext::mark((glyphs::Button)i);
				const int y = 100, lh = env.t.lineHeight(Font::Medium, pt, m), bleed = env.t.bleed(Font::Medium, pt, m);
				SDL_FillRect(env.s, nullptr, SDL_MapRGBA(env.s->format, 255, 255, 255, 255));
				env.t.draw(Font::Medium, pt, m, 100, (float)(y + bleed), Color{255, 0, 0});
				SDL_RenderFlush(env.r);
				const SDL_Rect box = inkBox(env.s);
				const bool inside = box.w > 0 && box.y >= y && box.h <= y + lh && box.x >= 98 && box.w <= 100 + env.t.width(Font::Medium, pt, m) + 2;
				CHECK(inside);
				if (!inside) std::printf("  glyph %d pt %d: ink %d..%d, line %d..%d\n", i, pt, box.y, box.h, y, y + lh);
			}
		// Not tinted by the text's colour; half as strong at half alpha.
		const std::string home = glyphtext::mark(glyphs::Button::Home);
		auto darkest = [&](Color c) {
			SDL_FillRect(env.s, nullptr, SDL_MapRGBA(env.s->format, 255, 255, 255, 255));
			env.t.draw(Font::Medium, 24, home, 100, 100, c);
			SDL_RenderFlush(env.r);
			int least = 255 * 3, reddest = 0;
			for (int y = 80; y < 160; y++)
				for (int x = 90; x < 160; x++) {
					const Uint8* p = (const Uint8*)env.s->pixels + y * env.s->pitch + x * 4;
					least = std::min(least, p[0] + p[1] + p[2]);
					reddest = std::max(reddest, p[0] - p[1]);
				}
			CHECK(reddest < 60);
			return least;
		};
		const int full = darkest(Color{255, 0, 0}), faded = darkest(Color{255, 0, 0, 100});
		CHECK(full < faded && faded < 255 * 3);
	}
	textsize::setScale(1.0f);
}

// Dialogs, settings rows and the Replace fit check make the room glyphs need.
void testGlyphFits() {
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		GlyphEnv env;
		const std::string a = glyphtext::mark(glyphs::Button::A);
		dialoglayout::Content c;
		c.message = "Press OK to go on.";
		c.bodyPt = textsize::pt(textsize::Role::Control);
		const dialoglayout::Laid plainBox = dialoglayout::layout(env.t, c, 640);
		const std::string msg = "Press " + a + " to go on.";
		c.message = msg;
		const dialoglayout::Laid glyphBox = dialoglayout::layout(env.t, c, 640);
		CHECK(glyphBox.ph - plainBox.ph == 2.0f * (float)env.t.bleed(Font::Medium, glyphBox.bodyPt, a) && glyphBox.ph > plainBox.ph);
		settingsrows::SettingRow row = settingsrows::makeHelpRow([] {});
		row.subtitle = [] { return std::string("Controls and fixing problems"); };
		CHECK(settingRowGlyphRoom(env.ui, row, 592) == 0);
		row.subtitle = [&] { return "Press " + a + " to switch."; };
		const float room = settingRowGlyphRoom(env.ui, row, 592);
		const float before = settingsrows::rowHeight(row);
		row.glyphRoom = room;
		CHECK(room > 0 && settingsrows::rowHeight(row) == before + room);
		// The Replace check's width is never less than the real one.
		for (int i = 0; i < glyphs::kButtons; i++) {
			const std::string s = "Press " + glyphtext::mark((glyphs::Button)i) + " now" + glyphtext::mark((glyphs::Button)i);
			for (int pt : {textsize::basePt(textsize::Role::Body), textsize::pt(textsize::Role::Body), textsize::pt(textsize::Role::Control)}) {
				CHECK(install::replaceWidthUpperBound(s, pt) >= env.t.width(Font::Medium, pt, s));
				CHECK(install::replaceWidthUpperBound(s, pt) >= env.t.width(Font::Medium, pt, glyphtext::plain(s)));
			}
		}
	}
	textsize::setScale(1.0f);
}

// M5 H6b review: outside text can't draw a button, whatever door it comes through.
void testOutsideTextNoGlyph() {
	GlyphEnv env;
	const std::string name = "Homebrew \xEF\xB7\x92 Browser"; // U+FDD2, B's mark
	CHECK(glyphtext::hasMarks(name));
	for (const std::string& shown : {sanitizeText(name, true), install::shownName(name), settingsrows::trackDisplayName("music/" + name),
	                                 install::versionLabel(name), install::parseMetaXml("<app><name>" + name + "</name></app>").name}) {
		CHECK(!glyphtext::hasMarks(shown) && shown == "Homebrew  Browser");
		env.t.draw(Font::Medium, 16, shown, 10, 10, Color{0, 0, 0});
	}
	// A toast names the app and its folder, both of which can come from the card (M5 H6c).
	for (const install::JobKind kind : {install::JobKind::Install, install::JobKind::Update, install::JobKind::Delete}) {
		for (const bool failed : {false, true}) {
			const toasts::Toast t = toasts::resultToast(kind, failed, name, name, "sd", name, name, kind == install::JobKind::Delete ? "" : name);
			CHECK(!glyphtext::hasMarks(t.title) && !glyphtext::hasMarks(t.detail));
			env.t.draw(Font::Medium, 16, t.title, 10, 10, Color{0, 0, 0});
			env.t.draw(Font::Medium, 16, t.detail, 10, 40, Color{0, 0, 0});
		}
	}
	CHECK(toasts::resultToast(install::JobKind::Delete, false, "App", "", "sd", "app", name).detail == "Kept your files in sd:/apps/Homebrew  Browser");
	CHECK(toasts::resultToast(install::JobKind::Install, false, "", "", "sd", "", name).detail == "sd:/apps/Homebrew  Browser");
	CHECK(install::replacedLine({{"slug", name}}) == "Replaced Homebrew  Browser");
	CHECK(env.g.glyphTextures() == 0 && env.g.glyphFailures() == 0); // nothing asked for a glyph
	i18n::applyOverride("button.ok = O\xEF\xB7\x92K\n");
	CHECK(tr("button.ok") == "OK");
	i18n::reset();
}

// M5 H6c: every hint that names a button, in the box its screen gives it, at 640 and 854, Normal and Large: drawn at its own size, never shrunk,
// cut or running into its neighbour. The Wii strings (the PC build says its keys in words). The boxes are the screens' own (ui/BarLayout.h).
void testGlyphHintsFit() {
	GlyphEnv env;
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		const int hint = textsize::pt(textsize::Role::Hint), cap = textsize::pt(textsize::Role::Caption);
		for (const char* key : {"detail.scroll_hint", "search.hint", "platform.scroll_wii", "platform.music_hint_wii", "loading.cancel_hint"}) {
			const std::string_view s = tr(key);
			CHECK(glyphtext::hasMarks(s));
		}
		for (const float W : {640.0f, 854.0f}) {
			const float H = 480, m = theme::margin, bar = theme::bottomBarH;
			auto w = [&](int pt, const char* key) { return (float)env.t.width(Font::Medium, pt, tr(key)); };
			auto h = [&](int pt, const char* key) { return (float)env.t.lineHeight(Font::Medium, pt, tr(key)); };
			// Detail, Search, Help and Licenses: one line in the screen's own box (ui/BarLayout.h), inside the bar, clear of the Back pill.
			for (const auto& [key, boxW] : {std::pair<const char*, float>{"detail.scroll_hint", barlayout::kDetailHintW},
			                                {"search.hint", barlayout::kSearchHintW}, {"platform.scroll_wii", barlayout::kScrollHintW}}) {
				const Rect box = barlayout::rightHint(W, H, m, bar, boxW);
				CHECK(w(hint, key) <= box.w && h(hint, key) <= box.h && box.bottom() <= H && box.x >= m + kBackButtonW);
			}
			// Home: the music hint fits its box and the credit keeps its room beside it.
			const float hintW = w(hint, "platform.music_hint_wii");
			const Rect music = barlayout::homeMusicHint(W, H, m, bar, hintW), credit = barlayout::homeCredit(W, H, m, bar, hintW);
			CHECK(h(hint, "platform.music_hint_wii") <= music.h && credit.right() <= music.x && music.bottom() <= H);
			if (w(hint, "home.credit") > credit.w) {
				// Two lines, never cut: with Large text they fall back to the Normal size when the room is short (Text::drawIn).
				for (const char* line : {"home.credit_line1", "home.credit_line2"})
					CHECK((float)env.t.width(Font::Medium, env.t.fitPt(Font::Medium, cap, tr(line), credit.w), tr(line)) <= credit.w);
			}
			// Loading, during a Refresh: under the chip's slot and above the catalog's credit.
			CHECK(w(hint, "loading.cancel_hint") <= W - 2 * m);
			CHECK(barlayout::loadingCancelY(H) >= barlayout::loadingChipY(H) + 32);
			CHECK(barlayout::loadingCancelY(H) + h(hint, "loading.cancel_hint") <= barlayout::loadingCreditY(H));

			// Help, every topic: each run inside the column, and no two runs on top of each other, glyphs included.
			const float width = W - 254 - theme::margin - 28 - scrollpane::kScrollGap;
			auto measure = [&](helplayout::Style st, std::string_view s) {
				const helplayout::StyleSpec sp = helplayout::spec(st);
				return env.t.width(sp.bold ? Font::Bold : Font::Medium, sp.pt, s);
			};
			int marked = 0;
			for (int topic = 0; topic < helpcontent::kTopicCount; topic++) {
				const helplayout::Doc d =
				    helplayout::build(helpcontent::topicBlocks((helpcontent::Topic)topic), helpcontent::controlRows(), width, measure);
				std::vector<Rect> boxes;
				for (const helplayout::Run& run : d.runs) {
					const helplayout::StyleSpec sp = helplayout::spec(run.style);
					const Font f = sp.bold ? Font::Bold : Font::Medium;
					marked += glyphtext::hasMarks(run.text);
					const float over = (float)env.t.bleed(f, sp.pt, run.text);
					const Rect b{run.x, run.y - over, (float)measure(run.style, run.text), helplayout::lineHeight(run.style) + 2 * over};
					// A wrapped line may pass the column by a few px (kerning; not a glyph matter): it stays inside what the card clips to.
					CHECK(b.x >= 0 && b.right() <= width + scrollpane::kScrollGap + 4 && b.y >= -1 && b.bottom() <= d.height + 1);
					for (const Rect& o : boxes) CHECK(!(b.x < o.right() && o.x < b.right() && b.y < o.bottom() - 1 && o.y < b.bottom() - 1));
					boxes.push_back(b);
				}
			}
			CHECK(marked >= 8);
		}
		textsize::setScale(1.0f);
	}
}

// A glyph whose texture can't be made is tried once; text then writes its name, measured and drawn alike.
void testGlyphFailureCached() {
	Env env; // no pictures loaded: every glyph fails
	env.t.setGlyphs(&env.g);
	const std::string a = glyphtext::mark(glyphs::Button::A);
	for (int i = 0; i < 3; i++) CHECK(!env.g.hasGlyph(glyphs::ControllerFamily::WiiRemote, glyphs::Button::A, 16));
	CHECK(env.g.glyphFailures() == 1 && env.g.glyphTextures() == 0);
	CHECK(!env.g.glyph(glyphs::ControllerFamily::WiiRemote, glyphs::Button::A, 16, 0, 0));
	CHECK(env.t.width(Font::Medium, 16, a) == env.t.width(Font::Medium, 16, "[A]"));
	CHECK(env.t.lineHeight(Font::Medium, 16, a) == env.t.lineHeight(Font::Medium, 16));
	env.t.draw(Font::Medium, 16, a, 10, 10, Color{0, 0, 0});
	env.t.draw(Font::Medium, 16, "[A]", 10, 10, Color{0, 0, 0});
	CHECK(env.t.cacheCount() == 1 && env.g.glyphFailures() == 1);
	env.g.loadGlyphs(); // with the pictures there, it is tried again
	CHECK(env.g.glyphFailures() == 0 && env.g.hasGlyph(glyphs::ControllerFamily::WiiRemote, glyphs::Button::A, 16));
}

// The Replace fit check counts the height a glyph really adds, and a footnote may hold one.
void testReplaceFitGlyphs() {
	const std::string a = glyphtext::mark(glyphs::Button::A);
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		GlyphEnv env;
		for (int pt = 11; pt <= 31; pt++) CHECK(glyphtext::fontLineHeight(pt) == env.t.lineHeight(Font::Medium, pt));
		install::ConfirmText t;
		t.message = "Press " + a + " to go on.";
		t.footnote = "Installs to: SD card";
		CHECK(install::replaceTextFits(t));
		t.footnote = "Press " + a + ".";
		CHECK(install::replaceTextFits(t)); // a footnote with a glyph is not charged a line of its own
		t.message = "Replace it?";
		CHECK(install::replaceTextFits(t));
		// A message of exactly as many lines as fit: the same text with glyphs in it is taller than the box.
		std::string full = "x";
		t.footnote = "y";
		for (t.message = full; install::replaceTextFits(t); t.message = full) full += "\nx";
		full.resize(full.size() - 2);
		t.message = full;
		CHECK(install::replaceTextFits(t));
		t.message = a + full.substr(1);
		CHECK(!install::replaceTextFits(t));
		t.message = full.substr(0, full.size() - 2 - 2) + "\n" + a; // two lines fewer: room for the glyph
		CHECK(install::replaceTextFits(t));
		// Through nextReplaceStep: the mark reaches the message by the device's id, the one part of it that is not a name (names are stripped).
		const std::vector<install::ReplaceOwner> owners{{"old", "Old App", {"old"}, {}}};
		const install::ReplaceStep step = install::nextReplaceStep("New App", owners, {}, install::Device::Sd, "sd" + a);
		CHECK(step.action == install::ReplaceStep::Action::Ask && glyphtext::hasMarks(step.text.message));
		const std::vector<install::ReplaceOwner> marked{{"old", "Old " + a, {"old" + a}, {}}};
		const install::ReplaceStep clean = install::nextReplaceStep("New " + a, marked, {}, install::Device::Sd, "sd");
		CHECK(clean.action == install::ReplaceStep::Action::Ask && !glyphtext::hasMarks(clean.text.message + clean.text.title + clean.text.footnote));
	}
	textsize::setScale(1.0f);
}

int main() {
	testTextSizeRoles();
	testFitPt();
	testLargeWrapStaysInside();
	testReplaceLargeNeverRefusesMore();
	testDetailFailures();
	testDetailDeleteFailures();
	testScrollBarGeometry();
	testScrollBarControl();
	testOneSoundPerPress();
	testDetailChips();
	testUpdateLabel();
	testTextSizeRowHeight();
	testDialogFallback();
	testPaging();
	testListFocusKept();
	testSettingsRowsAtBothSizes();
	SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
	testHoverMakesNoText();
	testGrowingWidthMakesText();
	testAgeSweep();
	testReplaceNeverTrimmed();
	textsize::setScale(textsize::kLargeScale);
	testReplaceNeverTrimmed();
	textsize::setScale(1.0f);
	testBoxes();
	testLatinUntouched();
	testMissingFallback();
	testFallbackFont();
	testWideGlyphs();
	testCombining();
	testFallbackRetry();
	testReplaceNeverTrimmed(kFallback); // the Replace question with names in the fallback font
	textsize::setScale(textsize::kLargeScale);
	testReplaceNeverTrimmed(kFallback);
	textsize::setScale(1.0f);
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		testReplaceTranslated(nullptr, "Ersetzungsvorgang");
		testReplaceTranslated(nullptr, "w w w");
		testReplaceTranslated(kFallback.c_str(), "\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86\xE3\x81\x88");
		textsize::setScale(1.0f);
	}
	testNoTrimShrinks();
	testSettingRowSubtitle();
	testAppsDeviceRowFits();
	testCatalogRowsFit();
	testCreditsAndLicenses();
	testSettingRowInput();
	testSettingRowViewBand();
	testSettingRowRingClip();
	testRowIconsDraw();
	testSwitchKnobGlides();
	testStepAndCycle();
	testPlayerTextFits();
	testVolumeRow();
	testPlayerGrid();
	testPosedHitArea();
	testTopBarSquares();
	testSquareButton();
	testSquareBadgeClear();
	testGlyphText();
	testGlyphInLine();
	testGlyphFits();
	testOutsideTextNoGlyph();
	testGlyphFailureCached();
	testGlyphHintsFit();
	testReplaceFitGlyphs();
	return checkReport("widget_test");
}
