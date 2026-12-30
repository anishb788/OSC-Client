// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for the pure toast model (M3 Increment 9a): wording, duration, one at a time, the cap of 4 and the collapse, the pause
// under a dialog, no toast or sound for cancellations, one sound per shown toast. No SDL.
#include <string>
#include <vector>

#include "Check.h"
#include "ui/ToastFeed.h"
#include "ui/Toasts.h"

using namespace toasts;
using install::JobKind;

namespace {
constexpr float kStep = 1.0f / 60;
// Runs `sec` seconds in frames.
void run(Toasts& t, float sec, bool paused = false) {
	for (float x = 0; x < sec; x += kStep) t.update(kStep, paused);
}
// Runs until a toast shows (at most 5 s); returns the seconds it took.
float untilShown(Toasts& t) {
	float x = 0;
	while (!t.showing() && x < 5) { t.update(kStep, false); x += kStep; }
	return x;
}
bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

void testWording() {
	Toast a = resultToast(JobKind::Install, false, "Snes9x GX", "7.0", "sd", "snes9xgx", "snes9xgx");
	CHECK(a.title == "Snes9x GX installed" && a.detail == "sd:/apps/snes9xgx" && a.tone == Tone::Success && a.ok == 1 && a.failed == 0);
	Toast usb = resultToast(JobKind::Install, false, "Snes9x GX", "", "usb", "snes9xgx", "snes9xgx");
	CHECK(usb.detail == "usb:/apps/snes9xgx");
	// The folder is the one really installed (the archive's), not the slug; unknown (dev jobs) shows just the apps folder.
	CHECK(resultToast(JobKind::Install, false, "Snes9x GX", "", "sd", "snes9xgx", "Snes9xGX").detail == "sd:/apps/Snes9xGX");
	CHECK(resultToast(JobKind::Install, false, "X", "", "", "x").detail == "sd:/apps"); // dev jobs: no device, no folder
	CHECK(resultToast(JobKind::Install, false, "X", "", "usb", "x").detail == "usb:/apps");
	Toast u = resultToast(JobKind::Update, false, "CavEX", "0.3.0", "sd", "cavex");
	CHECK(u.title == "CavEX updated" && u.detail == "v0.3.0");
	CHECK(resultToast(JobKind::Update, false, "CavEX", "v0.3.0", "sd", "cavex").detail == "v0.3.0");
	CHECK(resultToast(JobKind::Update, false, "CavEX", "", "sd", "cavex").detail.empty());
	Toast d = resultToast(JobKind::Delete, false, "WiiMC", "", "sd", "wiimc");
	CHECK(d.title == "WiiMC deleted" && d.detail.empty() && d.tone == Tone::Success);
	Toast f = resultToast(JobKind::Install, true, "Flapwii Bird", "", "sd", "flapwiibird");
	CHECK(f.title == "Flapwii Bird couldn't be installed" && f.detail == "see Downloads" && f.tone == Tone::Failure && f.failed == 1 && f.ok == 0);
	CHECK(resultToast(JobKind::Update, true, "A", "", "sd", "a").title == "A couldn't be updated");
	CHECK(resultToast(JobKind::Delete, true, "A", "", "sd", "a").title == "A couldn't be deleted");
	// A Delete that left the app folder behind (saved files kept) says where (Increment 12); one that removed everything says nothing more.
	CHECK(resultToast(JobKind::Delete, false, "WiiMC", "", "usb", "wiimc", "WiiMC").detail == "Kept your files in usb:/apps/WiiMC");
	CHECK(resultToast(JobKind::Delete, false, "WiiMC", "", "sd", "wiimc", "").detail.empty());
	CHECK(resultToast(JobKind::Delete, true, "WiiMC", "", "sd", "wiimc", "WiiMC").detail == "see Downloads");
	CHECK(resultToast(JobKind::Sleep, false, "Dev sleep job 1", "", "", "devjob1").title == "Dev sleep job 1 installed");
	CHECK(resultToast(JobKind::Install, false, "", "", "sd", "slug_only").title == "slug_only installed"); // no name: the slug
	CHECK(resultToast(JobKind::Install, true, "", "", "sd", "slug_only").title == "slug_only couldn't be installed");
	CHECK(resultToast(JobKind::Install, false, "", "", "sd", "").title == "App installed"); // neither: still a sentence
	Toast n = noticeToast("No USB drive found", "Showing apps on the SD card");
	CHECK(n.tone == Tone::Info && n.verb == Verb::Notice && n.title == "No USB drive found" && n.detail == "Showing apps on the SD card");
	// Wording rules: no security words, no HTTPS (Increment 17's grep, run here on the generated texts).
	for (const Toast* t : {&a, &u, &d, &f, &n}) {
		const std::string all = t->title + " " + t->detail;
		for (const char* bad : {"secure", "security", "verif", "tamper", "safe", "https", "encrypt"}) CHECK(!has(all, bad));
	}
}

void testSummaries() {
	std::deque<Toast> r;
	for (int i = 0; i < 3; i++) r.push_back(resultToast(JobKind::Install, false, "A", "", "sd", "a"));
	Toast s = summarize(r);
	CHECK(s.title == "3 apps installed" && s.detail == "see Downloads" && s.tone == Tone::Success && s.ok == 3);
	r.push_back(resultToast(JobKind::Update, false, "B", "1", "sd", "b"));
	CHECK(summarize(r).title == "4 apps finished");
	std::deque<Toast> f;
	for (int i = 0; i < 2; i++) f.push_back(resultToast(JobKind::Install, true, "A", "", "sd", "a"));
	Toast sf = summarize(f);
	CHECK(sf.title == "2 apps couldn't be installed" && sf.tone == Tone::Failure && sf.failed == 2);
	f.push_back(resultToast(JobKind::Delete, true, "A", "", "sd", "a"));
	CHECK(summarize(f).title == "3 apps didn't finish");
	std::deque<Toast> m;
	m.push_back(resultToast(JobKind::Install, false, "A", "", "sd", "a"));
	m.push_back(resultToast(JobKind::Install, false, "A", "", "sd", "a"));
	m.push_back(resultToast(JobKind::Install, true, "A", "", "sd", "a"));
	Toast sm = summarize(m);
	CHECK(sm.title == "2 finished, 1 failed" && sm.tone == Tone::Failure && sm.ok == 2 && sm.failed == 1);
	// A summary merged into a bigger summary adds up.
	std::deque<Toast> two{s, resultToast(JobKind::Install, false, "Z", "", "sd", "z")};
	CHECK(summarize(two).title == "4 apps installed");
	// A MIXED summary collapsed again stays mixed (it is not a Notice, so it merges), for the ok and the failure verbs.
	CHECK(s.verb == Verb::Installed && summarize(r).verb == Verb::Mixed && sf.verb == Verb::Installed && sm.verb == Verb::Mixed);
	const Toast mixedOk = summarize(r); // "4 apps finished"
	std::deque<Toast> again{mixedOk, resultToast(JobKind::Install, false, "Z", "", "sd", "z"), resultToast(JobKind::Install, false, "Y", "", "sd", "y")};
	Toast a2 = summarize(again);
	CHECK(a2.title == "6 apps finished" && a2.verb == Verb::Mixed && a2.ok == 6);
	std::deque<Toast> mixedFailIn = f; // "3 apps didn't finish"
	const Toast mixedFail = summarize(mixedFailIn);
	CHECK(mixedFail.verb == Verb::Mixed && mixedFail.failed == 3);
	std::deque<Toast> again2{mixedFail, resultToast(JobKind::Install, true, "Z", "", "sd", "z")};
	Toast f2 = summarize(again2);
	CHECK(f2.title == "4 apps didn't finish" && f2.verb == Verb::Mixed && f2.failed == 4);
	// Even a mixed summary of ONE verb's failures plus a same-verb result is not "couldn't be installed" any more.
	std::deque<Toast> okFail{sm, resultToast(JobKind::Install, false, "Z", "", "sd", "z")};
	Toast of = summarize(okFail);
	CHECK(of.title == "3 finished, 1 failed" && of.verb == Verb::Mixed);
	// ... and in the queue a mixed summary is merged like any result (never taken for a notice): 4 pending + the 5th collapses all.
	Toasts q;
	q.push(sm);
	for (install::JobId i = 1; i <= 4; i++) q.addResult(i, JobKind::Install, false, "A", "", "sd", "a");
	CHECK(q.pending() == 1);
	untilShown(q);
	CHECK(q.current().title == "6 finished, 1 failed" && q.current().verb == Verb::Mixed);
}

void testTimingAndOrder() {
	Toasts t;
	CHECK(t.idle() && !t.showing() && t.presence() == 0 && t.takeSound() == Sound::None);
	CHECK(t.addResult(1, JobKind::Install, false, "A", "", "sd", "a"));
	CHECK(t.pending() == 1 && !t.showing()); // waits for a burst first
	float wait = untilShown(t);
	CHECK(wait >= kSettleSec - 0.05f && wait <= kSettleSec + 0.05f);
	CHECK(t.showing() && t.current().title == "A installed" && t.pending() == 0);
	CHECK(t.takeSound() == Sound::Select && t.takeSound() == Sound::None); // one event per shown toast
	CHECK(t.presence() < 0.2f);
	run(t, kInSec + 0.05f);
	CHECK(t.presence() == 1.0f);
	run(t, kShowSec - kInSec - kOutSec - 0.3f);
	CHECK(t.showing() && t.presence() == 1.0f);
	run(t, 0.25f); // now sliding out
	CHECK(t.showing() && t.presence() < 1.0f);
	run(t, 0.3f);
	CHECK(!t.showing() && t.idle() && t.shownCount() == 1);
	// "about 4 s": from the first frame shown to gone
	Toasts t2;
	t2.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	untilShown(t2);
	float on = 0;
	while (t2.showing() && on < 10) { t2.update(kStep, false); on += kStep; }
	CHECK(on >= kShowSec - 0.05f && on <= kShowSec + 0.1f);

	// One at a time: two results queued apart show one after the other, the second after the first has left.
	Toasts t3;
	t3.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	t3.addResult(2, JobKind::Update, false, "B", "2", "sd", "b");
	CHECK(t3.pending() == 2);
	untilShown(t3);
	CHECK(t3.showing() && t3.current().title == "A installed" && t3.pending() == 1);
	run(t3, kShowSec - 0.5f);
	CHECK(t3.current().title == "A installed"); // still the first
	run(t3, 1.0f);
	CHECK(t3.showing() && t3.current().title == "B updated" && t3.pending() == 0 && t3.shownCount() == 2);
	CHECK(t3.takeSound() == Sound::Select); // owed once for the first one's start was never taken: only the latest is kept
	// Failure sounds Error, a notice none.
	Toasts t4;
	t4.addResult(1, JobKind::Install, true, "A", "", "sd", "a");
	untilShown(t4);
	CHECK(t4.takeSound() == Sound::Error);
	Toasts t5;
	t5.push(noticeToast("No USB drive found", "Showing apps on the SD card"));
	untilShown(t5);
	CHECK(t5.showing() && t5.takeSound() == Sound::None);
}

void testCapAndCollapse() {
	// Four results waiting are kept as four.
	Toasts t;
	for (install::JobId i = 1; i <= 4; i++) t.addResult(i, JobKind::Install, false, "App" + std::to_string(i), "", "sd", "a");
	CHECK(t.pending() == 4);
	// The fifth collapses all five into ONE summary (cap 4 pending).
	t.addResult(5, JobKind::Install, false, "App5", "", "sd", "a");
	CHECK(t.pending() == 1);
	untilShown(t);
	CHECK(t.current().title == "5 apps installed" && t.current().detail == "see Downloads");
	CHECK(t.takeSound() == Sound::Select); // one sound for the whole burst
	run(t, 10);
	CHECK(t.idle() && t.shownCount() == 1);
	// Five quick results (devjobs=5) while one is already showing: the four after it wait; the next collapses them.
	Toasts u;
	u.addResult(1, JobKind::Install, false, "First", "", "sd", "f");
	untilShown(u);
	for (install::JobId i = 2; i <= 6; i++) u.addResult(i, JobKind::Install, false, "X", "", "sd", "x");
	CHECK(u.current().title == "First installed" && u.pending() == 1); // the showing toast is never swallowed
	run(u, kShowSec + 0.2f);
	CHECK(u.current().title == "5 apps installed");
	// Mixed pending: the fifth waiting toast (a notice and four results) collapses the results only; the notice stays its own toast.
	Toasts m;
	m.push(noticeToast("N", "d"));
	for (install::JobId i = 1; i <= 4; i++) m.addResult(i, JobKind::Install, i == 2, "A", "", "sd", "a");
	CHECK(m.pending() == 2); // the notice and one summary
	untilShown(m);
	CHECK(m.current().verb == Verb::Notice);
	run(m, kShowSec + 0.2f);
	CHECK(m.current().title == "3 finished, 1 failed" && m.current().tone == Tone::Failure);
	// A summary collapses again with later results: never more than 4 waiting, nothing is lost from the count.
	Toasts r;
	for (install::JobId i = 1; i <= 12; i++) r.addResult(i, JobKind::Install, false, "A", "", "sd", "a");
	CHECK(r.pending() <= kMaxPending);
	untilShown(r);
	CHECK(r.current().ok + (int)r.pending() >= 1 && has(r.current().title, "apps installed"));
}

void testPause() {
	Toasts t;
	t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	run(t, 3.0f, true); // a dialog is open: nothing starts
	CHECK(!t.showing() && t.pending() == 1 && t.takeSound() == Sound::None);
	run(t, 0.1f, false);
	CHECK(!t.showing()); // the settle time counts only the unpaused frames
	untilShown(t);
	CHECK(t.showing());
	run(t, 1.0f); // fully in
	const float at = t.shownSec();
	CHECK(t.presence() == 1.0f);
	run(t, 10.0f, true); // a dialog opens over a showing toast: its clock stops, it stays exactly as it was
	CHECK(t.showing() && t.shownSec() == at && t.presence() == 1.0f && t.current().title == "A installed");
	run(t, kShowSec, false);
	CHECK(!t.showing());
	// A job finishing under a dialog shows its toast only after the dialog closes.
	Toasts d;
	for (int i = 0; i < 100; i++) d.update(kStep, true);
	d.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	for (int i = 0; i < 600; i++) d.update(kStep, true);
	CHECK(!d.showing());
	untilShown(d);
	CHECK(d.showing());
}

void testSoundAcrossGap() {
	// Exactly one sound per toast, however many frames and gaps pass, even when nobody takes it until later.
	Toasts t;
	t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	t.addResult(2, JobKind::Install, true, "B", "", "sd", "b");
	int select = 0, error = 0;
	auto tally = [&] {
		switch (t.takeSound()) {
		case Sound::Select: select++; break;
		case Sound::Error: error++; break;
		case Sound::None: break;
		}
	};
	for (float x = 0; x < 15; x += kStep) { t.update(kStep, false); tally(); }
	CHECK(t.idle() && t.shownCount() == 2 && select == 1 && error == 1);
	// With the toast ending and the next starting inside the same Gap boundary, each start still owes exactly one.
	Toasts u;
	u.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	untilShown(u);
	CHECK(u.takeSound() == Sound::Select);
	u.push(noticeToast("N", "d"));
	run(u, kShowSec + kGapSec + 0.05f);
	CHECK(u.showing() && u.current().verb == Verb::Notice && u.takeSound() == Sound::None);
}

// Like the App's frames with the exit question open: paused, and the dialog pauses the music.
void underDialog(Toasts& t, float sec) {
	for (float x = 0; x < sec; x += kStep) { t.update(kStep, true, true); CHECK(t.takeSound() == Sound::None); }
}
// Runs `sec` seconds after a close and records each sound with the time it came out.
struct Heard { Sound s; float at; };
std::vector<Heard> listen(Toasts& t, float sec) {
	std::vector<Heard> out;
	for (float x = kStep; x < sec; x += kStep) {
		t.update(kStep, false);
		if (const Sound s = t.takeSound(); s != Sound::None) out.push_back({s, x});
	}
	return out;
}

// M5 H12: sounds after a music-pausing dialog.
void testSoundAfterDialog() {
	const float wait = kSoundAfterDialogSec;
	CHECK(wait > 0 && wait <= 0.30f);
	{ // a toast that arrived during the dialog: one sound, after the closing sound
		Toasts t;
		underDialog(t, 0.5f);
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		underDialog(t, 2.0f);
		CHECK(!t.showing());
		const std::vector<Heard> h = listen(t, 12);
		CHECK(h.size() == 1 && h[0].s == Sound::Select && h[0].at >= wait - 0.001f && h[0].at <= wait + 0.05f);
	}
	{ // a toast that would start sooner than the close sound ends (the one before it was nearly gone): shown at once, heard later
		Toasts t;
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		untilShown(t);
		CHECK(t.takeSound() == Sound::Select);
		run(t, kShowSec - 0.02f);
		underDialog(t, 0.2f);
		t.addResult(2, JobKind::Install, true, "B", "", "sd", "b");
		underDialog(t, 1.0f);
		float shownAt = -1, soundAt = -1;
		for (float x = kStep; x < 2; x += kStep) {
			t.update(kStep, false);
			if (shownAt < 0 && t.showing() && t.current().title == "B couldn't be installed") shownAt = x;
			if (const Sound s = t.takeSound(); s != Sound::None) { CHECK(s == Sound::Error && soundAt < 0); soundAt = x; }
		}
		CHECK(shownAt > 0 && shownAt < wait - 0.05f); // the card is not held back
		CHECK(soundAt >= wait - 0.001f && soundAt <= wait + 0.05f);
		CHECK(t.currentWasHeld() && t.sinceDialogSec() >= wait);
	}
	{ // two during the dialog: two cards, one sound
		Toasts t;
		underDialog(t, 0.1f);
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		underDialog(t, 0.5f);
		t.addResult(2, JobKind::Update, false, "B", "2", "sd", "b");
		underDialog(t, 0.5f);
		const std::vector<Heard> h = listen(t, 15);
		CHECK(h.size() == 1 && h[0].s == Sound::Select && t.shownCount() == 2 && t.idle());
	}
	{ // a failure among them makes the one sound Error; a notice before them does not use it up
		Toasts t;
		underDialog(t, 0.1f);
		t.push(noticeToast("N", "d"));
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		t.addResult(2, JobKind::Install, true, "B", "", "sd", "b");
		underDialog(t, 0.5f);
		const std::vector<Heard> h = listen(t, 20);
		CHECK(h.size() == 1 && h[0].s == Sound::Error && t.shownCount() == 3);
	}
	{ // a second dialog before anything showed: still one sound, after the second one closes; a later toast sounds as usual
		Toasts t;
		underDialog(t, 0.1f);
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		underDialog(t, 0.1f);
		CHECK(listen(t, 0.1f).empty());
		underDialog(t, 0.1f);
		t.addResult(2, JobKind::Install, false, "B", "", "sd", "b");
		underDialog(t, 0.1f);
		CHECK(listen(t, 15).size() == 1);
		t.addResult(3, JobKind::Install, false, "C", "", "sd", "c");
		CHECK(listen(t, 6).size() == 1 && !t.currentWasHeld());
	}
	{ // queued BEFORE the dialog opened (A showing, B and C waiting): each keeps its own sound
		Toasts t;
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		t.addResult(2, JobKind::Install, false, "B", "", "sd", "b");
		t.addResult(3, JobKind::Install, true, "C", "", "sd", "c");
		untilShown(t);
		CHECK(t.takeSound() == Sound::Select && t.pending() == 2);
		underDialog(t, 1.0f);
		const std::vector<Heard> h = listen(t, 20);
		CHECK(h.size() == 2 && h[0].s == Sound::Select && h[1].s == Sound::Error);
		CHECK(!t.currentWasHeld());
	}
	{ // one that arrived under the dialog speaks only for its own wait: a result after the close, queued behind it, sounds too
		Toasts t;
		underDialog(t, 0.1f);
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		underDialog(t, 0.1f);
		t.update(kStep, false);
		CHECK(!t.showing());
		t.addResult(2, JobKind::Install, false, "B", "", "sd", "b");
		CHECK(listen(t, 15).size() == 2);
	}
	{ // the time since the close keeps counting (it is what the log prints)
		Toasts t;
		underDialog(t, 0.1f);
		run(t, 5.0f);
		CHECK(t.sinceDialogSec() > 4.9f && t.sinceDialogSec() < 5.1f);
	}
	{ // a dialog that does not pause the music (a job question): as before, one sound per toast, with no wait added
		Toasts t;
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		t.addResult(2, JobKind::Install, false, "B", "", "sd", "b");
		run(t, 1.0f, true);
		CHECK(listen(t, 15).size() == 2);
	}
	{ // no dialog at all: the sound is there on the very frame the toast starts
		Toasts t;
		t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
		untilShown(t);
		CHECK(t.takeSound() == Sound::Select);
	}
}

void testPresenceEdges() {
	Toasts t;
	t.addResult(1, JobKind::Install, false, "A", "", "sd", "a");
	untilShown(t);
	CHECK(t.showing() && t.presence() < 0.1f); // just started: ~0, never negative
	run(t, kInSec + 0.02f);
	CHECK(t.presence() == 1.0f);
	run(t, 1.0f);
	CHECK(t.presence() == 1.0f); // mid
	run(t, kShowSec - 1.0f - kInSec - 0.04f - 0.02f);
	CHECK(t.showing() && t.presence() >= 0.0f && t.presence() < 0.2f); // the very end of the slide out
	run(t, 0.1f);
	CHECK(!t.showing() && t.presence() == 0.0f); // gone: 0
	Toasts idle;
	CHECK(idle.presence() == 0.0f);
}

void testDedupe() {
	Toasts t;
	CHECK(t.addResult(7, JobKind::Install, false, "A", "", "sd", "a"));
	CHECK(!t.addResult(7, JobKind::Install, false, "A", "", "sd", "a")); // the same job seen again in the next snapshot
	CHECK(t.pending() == 1);
	run(t, 10);
	CHECK(!t.addResult(7, JobKind::Install, false, "A", "", "sd", "a")); // even after its toast has gone
	CHECK(t.addResult(8, JobKind::Install, true, "A", "", "sd", "a")); // a Try again is a new job, so a new toast
	// Cancellations: Jobs never put them in the history, so App never calls addResult for them. Nothing queued, no sound.
	Toasts c;
	run(c, 5);
	CHECK(c.idle() && c.shownCount() == 0 && c.takeSound() == Sound::None);
	// clear() empties the queue and the screen.
	t.clear();
	CHECK(t.idle() && !t.showing());
	// Notices are not merged and not held to the cap of 4, only to a safety cap.
	Toasts n;
	for (int i = 0; i < 12; i++) n.push(noticeToast("N", "d"));
	CHECK(n.pending() == 2 * kMaxPending);
	// Even with four results waiting, a notice is kept.
	Toasts k;
	for (install::JobId i = 1; i <= 4; i++) k.addResult(i, JobKind::Install, false, "A", "", "sd", "a");
	k.push(noticeToast("N", "d"));
	CHECK(k.pending() == 5);
	// A burst: results trickling in every 0.2 s keep the settle wait going, so five of them become ONE toast (devjobs=5).
	Toasts b;
	for (install::JobId i = 1; i <= 5; i++) { b.addResult(i, JobKind::Install, false, "A", "", "sd", "a"); run(b, 0.2f); }
	CHECK(!b.showing());
	untilShown(b);
	CHECK(b.current().title == "5 apps installed" && b.pending() == 0);
	// ... but a slow stream does not postpone the first toast for ever.
	Toasts sl;
	float waitSec = 0;
	for (install::JobId i = 1; i <= 40 && !sl.showing(); i++) { sl.addResult(i, JobKind::Install, false, "A", "", "sd", "a"); run(sl, 0.2f); waitSec += 0.2f; }
	CHECK(sl.showing() && waitSec <= kSettleMaxSec + 0.3f);
}
// Increment 19: an install that replaced another app names the replacement in its toast (fed from the job's result), and says nothing extra otherwise.
void testReplacedToast() {
	Toast r = resultToast(JobKind::Install, false, "WiiMC-SS", "", "sd", "wiimc-ss", "wiimc", "Replaced WiiMC");
	CHECK(r.title == "WiiMC-SS installed" && r.detail == "Replaced WiiMC" && r.tone == Tone::Success && r.ok == 1);
	CHECK(resultToast(JobKind::Update, false, "WiiMC-SS", "2.0", "sd", "wiimc-ss", "wiimc", "Replaced WiiMC").detail == "Replaced WiiMC");
	CHECK(resultToast(JobKind::Install, false, "X", "", "sd", "x", "x", "").detail == "sd:/apps/x"); // nothing replaced: unchanged
	CHECK(resultToast(JobKind::Install, true, "WiiMC-SS", "", "sd", "wiimc-ss", "wiimc", "Replaced WiiMC").detail == "see Downloads"); // a failure replaced nothing
	for (const char* bad : {"secure", "verif", "tamper", "safe", "https", "encrypt"}) CHECK(!has(r.title + " " + r.detail, bad));
	install::JobSnapshot snap;
	install::JobView v;
	v.id = 9;
	v.slug = "wiimc-ss";
	v.name = "WiiMC-SS";
	v.state = install::JobState::Done;
	v.kind = JobKind::Install;
	v.device = "sd";
	v.dir = "wiimc";
	v.replaced = {{"wiimc", "WiiMC"}};
	snap.history = {v};
	Toasts t;
	CHECK(feedJobResults(t, snap, false, "sd").size() == 1);
	untilShown(t);
	CHECK(t.showing() && t.current().title == "WiiMC-SS installed" && t.current().detail == "Replaced WiiMC");
}
// Increment 13 review M3 / L6: results that arrive while the Downloads screen is on top are marked announced (no toast, no sound); the others become toasts once.
void testDownloadsSuppression() {
	install::JobSnapshot snap;
	auto done = [](install::JobId id, const char* slug, install::JobState st) {
		install::JobView v;
		v.id = id;
		v.slug = slug;
		v.name = slug;
		v.state = st;
		v.kind = JobKind::Install;
		v.device = "sd";
		return v;
	};
	snap.history = {done(3, "c", install::JobState::Failed), done(2, "b", install::JobState::Done), done(1, "a", install::JobState::Cancelled)};
	install::JobView internal = done(4, "s", install::JobState::Done);
	internal.internal = true;
	snap.history.insert(snap.history.begin(), internal);
	{ // normal: the two user results, oldest first; the cancelled and the internal one are not announced
		Toasts t;
		const std::vector<install::JobId> shown = feedJobResults(t, snap, false, "sd");
		CHECK(shown.size() == 2 && shown[0] == 2 && shown[1] == 3);
		CHECK(feedJobResults(t, snap, false, "sd").empty()); // once
		untilShown(t);
		CHECK(t.showing() && t.takeSound() != Sound::None);
	}
	{ // on Downloads: nothing shows, no sound, and the same results are not announced later either
		Toasts t;
		CHECK(feedJobResults(t, snap, true, "sd").empty());
		CHECK(t.idle() && t.pending() == 0 && t.takeSound() == Sound::None);
		run(t, 3.0f);
		CHECK(!t.showing() && t.takeSound() == Sound::None);
		CHECK(feedJobResults(t, snap, false, "sd").empty()); // left Downloads: still nothing for them
		CHECK(t.idle());
		// a result that arrives after leaving Downloads is announced normally
		snap.history.insert(snap.history.begin(), done(5, "e", install::JobState::Done));
		const std::vector<install::JobId> later = feedJobResults(t, snap, false, "sd");
		CHECK(later.size() == 1 && later[0] == 5);
		CHECK(!t.markSeen(5) && t.markSeen(6) && !t.markSeen(6));
	}
}
} // namespace

int main() {
	testDownloadsSuppression();
	testReplacedToast();
	testWording();
	testSummaries();
	testTimingAndOrder();
	testCapAndCollapse();
	testPause();
	testSoundAcrossGap();
	testSoundAfterDialog();
	testPresenceEdges();
	testDedupe();
	return checkReport("toasts_test");
}
