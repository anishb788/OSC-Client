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
#include "ui/Ui.h"
#include "ui/Widgets.h"

namespace audio {
void play(Sfx) {}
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
} // namespace

int main() {
	SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
	testHoverMakesNoText();
	testGrowingWidthMakesText();
	testAgeSweep();
	return checkReport("widget_test");
}
