// SPDX-License-Identifier: GPL-3.0-or-later
// perf=1 per-phase frame timing (M3 Increment 18 Part 4): what the hooks record, what they ignore (other threads, disabled), how a slow frame is described and
// tallied. Header only (core/PerfPhase.h), so this links nothing.
#include <chrono>
#include <string>
#include <thread>

#include <cstdio>

#include "Check.h"
#include "core/PerfPhase.h"

using namespace perfphase;

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static void testDisabled() {
	enable(false);
	markMainThread();
	beginFrame();
	{
		Scope s(Draw);
		IoScope io("read", "sd:/apps/x/y.json");
		LockWait w("a");
		LogScope l;
		sleepMs(3);
		w.acquired();
	}
	noteText(5.0, "hello");
	const Frame& f = frame();
	CHECK(f.phaseMs[Draw] == 0 && f.ioCount == 0 && f.lockCount == 0 && f.logCount == 0 && f.textMade == 0);
	CHECK(takeTextSamples().empty());
	CHECK(!active());
}

static void testRecording() {
	enable(true);
	markMainThread();
	beginFrame();
	CHECK(active());
	{
		Scope s(Poll);
		sleepMs(12);
	}
	CHECK(frame().phaseMs[Poll] >= 10 && frame().phaseMs[Draw] == 0);
	{
		Scope s(Draw); // entered twice in a frame: the time adds up
		sleepMs(6);
	}
	{
		Scope s(Draw);
		sleepMs(6);
		s.end();
		sleepMs(20); // after end(): not counted
	}
	CHECK(frame().phaseMs[Draw] >= 10 && frame().phaseMs[Draw] < 30);

	// A file call: counted once even when it calls another file helper inside (writeFileAtomic -> commitFile).
	{
		IoScope outer("write", "sd:/apps/OpenShop/cache/catalog.json");
		sleepMs(8);
		{
			IoScope inner("commit", "sd:/apps/OpenShop/cache/catalog.json");
			sleepMs(8);
		}
	}
	CHECK(frame().ioCount == 1 && frame().ioMs >= 14);
	CHECK(std::string(frame().io[0].label) == "write cache/catalog.json"); // the last two path parts
	{
		IoScope again("stat", "plain");
		sleepMs(2);
	}
	CHECK(frame().ioCount == 2);
	CHECK(std::string(frame().io[1].label) == "stat plain" || std::string(frame().io[1].label).rfind("stat ", 0) == 0);

	{
		LockWait w("jobs results");
		sleepMs(9);
		w.acquired();
		w.acquired(); // a second call adds nothing
	}
	CHECK(frame().lockCount == 1 && frame().lockMs >= 8 && std::string(frame().lock[0].label) == "jobs results");

	{
		LogScope l;
		sleepMs(4);
	}
	CHECK(frame().logCount == 1 && frame().logMs >= 3);

	noteText(2.5, "OpenShop");
	noteText(1.5, "Another string that is longer than forty characters, by a good margin");
	CHECK(frame().textMade == 2 && frame().textMs > 3.9 && frame().textMs < 4.1);
	const std::string made = takeTextSamples();
	CHECK(made.find("2 text textures created") == 0 && made.find("\"OpenShop\"") != std::string::npos);
	CHECK(made.find("by a good margin") == std::string::npos); // cut at 40 characters
	CHECK(takeTextSamples().empty());                          // taking resets

	beginFrame();
	CHECK(frame().phaseMs[Poll] == 0 && frame().ioCount == 0 && frame().textMade == 0);
}

static void testOtherThreadsIgnored() {
	enable(true);
	markMainThread();
	beginFrame();
	std::thread t([] {
		CHECK(!active());
		Scope s(Present);
		IoScope io("read", "a/b");
		LockWait w("x");
		LogScope l;
		sleepMs(5);
		w.acquired();
		noteText(9.0, "worker");
	});
	t.join();
	const Frame& f = frame();
	CHECK(f.phaseMs[Present] == 0 && f.ioCount == 0 && f.lockCount == 0 && f.logCount == 0 && f.textMade == 0);
	enable(false);
}

static void testDescribe() {
	Frame f;
	CHECK(describe(f, 3.0) == "nothing over the limit");
	f.phaseMs[Draw] = 40.0;
	f.phaseMs[LogPump] = 700.5;
	f.phaseMs[Poll] = 1.0; // under the limit: not listed
	f.io[0] = {"read cache/x.json", 650.0};
	f.lock[0] = {"jobs results", 12.0};
	f.textMs = 30.0;
	f.textMade = 7;
	f.logMs = 5.0;
	f.logCount = 3;
	const std::string d = describe(f, 3.0, 6);
	CHECK(d.rfind("log pump (debug only) 700.5", 0) == 0);                                  // largest first
	CHECK(d.find("[file read cache/x.json 650.0]") != std::string::npos);
	CHECK(d.find("[lock jobs results 12.0]") != std::string::npos);
	CHECK(d.find("[text: 7 made 30.0]") != std::string::npos && d.find("[LOG(): 3 lines 5.0]") != std::string::npos);
	CHECK(d.find("poll") == std::string::npos);
	CHECK(describe(f, 3.0, 2).find(", ") != std::string::npos && describe(f, 3.0, 1).find(", ") == std::string::npos);

	// dominant(): the cause when it is most of the phase, else the phase.
	CHECK(dominant(f) == "file read cache/x.json");
	Frame g;
	g.phaseMs[Draw] = 60;
	g.textMs = 20;
	CHECK(dominant(g) == "draw");
	g.textMs = 45;
	CHECK(dominant(g) == "text creation");
	Frame h;
	h.phaseMs[Results] = 30;
	h.lock[0] = {"net worker results", 25};
	CHECK(dominant(h) == "lock net worker results");
	Frame k;
	k.phaseMs[UiBegin] = 10;
	CHECK(dominant(k) == "ui begin");
}

static void testTallyAndSums() {
	Tally t;
	CHECK(t.text() == "none" && t.total() == 0);
	t.add("draw");
	t.add("log pump (debug only)");
	t.add("log pump (debug only)");
	t.add("draw");
	t.add("log pump (debug only)");
	CHECK(t.total() == 5 && t.text() == "log pump (debug only) 3, draw 2");
	for (int i = 0; i < 40; i++) t.add("cause " + std::to_string(i)); // more names than slots: the rest is "other"
	CHECK(t.total() == 45 && t.text().find(", other ") != std::string::npos);

	Sums s;
	Frame a, b;
	a.phaseMs[Draw] = 10;
	b.phaseMs[Draw] = 30;
	b.phaseMs[Poll] = 0.01; // too small to list
	a.ioCount = 1;
	a.ioMs = 4;
	a.io[0] = {"x", 4};
	b.textMade = 3;
	b.textMs = 6;
	b.logCount = 2;
	b.logMs = 1.5;
	s.add(a);
	s.add(b);
	const std::string text = s.text();
	CHECK(s.frames() == 2);
	CHECK(text.find("draw 20.00/30.0") != std::string::npos); // average 20 over two frames, worst 30
	CHECK(text.find("poll") == std::string::npos);
	CHECK(text.find("text textures made 3 (6.0 ms total, worst frame 6.0 ms)") != std::string::npos);
	CHECK(text.find("file calls 1 (4.0 ms total, worst 4.0 ms)") != std::string::npos);
	CHECK(text.find("LOG() console writes 2 (1.5 ms total, worst frame 1.5 ms)") != std::string::npos);
}

static Frame worstFrame() {
	Frame f;
	for (int p = 0; p < kPhases; p++) f.phaseMs[p] = 99999.9;
	f.textMade = 99999; f.textMs = 99999.9;
	f.ioCount = 99999; f.ioMs = 99999.9;
	f.lockCount = 99999; f.lockMs = 99999.9;
	f.logCount = 99999; f.logMs = 99999.9;
	f.ringCount = 99999; f.ringMs = 99999.9;
	const char* longName = "a label that fills all of the fifty-five characters ok";
	for (int i = 0; i < Frame::kKeep; i++) {
		std::snprintf(f.io[i].label, sizeof f.io[i].label, "%s", longName); f.io[i].ms = 99999.9;
		std::snprintf(f.lock[i].label, sizeof f.lock[i].label, "%s", longName); f.lock[i].ms = 99999.9;
	}
	return f;
}

static void testLineLengths() {
	// every perf=1 debug log line plus its longest prefix ("[PerfPhase.cpp:1234] " is under 40) must fit in the 511 bytes debuglog::push keeps
	const size_t limit = 511 - 40;
	Sums s;
	Frame w = worstFrame();
	for (int i = 0; i < 120; i++) s.add(w, 1e6);
	Tally t;
	for (int i = 0; i < 400; i++) t.add("a rather long cause name number " + std::to_string(i));
	const std::string job = "Downloading / Unpacking / Committing (commit) (internal job) with a very long app name that goes on and on and on";
	CHECK(windowPhasesLine(s).size() <= limit);
	CHECK(windowCountersLine(s).size() <= limit);
	CHECK(windowSlowLine(t).size() <= limit);
	CHECK(blockPhasesLine(s).size() <= limit);
	CHECK(blockCountersLine(s).size() <= limit);
	CHECK(slowFrameLine("(no job running)", 99999.9, 99999.9, 99999.9, 99999.9, w, job).size() <= limit);
	CHECK(slowFrameLine("in a job window", 99999.9, 99999.9, 99999.9, 99999.9, w, job).size() <= limit);
	CHECK(clip(std::string(2000, 'x')).size() <= kMaxMessage);
	CHECK(kMaxMessage + 40 <= 511);
}

static void testUnaccountedAndPerfBlock() {
	Frame f;
	f.phaseMs[Draw] = 10;
	f.phaseMs[PerfBlock] = 7; // the previous frame's perf lines: not part of this frame's own time
	CHECK(f.accounted() == 10);
	Sums s;
	s.add(f, 25);
	CHECK(s.phasesText().find("unaccounted 15.00/15.0") != std::string::npos);
	CHECK(s.phasesText().find("perf lines (prev. frame) 7.00/7.0") != std::string::npos);
	// the carry: notePerfBlock on the main thread shows up in the next frame's PerfBlock phase
	enable(true);
	markMainThread();
	beginFrame();
	notePerfBlock(12.5);
	const double inSame = frame().phaseMs[PerfBlock];
	beginFrame();
	const double inNext = frame().phaseMs[PerfBlock];
	beginFrame();
	const double after = frame().phaseMs[PerfBlock];
	enable(false);
	CHECK(inSame == 0 && inNext == 12.5 && after == 0);
}

static void testRingScope() {
	enable(true);
	markMainThread();
	beginFrame();
	{ LogScope a(true); }
	{ LogScope b(true); }
	{ LogScope c; }
	const Frame f = frame();
	enable(false);
	CHECK(f.ringCount == 2 && f.logCount == 1);
}

static void testTextSampleDedupe() {
	enable(true);
	markMainThread();
	beginFrame();
	noteText(1.0, "hello");
	noteText(1.0, "hello");
	noteText(1.0, "world");
	enable(false);
	const std::string out = takeTextSamples();
	CHECK(out.find("3 text textures created") != std::string::npos);
	CHECK(out.find("hello") != std::string::npos && out.find("hello") == out.rfind("hello"));
	CHECK(out.find("world") != std::string::npos);
}

int main() {
	testDisabled();
	testRecording();
	testOtherThreadsIgnored();
	testDescribe();
	testTallyAndSums();
	testLineLengths();
	testUnaccountedAndPerfBlock();
	testRingScope();
	testTextSampleDedupe();
	return checkReport("perfphase_test");
}
