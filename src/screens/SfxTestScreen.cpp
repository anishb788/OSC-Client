// SPDX-License-Identifier: GPL-3.0-or-later
// Debug builds only (DEBUGTOOLS=1), M5 H15a: the sound-test screen (`./dev run --screen sfxtest`). One row per UI sound (audio/SfxSet.h): A (or a
// click) plays it. Each row shows the sound's length, loudness and size.
// With sfxdemo=1 (`./dev run --sfxdemo`) it plays every sound by itself, once, then repeats sounds quickly to log how many mixer channels they hold
// at once and whether any had to be halted, and leaves the app (unless quitafter= is given, which then decides when).
#ifdef OPENSHOP_DEBUGTOOLS
#include <algorithm>
#include <cstdio>
#include <memory>

#include "App.h"
#include "audio/Audio.h"
#include "audio/SfxSet.h"
#include "core/Log.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
constexpr int kSounds = (int)audio::Sfx::Count;
const char* const kNames[] = {"Hover", "Select", "Back", "Page", "Error", "HOME", "Key"}; // in the order of audio::Sfx
static_assert(sizeof kNames / sizeof kNames[0] == kSounds);

constexpr double kDemoLeadSec = 1.0; // timing-ok: the demo's pause before the first sound, not an animation
constexpr double kDemoGapSec = 1.1;  // timing-ok: from one sound of the demo to the next

// The overlap runs: one sound again and again, `every` seconds apart; `also` (not Count) is played half way between. The last one asks for more
// channels than there are, so that the halting of the oldest sound is seen to work.
struct Stress {
	const char* name;
	audio::Sfx sound, also;
	int presses;
	double every;
};
constexpr Stress kStress[] = {
    {"keys typed at 10/s", audio::Sfx::Key, audio::Sfx::Count, 20, 0.100},                  // timing-ok: the test's typing speed
    {"Hover swept at 20/s", audio::Sfx::Hover, audio::Sfx::Count, 30, 0.050},               // timing-ok: the test's sweep speed
    {"keys 10/s with Hover between", audio::Sfx::Key, audio::Sfx::Hover, 20, 0.100},        // timing-ok: the same, the pointer moving over the keys
    {"Select pressed at 10/s", audio::Sfx::Select, audio::Sfx::Count, 30, 0.100},           // timing-ok: the longest sound, pressed fast
    {"Select 10/s with Hover between", audio::Sfx::Select, audio::Sfx::Hover, 30, 0.100},   // timing-ok: the same with the pointer moving
    {"Select at 25/s, past the channels", audio::Sfx::Select, audio::Sfx::Count, 40, 0.040}, // timing-ok: more than the channels hold
};
constexpr int kStressRuns = (int)(sizeof kStress / sizeof kStress[0]);

class SfxTestScreen : public Screen {
public:
	explicit SfxTestScreen(bool demo) : demo_(demo) {
		for (int s = 0; s < kSounds; s++) loud_[s] = synth::loudness(synth::render(audio::sfxset::patch((audio::Sfx)s)));
	}

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width();
		drawTopBar(ui, "Sound test", "dev only");
		if (demo_) demoTick(app, ui);

		const float m = theme::margin, rowH = 42, gap = 4;
		float y = theme::topBarH + 10;
		for (int s = 0; s < kSounds; s++, y += rowH + gap) {
			const Rect row{m, y, W - 2 * m, rowH};
			const Id id = makeId("sfxrow", (uint32_t)s);
			ui.silenceNextActivation(); // the row plays its own sound, nothing else
			if (ui.item(id, row)) play(s);
			drawCard(ui, row, ui.hover(id), 10, id);
			if (s == demoRow_) ui.g.roundRectBorder(row, 10, 2.5f, theme::accent, theme::card);
			if (s == 0) ui.setDefaultFocus(id);

			const synth::Loudness& l = loud_[s];
			char numbers[96];
			std::snprintf(numbers, sizeof numbers, "%.0f ms   RMS %.1f   peak %.1f dB   %zu KB", (double)l.seconds * 1000.0, (double)l.rmsDb, (double)l.peakDb,
			              (audio::soundBytes((audio::Sfx)s) + 1023) / 1024);
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Body), kNames[s], {row.x + 14, y, 70, rowH}, theme::text);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), numbers, {row.x + 100, y, row.w - 110, rowH}, theme::textMuted);
		}

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), "A: play",
		            {W - m - 300, (float)ui.g.height() - theme::bottomBarH + 12, 300, 40}, theme::textMuted, Align::Right);
	}

private:
	void play(int s) {
		LOG("sfxtest: play %s", kNames[s]);
		audio::playChecked((audio::Sfx)s);
	}

	// The demo: one sound every kDemoGapSec, its row outlined, then the overlap runs. It waits while something is over the screen (a dialog, a
	// fade). After the last one it asks for the exit the way quitafter= does, however long the list is.
	void demoTick(App& app, Ui& ui) {
		if (!ui.onTop() || demoDone_) return;
		demoTime_ += ui.dt;
		if (demoNext_ >= (size_t)kSounds) {
			stressTick(app);
			return;
		}
		if (demoTime_ < kDemoLeadSec + kDemoGapSec * (double)demoNext_) return;
		const int s = (int)demoNext_++;
		demoRow_ = s;
		LOG("sfxdemo: %s", kNames[s]);
		play(s);
		if (demoNext_ == (size_t)kSounds) LOG("sfxdemo: every sound played");
	}

	// Each run of kStress with the live sounds. A run starts after a gap (the last one has finished), presses, and logs the most channels that were
	// busy just after a press, how many sounds were halted to make room and how many presses were not heard.
	void stressTick(App& app) {
		const double start = kDemoLeadSec + kDemoGapSec * (double)kSounds;
		if (run_ == 0 && press_ == 0 && runStart_ < 0) {
			runStart_ = start;
			halts_ = audio::sfxHalted();
		}
		if (run_ >= kStressRuns) {
			if (demoTime_ < runStart_) return;
			demoDone_ = true;
			LOG("sfxdemo: overlap runs done, most busy %d of %d channels, %u sound(s) halted, %d dropped", worstBusy_, audio::sfxChannels(), allHalted_,
			    allDropped_);
			if (app.opts.quitAfterMs < 0) app.opts.quitAfterMs = 0; // HOME, then Exit, on the next frame (App::devExitTick)
			return;
		}
		const Stress& r = kStress[run_];
		// Half steps: the even ones press `sound`, the odd ones `also`.
		if (demoTime_ < runStart_ + r.every * 0.5 * (double)press_) return;
		const bool second = press_ % 2 != 0;
		if (!second || r.also != audio::Sfx::Count) {
			const int which = (int)(second ? r.also : r.sound);
			demoRow_ = which;
			if (!audio::playChecked((audio::Sfx)which)) dropped_++;
			busy_ = std::max(busy_, audio::sfxChannelsBusy());
		}
		if (++press_ < 2 * r.presses) return;
		const unsigned halted = audio::sfxHalted() - halts_;
		LOG("sfxdemo: overlap, %s: %d press(es), most channels busy %d of %d, halted %u, dropped %d", r.name, r.presses, busy_, audio::sfxChannels(),
		    halted, dropped_);
		worstBusy_ = std::max(worstBusy_, busy_);
		allDropped_ += dropped_;
		allHalted_ += halted;
		halts_ += halted;
		press_ = busy_ = dropped_ = 0;
		runStart_ = demoTime_ + kDemoGapSec;
		run_++;
	}

	bool demo_;
	synth::Loudness loud_[kSounds];
	size_t demoNext_ = 0;
	double demoTime_ = 0;
	bool demoDone_ = false;
	int demoRow_ = -1;
	int run_ = 0, press_ = 0;
	int busy_ = 0, dropped_ = 0, worstBusy_ = 0, allDropped_ = 0;
	unsigned halts_ = 0, allHalted_ = 0;
	double runStart_ = -1;
};
} // namespace

std::unique_ptr<Screen> makeSfxTestScreen(bool demo) { return std::make_unique<SfxTestScreen>(demo); }
#endif
