// SPDX-License-Identifier: GPL-3.0-or-later
// Debug builds only (DEBUGTOOLS=1), M5 H15a: the sound-test screen (`./dev run --screen sfxtest`). One row per UI sound: A (or a click) plays it,
// left / right (or the arrows) picks a candidate and plays that. Each row shows the candidate's loudness, to compare a new sound with today's.
// With sfxdemo=1 (`./dev run --sfxdemo`) it plays every candidate of every sound by itself, once, and then leaves the app (unless quitafter= is
// given, which then decides when).
#ifdef OPENSHOP_DEBUGTOOLS
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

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

class SfxTestScreen : public Screen {
public:
	explicit SfxTestScreen(bool demo) : demo_(demo) {
		for (int s = 0; s < kSounds; s++) {
			const audio::Sfx sfx = (audio::Sfx)s;
			for (int c = 0; c < audio::sfxset::candidates(sfx); c++) {
				loud_[s].push_back(synth::loudness(synth::render(audio::sfxset::patch(sfx, c))));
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
			const int count = audio::sfxset::candidates(sfx);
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
			std::snprintf(which, sizeof which, "%d/%d%s", c + 1, count, c == 0 ? " today's" : "");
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
		LOG("sfxtest: play %s, candidate %d", kNames[s], pick_[s] + 1);
		audio::playCandidate((audio::Sfx)s, pick_[s]);
	}

	// The demo: one candidate every kDemoGapSec, its row outlined. It waits while something is over the screen (a dialog, a fade). One gap after the
	// last one (it has finished sounding) it asks for the exit the way quitafter= does, however long the list is.
	void demoTick(App& app, Ui& ui) {
		if (!ui.onTop() || demoDone_) return;
		demoTime_ += ui.dt;
		if (demoTime_ < kDemoLeadSec + kDemoGapSec * (double)demoNext_) return;
		if (demoNext_ >= demoList_.size()) {
			demoDone_ = true;
			if (app.opts.quitAfterMs < 0) app.opts.quitAfterMs = 0; // HOME, then Exit, on the next frame (App::devExitTick)
			return;
		}
		const auto [s, c] = demoList_[demoNext_++];
		pick_[s] = c;
		demoRow_ = s;
		LOG("sfxdemo: %s, candidate %d", kNames[s], c + 1);
		play(s);
		if (demoNext_ == demoList_.size()) LOG("sfxdemo: every sound played");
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
};
} // namespace

std::unique_ptr<Screen> makeSfxTestScreen(bool demo) { return std::make_unique<SfxTestScreen>(demo); }
#endif
