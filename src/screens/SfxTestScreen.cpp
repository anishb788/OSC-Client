// SPDX-License-Identifier: GPL-3.0-or-later
// Debug builds only (DEBUGTOOLS=1), M5 H15a: the sound-test screen (`./dev run --screen sfxtest`). One row per UI sound: A (or a click) plays it,
// left / right (or the arrows) picks a candidate and plays that. Each row shows the candidate's length, loudness and size, to compare a new sound
// with today's. The numbers (today's, new 1 .. 3) are those of the WAV files `make -f Makefile.pc sfx-candidates` writes.
// With sfxdemo=1 (`./dev run --sfxdemo`) it plays every candidate of every sound by itself, once, then repeats the short ones quickly to log how many
// mixer channels they hold at once (M5 H15b), and leaves the app (unless quitafter= is given, which then decides when).
#ifdef OPENSHOP_DEBUGTOOLS
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "App.h"
#include "audio/Audio.h"
#include "audio/SfxCandidates.h"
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

// The overlap runs: one sound again and again, `every` seconds apart; `also` (not Count) is played half way between.
struct Stress {
	const char* name;
	audio::Sfx sound, also;
	int presses;
	double every;
};
constexpr Stress kStress[] = {
    {"keys typed at 10/s", audio::Sfx::Key, audio::Sfx::Count, 20, 0.100},           // timing-ok: the test's typing speed
    {"Hover swept at 20/s", audio::Sfx::Hover, audio::Sfx::Count, 30, 0.050},        // timing-ok: the test's sweep speed
    {"keys 10/s with Hover between", audio::Sfx::Key, audio::Sfx::Hover, 20, 0.100}, // timing-ok: the same, the pointer moving over the keys
    {"Select pressed at 5/s", audio::Sfx::Select, audio::Sfx::Count, 15, 0.200},     // timing-ok: the longest sound, pressed fast
};
constexpr int kStressRuns = (int)(sizeof kStress / sizeof kStress[0]);

class SfxTestScreen : public Screen {
public:
	explicit SfxTestScreen(bool demo) : demo_(demo) {
		for (int s = 0; s < kSounds; s++) {
			const audio::Sfx sfx = (audio::Sfx)s;
			for (int c = 0; c < audio::sfxcand::count(sfx); c++) {
				loud_[s].push_back(synth::loudness(synth::render(audio::sfxcand::patch(sfx, c))));
				demoList_.push_back({s, c});
			}
		}
	}

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width();
		drawTopBar(ui, "Sound test", "dev only");
		if (demo_) demoTick(app, ui);

		const float m = theme::margin, rowH = 42, gap = 4, arrowW = 40;
		float y = theme::topBarH + 10;
		for (int s = 0; s < kSounds; s++, y += rowH + gap) {
			const audio::Sfx sfx = (audio::Sfx)s;
			const int count = audio::sfxcand::count(sfx);
			const Rect row{m, y, W - 2 * m, rowH};
			const Rect left{row.right() - 2 * arrowW - 10, y + 5, arrowW, rowH - 10}, right{row.right() - arrowW - 6, y + 5, arrowW, rowH - 10};
			const Id id = makeId("sfxrow", (uint32_t)s);
			ui.link(id, BTN_LEFT, 0); // left / right stay on the row: they pick the candidate
			ui.link(id, BTN_RIGHT, 0);
			ui.silenceNextActivation(); // the row plays its own sound, nothing else
			if (ui.item(id, row, {row.x, row.y, left.x - row.x - 4, row.h})) play(s);
			drawCard(ui, row, ui.hover(id), 10, id);
			if (s == demoRow_) ui.g.roundRectBorder(row, 10, 2.5f, theme::accent, theme::card);
			if (s == 0) ui.setDefaultFocus(id);

			int step = 0;
			if (ui.focused(id) && (ui.unhandledNav() & BTN_LEFT)) step = -1;
			if (ui.focused(id) && (ui.unhandledNav() & BTN_RIGHT)) step = 1;
			ui.pointerOnlyNext();
			ui.silenceNextActivation();
			if (pillButton(ui, makeId("sfxprev", (uint32_t)s), left, "<", {.radius = 10})) step = -1;
			ui.pointerOnlyNext();
			ui.silenceNextActivation();
			if (pillButton(ui, makeId("sfxnext", (uint32_t)s), right, ">", {.radius = 10})) step = 1;
			if (step) {
				pick_[s] = (pick_[s] + step + count) % count;
				play(s);
			}

			const int c = pick_[s];
			const synth::Loudness& l = loud_[s][(size_t)c];
			char which[32], numbers[96];
			if (c == 0) std::snprintf(which, sizeof which, "today's");
			else std::snprintf(which, sizeof which, "new %d of %d", c, count - 1);
			std::snprintf(numbers, sizeof numbers, "%.0f ms   RMS %.1f   peak %.1f dB   %zu KB", (double)l.seconds * 1000.0, (double)l.rmsDb, (double)l.peakDb,
			              (audio::candidateBytes(sfx, c) + 1023) / 1024);
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Body), kNames[s], {row.x + 14, y, 70, rowH}, theme::text);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), which, {row.x + 88, y, 84, rowH}, theme::textMuted);
			ui.t.drawIn(Font::Medium, textsize::pt(Role::Caption), numbers, {row.x + 176, y, left.x - row.x - 182, rowH}, theme::textMuted);
		}

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Hint), "A: play   Left / Right: candidate",
		            {W - m - 300, (float)ui.g.height() - theme::bottomBarH + 12, 300, 40}, theme::textMuted, Align::Right);
	}

private:
	void play(int s) {
		LOG("sfxtest: play %s, candidate %d", kNames[s], pick_[s]);
		audio::playCandidate((audio::Sfx)s, pick_[s]);
	}

	// The demo: one candidate every kDemoGapSec, its row outlined, then the overlap runs. It waits while something is over the screen (a dialog, a
	// fade). After the last one it asks for the exit the way quitafter= does, however long the list is.
	void demoTick(App& app, Ui& ui) {
		if (!ui.onTop() || demoDone_) return;
		demoTime_ += ui.dt;
		if (demoNext_ >= demoList_.size()) {
			stressTick(app);
			return;
		}
		if (demoTime_ < kDemoLeadSec + kDemoGapSec * (double)demoNext_) return;
		const auto [s, c] = demoList_[demoNext_++];
		pick_[s] = c;
		demoRow_ = s;
		LOG("sfxdemo: %s, candidate %d", kNames[s], c);
		play(s);
		if (demoNext_ == demoList_.size()) LOG("sfxdemo: every sound played");
	}

	// Each run of kStress once per candidate of its sound. A run starts after a gap (the last one has finished), presses, and logs the most channels
	// that were busy just after a press and how many presses found none free.
	void stressTick(App& app) {
		const double start = kDemoLeadSec + kDemoGapSec * (double)demoList_.size();
		if (run_ == 0 && press_ == 0 && runStart_ < 0) runStart_ = start;
		if (run_ >= kStressRuns) {
			if (demoTime_ < runStart_) return;
			demoDone_ = true;
			LOG("sfxdemo: overlap runs done, worst %d of %d channels, %d sound(s) dropped", worstBusy_, audio::sfxChannels(), allDropped_);
			if (app.opts.quitAfterMs < 0) app.opts.quitAfterMs = 0; // HOME, then Exit, on the next frame (App::devExitTick)
			return;
		}
		const Stress& r = kStress[run_];
		const int s = (int)r.sound, also = (int)r.also;
		// Half steps: the even ones press `sound`, the odd ones `also`.
		if (demoTime_ < runStart_ + r.every * 0.5 * (double)press_) return;
		const bool second = press_ % 2 != 0;
		if (!second || r.also != audio::Sfx::Count) {
			const int which = second ? also : s;
			const int c = std::min(candidate_, audio::sfxcand::count((audio::Sfx)which) - 1);
			demoRow_ = which;
			pick_[which] = c;
			if (!audio::playCandidate((audio::Sfx)which, c)) dropped_++;
			busy_ = std::max(busy_, audio::sfxChannelsBusy());
		}
		if (++press_ < 2 * r.presses) return;
		LOG("sfxdemo: overlap, %s, candidate %d: %d press(es), most channels busy %d of %d, dropped %d", r.name, candidate_,
		    r.presses, busy_, audio::sfxChannels(), dropped_);
		worstBusy_ = std::max(worstBusy_, busy_);
		allDropped_ += dropped_;
		press_ = busy_ = dropped_ = 0;
		runStart_ = demoTime_ + kDemoGapSec;
		if (++candidate_ >= audio::sfxcand::count(r.sound)) candidate_ = 0, run_++;
	}

	struct Entry { int sound, candidate; };
	bool demo_;
	std::vector<synth::Loudness> loud_[kSounds];
	int pick_[kSounds] = {};
	std::vector<Entry> demoList_;
	size_t demoNext_ = 0;
	double demoTime_ = 0;
	bool demoDone_ = false;
	int demoRow_ = -1;
	int run_ = 0, candidate_ = 0, press_ = 0;
	int busy_ = 0, dropped_ = 0, worstBusy_ = 0, allDropped_ = 0;
	double runStart_ = -1;
};
} // namespace

std::unique_ptr<Screen> makeSfxTestScreen(bool demo) { return std::make_unique<SfxTestScreen>(demo); }
#endif
