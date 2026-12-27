// SPDX-License-Identifier: GPL-3.0-or-later
// animdemo=1 (M4 Increments 17 and 18, DEBUGTOOLS builds only; `./dev run --animdemo`): the app plays its animations by itself, one after the other, in a
// loop, with a label saying which. It presses buttons for the user (real input is ignored; HOME ends the demo and hands the controls back). With perf=1 it
// also logs, for each step, what the frames right after the action cost. None of this is in a release build.
#ifdef OPENSHOP_DEBUGTOOLS
#include <algorithm>
#include <iterator>

#include "App.h"
#include "core/Log.h"
#include "core/PerfPhase.h"
#include "gfx/TextSize.h"

using textsize::Role;

namespace {
enum class Do { Home, Press, List, Downloads, MyApps, Settings, Help, Quit };
struct Step {
	int waitMs;        // after the step before it
	const char* label; // the caption from this step on (null = keep)
	Do what;
	uint32_t button;   // Do::Press
	const char* name;  // for the perf line
};
const Step kSteps[] = {
	{600, "Screen fade + Home tiles' entrance", Do::Home, 0, "home"},
	{2200, "Focus ring between widgets", Do::Press, BTN_DOWN, "dpad appears"},
	{700, nullptr, Do::Press, BTN_RIGHT, "ring right"},
	{700, nullptr, Do::Press, BTN_RIGHT, "ring right 2"},
	{700, nullptr, Do::Press, BTN_DOWN, "ring down"},
	{700, nullptr, Do::Press, BTN_DOWN, "ring down 2"},
	{700, nullptr, Do::Press, BTN_LEFT, "ring left"},
	{700, nullptr, Do::Press, BTN_LEFT, "ring left 2"},
	{1200, "Screen push: fade + list rows' entrance", Do::List, 0, "push list"},
	{2200, "List page slide: next page", Do::Press, BTN_PLUS, "slide next"},
	{1100, nullptr, Do::Press, BTN_PLUS, "slide next 2"},
	{1500, "List page slide: previous page", Do::Press, BTN_MINUS, "slide previous"},
	{1100, nullptr, Do::Press, BTN_MINUS, "slide previous 2"},
	{1300, "Focus ring: to the sort pills", Do::Press, BTN_UP, "dpad appears"},
	{700, nullptr, Do::Press, BTN_UP, "ring up"},
	{900, "Press squash on a pill", Do::Press, BTN_CONFIRM, "squash"},
	{900, nullptr, Do::Press, BTN_RIGHT, "ring right"},
	{900, nullptr, Do::Press, BTN_CONFIRM, "squash 2"},
	{900, nullptr, Do::Press, BTN_LEFT, "ring left"},
	{900, nullptr, Do::Press, BTN_CONFIRM, "squash 3"},
	{1300, "Screen pop: fade back", Do::Press, BTN_BACK, "pop"},
	{1500, "Downloads rows' entrance", Do::Downloads, 0, "push downloads"},
	{2400, nullptr, Do::Press, BTN_BACK, "pop"},
	{1300, "My apps rows' entrance", Do::MyApps, 0, "push my apps"},
	{2400, "Focus ring: a My apps row and its Update pill", Do::Press, BTN_DOWN, "dpad appears"},
	{900, nullptr, Do::Press, BTN_DOWN, "myapps ring down"},
	{900, nullptr, Do::Press, BTN_RIGHT, "myapps ring pill"},
	{900, nullptr, Do::Press, BTN_LEFT, "myapps ring row"},
	{900, nullptr, Do::Press, BTN_DOWN, "myapps ring down 2"},
	{1200, nullptr, Do::Press, BTN_BACK, "pop"},
	{1300, "Focus ring: into Settings rows that scroll", Do::Settings, 0, "push settings"},
	{1200, nullptr, Do::Press, BTN_DOWN, "dpad appears"},
	{700, nullptr, Do::Press, BTN_DOWN, "settings down 1"},
	{700, nullptr, Do::Press, BTN_DOWN, "settings down 2"},
	{700, nullptr, Do::Press, BTN_DOWN, "settings down 3"},
	{700, nullptr, Do::Press, BTN_DOWN, "settings down 4"},
	{700, nullptr, Do::Press, BTN_DOWN, "settings down 5"},
	{700, nullptr, Do::Press, BTN_DOWN, "settings down 6"},
	{900, nullptr, Do::Press, BTN_UP, "settings up 1"},
	{700, nullptr, Do::Press, BTN_UP, "settings up 2"},
	{700, nullptr, Do::Press, BTN_UP, "settings up 3"},
	{700, nullptr, Do::Press, BTN_UP, "settings up 4"},
	{700, nullptr, Do::Press, BTN_UP, "settings up 5"},
	{1200, nullptr, Do::Press, BTN_BACK, "pop"},
	{1300, "Focus ring: a Help topic to its card", Do::Help, 0, "push help"},
	{1200, nullptr, Do::Press, BTN_DOWN, "dpad appears"},
	{700, nullptr, Do::Press, BTN_DOWN, "help topic 2"},
	{700, nullptr, Do::Press, BTN_DOWN, "help topic 3"},
	{900, nullptr, Do::Press, BTN_RIGHT, "help ring card"},
	{1100, nullptr, Do::Press, BTN_LEFT, "help ring topic"},
	{1200, nullptr, Do::Press, BTN_BACK, "pop"},
	{1300, "Focus ring in a dialog", Do::Quit, 0, "dialog"},
	{900, nullptr, Do::Press, BTN_RIGHT, "dpad appears"},
	{800, nullptr, Do::Press, BTN_RIGHT, "ring right"},
	{800, nullptr, Do::Press, BTN_LEFT, "ring left"},
	{800, nullptr, Do::Press, BTN_BACK, "dialog closed"},
};
constexpr int kMeasured = 24; // frames after an action that the perf line covers
} // namespace

void App::animDemoTick(Input& in) {
	if (animOver_) return;
	if (in.pressed & BTN_HOME) { // the user wants the app back
		animOver_ = true;
		animLabel_.clear();
		return;
	}
	const bool quit = in.quit;
	in = Input{}; // no pointer and no buttons but the demo's
	in.quit = quit;
	const uint32_t now = std::max<uint32_t>(1, SDL_GetTicks());
	// Waits for the first screen: a catalog, no fade from the loading screen still running, and the card scan done (My apps would have no rows before it).
	if (!animAt_) {
		if (loads.generation() == 0 || fadeDir != 0 || stack.empty() || index_.state() == install::InstalledIndex::State::Scanning) return;
		animAt_ = now;
	}
	const Step& s = kSteps[animStep_];
	if (now - animAt_ < (uint32_t)s.waitMs || fadeDir != 0) return;
	animAt_ = now;
	animStep_ = (animStep_ + 1) % std::size(kSteps);
	if (s.label) animLabel_ = s.label;
	LOG("animdemo: %s", s.name);
	animMeasure_ = {s.name, kMeasured};
	switch (s.what) {
	case Do::Home: (void)resetTo(makeHomeScreen(), false); break;
	case Do::Press: in.pressed = in.repeat = in.held = s.button; break;
	case Do::List: push(makeListScreen("All apps", [](const Catalog& c) { return c.inCategory(""); }, kAllSorts, SortMode::Popular)); break;
	case Do::Downloads: openDownloads(); break;
	case Do::MyApps: openMyApps(); break;
	case Do::Settings: openSettings(); break;
	case Do::Help: push(makeHelpScreen()); break;
	case Do::Quit: quitPrompt(); break;
	}
}

void App::animDemoFrame(double rawMs) {
	AnimMeasure& m = animMeasure_;
	if (!m.left) return;
	const perfphase::Frame& f = perfphase::frame();
	const double draw = f.phaseMs[perfphase::Draw];
	m.worst = std::max(m.worst, rawMs);
	m.drawWorst = std::max(m.drawWorst, draw);
	m.sum += rawMs;
	if (rawMs > 20) m.slow++; // at 60 Hz: a missed vsync
	m.text += f.textMade;
	m.textMax = std::max(m.textMax, f.textMade);
	if (--m.left == 0)
		LOG("animperf: %-16s %d frames: avg %.1f ms, worst %.1f ms, over 20 ms %d, draw worst %.1f ms; text textures made %d, most in one frame %d", m.name, kMeasured,
		    m.sum / kMeasured, m.worst, m.slow, m.drawWorst, m.text, m.textMax);
}

void App::drawAnimDemo() {
	if (animOver_ || animLabel_.empty()) return;
	const int pt = textsize::pt(Role::Micro);
	const float w = (float)text.width(Font::Bold, pt, animLabel_) + 24, h = (float)text.lineHeight(Font::Bold, pt) + 2;
	const Rect r{((float)gfx.width() - w) / 2, (float)gfx.height() - h - 1, w, h};
	gfx.fillRoundRect(r, 6, Color{30, 40, 52, 230});
	text.drawIn(Font::Bold, pt, animLabel_, r, Color{255, 255, 255}, Align::Center);
}
#endif
