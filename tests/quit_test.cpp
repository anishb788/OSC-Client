// SPDX-License-Identifier: GPL-3.0-or-later
// M3 Increment 16: the pending-quit state machine (core/QuitFlow.h, pure) and the dev exit options (core/DevOptions).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string>

#include "Check.h"
#include "core/DevOptions.h"
#include "core/QuitFlow.h"
#include "core/ExitTest.h"
#include "core/AudioInfo.h"
#include "core/ThreadPriority.h"

using namespace quitflow;

static const Source kAllSources[] = {Source::Home, Source::WindowClose, Source::Reset, Source::Power};

// The routing table: where a request came from x whether a user job is in line x whether an exit is already pending x whether the question is open.
static void testRoute() {
	// HOME: the menu with nothing to stop, the stop question with a job; ignored while an exit is pending.
	CHECK(route(Source::Home, false, false, false).route == Route::ExitMenu);
	CHECK(route(Source::Home, true, false, false).route == Route::StopQuestion);
	CHECK(route(Source::Home, true, true, false).route == Route::Ignore);
	CHECK(route(Source::Home, false, true, false).route == Route::Ignore);
	// Window close: at once with nothing to stop (as before Increment 16), the question with a job, never twice, ignored while pending.
	{
		const Decision d = route(Source::WindowClose, false, false, false);
		CHECK(d.route == Route::BeginQuit && d.kind == Kind::Quit);
	}
	CHECK(route(Source::WindowClose, true, false, false).route == Route::StopQuestion);
	CHECK(route(Source::WindowClose, true, false, true).route == Route::Ignore);
	CHECK(route(Source::WindowClose, false, false, true).route == Route::Ignore);
	CHECK(route(Source::WindowClose, true, true, false).route == Route::Ignore);
	// Reset and Power: no question, whatever the state (they may raise the kind of a pending exit).
	for (bool jobs : {false, true})
		for (bool pending : {false, true})
			for (bool open : {false, true}) {
				const Decision r = route(Source::Reset, jobs, pending, open);
				CHECK(r.route == Route::BeginQuit && r.kind == Kind::Reset);
				const Decision p = route(Source::Power, jobs, pending, open);
				CHECK(p.route == Route::BeginQuit && p.kind == Kind::PowerOff);
			}
	// Nothing ever answers with a question while pending.
	for (Source s : kAllSources)
		for (bool jobs : {false, true}) {
			const Route r = route(s, jobs, true, false).route;
			CHECK(r != Route::StopQuestion && r != Route::ExitMenu);
		}
}

static void testStates() {
	QuitFlow q;
	CHECK(!q.pending() && !q.finished() && !q.detached());
	{
		const Status s = q.poll(Stop::Stopped, false, 1000); // not begun: nothing happens
		CHECK(!s.pending && !s.showDialog && !s.finished);
	}
	CHECK(q.begin(Kind::Quit, 1000));
	CHECK(q.pending() && q.kind() == Kind::Quit);
	CHECK(!q.begin(Kind::Quit, 1010)); // a second request does not restart the wait
	CHECK(q.waitedMs(1100) == 100);
	// The dialog only shows when the wait lasts.
	{
		const Status s = q.poll(Stop::Waiting, false, 1000 + kDialogDelayMs - 1);
		CHECK(s.pending && !s.showDialog && !s.finished);
	}
	{
		const Status s = q.poll(Stop::Waiting, false, 1000 + kDialogDelayMs);
		CHECK(s.pending && s.showDialog && !s.committing && !s.finished);
	}
	{
		const Status s = q.poll(Stop::Waiting, true, 2000); // a commit is being finished
		CHECK(s.showDialog && s.committing && !s.finished);
	}
	{
		const Status s = q.poll(Stop::Stopped, false, 2500);
		CHECK(s.finished && !s.detached && !s.showDialog);
		CHECK(q.finished() && !q.detached());
	}
	{
		const Status s = q.poll(Stop::Waiting, false, 2600); // once finished it stays finished
		CHECK(s.finished && !s.showDialog);
	}
}

static void testQuickExitShowsNothing() {
	// A quit with no job: the worker is joined within a frame or two, so the dialog never opens.
	QuitFlow q;
	CHECK(q.begin(Kind::Quit, 5000));
	CHECK(!q.poll(Stop::Waiting, false, 5016).showDialog);
	const Status s = q.poll(Stop::Stopped, false, 5033);
	CHECK(s.finished && !s.showDialog && !s.detached);
}

static void testDetached() {
	QuitFlow q;
	CHECK(q.begin(Kind::Quit, 0));
	const Status s = q.poll(Stop::Detached, true, 30500);
	CHECK(s.finished && s.detached && q.detached());
	CHECK(q.poll(Stop::Stopped, false, 30600).detached); // the answer does not flip back
}

static void testKinds() {
	{
		QuitFlow q;
		CHECK(q.begin(Kind::Quit, 0));
		CHECK(!q.begin(Kind::Reset, 10) && q.kind() == Kind::Reset);     // raised
		CHECK(!q.begin(Kind::PowerOff, 20) && q.kind() == Kind::PowerOff);
		CHECK(!q.begin(Kind::Reset, 30) && q.kind() == Kind::PowerOff);  // never lowered
		CHECK(!q.begin(Kind::Quit, 40) && q.kind() == Kind::PowerOff);
		CHECK(q.waitedMs(100) == 100); // the first request's clock keeps running
	}
	{
		QuitFlow q;
		CHECK(q.begin(Kind::PowerOff, 0) && q.kind() == Kind::PowerOff);
		CHECK(!q.begin(Kind::Quit, 5) && q.kind() == Kind::PowerOff);
	}
	CHECK(Kind::Quit < Kind::Reset && Kind::Reset < Kind::PowerOff);
}

static void testClockWrap() {
	// SDL_GetTicks wraps at 2^32 (49 days): the differences stay right.
	QuitFlow q;
	const uint32_t t0 = 0xFFFFFF00u;
	CHECK(q.begin(Kind::Quit, t0));
	CHECK(!q.poll(Stop::Waiting, false, t0 + 100).showDialog);
	CHECK(q.poll(Stop::Waiting, false, t0 + 400).showDialog); // wrapped past zero
	CHECK(q.waitedMs(t0 + 400) == 400);
}

static void testTriggerHolds() {
	JobFacts none;
	JobFacts job;
	job.running = true;
	JobFacts dl = job;
	dl.downloading = true;
	JobFacts ex = job;
	ex.extracting = true;
	JobFacts cm = job;
	cm.committing = true;
	JobFacts qu = job;
	qu.question = true;
	JobFacts de = job;
	de.deleting = true;
	CHECK(triggerHolds("", none) && triggerHolds("", dl)); // no condition: from the start
	CHECK(!triggerHolds("job", none) && triggerHolds("job", job));
	CHECK(!triggerHolds("download", job) && triggerHolds("download", dl));
	CHECK(!triggerHolds("extract", dl) && triggerHolds("extract", ex));
	CHECK(!triggerHolds("commit", ex) && triggerHolds("commit", cm));
	CHECK(!triggerHolds("question", cm) && triggerHolds("question", qu));
	CHECK(!triggerHolds("delete", job) && triggerHolds("delete", de));
}

static void testTexts() {
	CHECK(questionText(true, false) == "Downloads are in progress. Stop them and exit?");
	CHECK(questionText(false, true) == "A delete is in progress. Stop it and exit?");
	CHECK(questionText(true, true) == "Downloads and deletes are in progress. Stop them and exit?");
	CHECK(questionText(false, false) == questionText(true, false)); // never empty
	CHECK(finishingText(true, "SD card") == "Please don't turn off your console or remove the SD card.");
	CHECK(finishingText(true, "USB drive").find("USB drive") != std::string::npos);
	CHECK(finishingText(false, "SD card").find("SD card") == std::string::npos);
}

static DevOptions parse(const std::string& text) {
	DevOptions o;
	DevOptions::parseFile(text, o);
	return o;
}

static void testDevOptions() {
	{
		const DevOptions o;
		CHECK(o.quitAfterMs < 0 && o.closeAfterMs < 0 && o.resetAfterMs < 0 && o.powerOffAfterMs < 0 && o.triggerAt.empty() && o.commitDelayMs == 0);
		CHECK(o.active().empty()); // defaults change nothing
	}
	{
		const DevOptions o = parse("quitafter=1500\ncloseafter=0\nresetafter=2500\npoweroffafter=3500\ntriggerat=commit\ncommitdelayms=4000\n");
		CHECK(o.quitAfterMs == 1500 && o.closeAfterMs == 0 && o.resetAfterMs == 2500 && o.powerOffAfterMs == 3500);
		CHECK(o.triggerAt == "commit" && o.commitDelayMs == 4000);
		const std::string a = o.active();
		for (const char* k : {"quitafter=1500", "closeafter=0", "resetafter=2500", "poweroffafter=3500", "triggerat=commit", "commitdelayms=4000"})
			CHECK(a.find(k) != std::string::npos && o.describe().find(k) != std::string::npos);
	}
	{
		// junk is ignored (off), an unknown triggerat is dropped, the delay is capped, nothing is negative
		const DevOptions o = parse("quitafter=soon\nresetafter=-5\ntriggerat=whenever\ncommitdelayms=99999999\npoweroffafter=99999999\n");
		CHECK(o.quitAfterMs == -1 && o.resetAfterMs == -1 && o.triggerAt.empty());
		CHECK(o.commitDelayMs <= 120000);
		CHECK(o.powerOffAfterMs == -1); // more than 7 digits is refused outright
		const DevOptions p = parse("poweroffafter=9999999\n");
		CHECK(p.powerOffAfterMs == 3600000); // capped at an hour
	}
	{
		// M5 H12: exitcancel=<at>,<hold>
		const DevOptions o = parse("exitcancel=500,4500\n");
		CHECK(o.exitCancelAtMs == 500 && o.exitCancelHoldMs == 4500);
		CHECK(o.active().find("exitcancel=500,4500") != std::string::npos && o.describe().find("exitcancel=500,4500") != std::string::npos);
		for (const char* bad : {"500", "x,1", "1,", ",1", "-1,5"}) CHECK(parse(std::string("exitcancel=") + bad + "\n").exitCancelAtMs == -1);
		CHECK(DevOptions().exitCancelAtMs == -1);
	}
	for (const char* at : {"job", "download", "extract", "commit", "question", "delete"}) CHECK(parse(std::string("triggerat=") + at + "\n").triggerAt == at);
	{
		// M3 Increment 17: stepms (clamped) and audiobuf (a power of two from 256 to 8192, else the default)
		const DevOptions o = parse("stepms=8\naudiobuf=2048\n");
		CHECK(o.stepMs == 8 && o.audioBuf == 2048);
		CHECK(o.active().find("stepms=8") != std::string::npos && o.active().find("audiobuf=2048") != std::string::npos && o.describe().find("audiobuf=2048") != std::string::npos);
		CHECK(parse("stepms=99999\n").stepMs == 1000);
		for (const char* bad : {"100", "3000", "128", "16384", "x", "-1", "0"}) CHECK(parse(std::string("audiobuf=") + bad + "\n").audioBuf == 0);
		for (const char* good : {"256", "512", "1024", "4096", "8192"}) CHECK(parse(std::string("audiobuf=") + good + "\n").audioBuf == std::atoi(good));
		const DevOptions d;
		CHECK(d.stepMs == 0 && d.audioBuf == 0 && d.exitWatch == 0);
		// Increment 18: exitwatch (0 off by default, 1 = write only while stuck, 2 = every tick)
		CHECK(parse("exitwatch=1\n").exitWatch == 1 && parse("exitwatch=2\n").exitWatch == 2 && parse("exitwatch=yes\n").exitWatch == 1);
		CHECK(parse("exitwatch=0\n").exitWatch == 0 && parse("exitwatch=off\n").exitWatch == 0 && parse("exitwatch=\n").exitWatch == 0);
		CHECK(parse("exitwatch=2\n").active().find("exitwatch=2") != std::string::npos && parse("exitwatch=1\n").describe().find("exitwatch=1") != std::string::npos);
	}
}

// M2: how the app leaves, by exit kind and whether the install worker was given up on.
static void testExitPlan() {
	for (Kind k : {Kind::Quit, Kind::Reset, Kind::PowerOff}) {
		const ExitPlan n = planExit(k, false);
		CHECK(n.teardown && n.quiesceVideo && !n.fastExitAfter && n.destroyApp && n.callsPowerOff == (k == Kind::PowerOff));
		CHECK(n.end == (k == Kind::PowerOff ? End::PowerOff : End::Handover));
		const ExitPlan d = planExit(k, true);
		CHECK(!d.teardown && !d.destroyApp && d.quiesceVideo && d.fastExitAfter && d.callsPowerOff == (k == Kind::PowerOff)); // never torn down under the worker; the video is always blanked
		CHECK(d.end == (k == Kind::PowerOff ? End::PowerOff : End::FastExit));
	}
}

// Increment 18: the loader stub test libogc's __syscall_exit makes (words at 0x80001804 / 08 / 0C).
static void testLoaderStub() {
	constexpr uint32_t S = 0x53545542, H = 0x48415858; // "STUB", "HAXX"
	CHECK(loaderStubPresent(S, H, 0));      // the layout at +4 / +8
	CHECK(loaderStubPresent(0, S, H));      // the layout at +8 / +12
	CHECK(loaderStubPresent(S, H, 0x1234)); // a third word does not matter
	CHECK(!loaderStubPresent(0, 0, 0));     // no stub: the area is zero or random
	CHECK(!loaderStubPresent(S, 0, 0));     // half a marker
	CHECK(!loaderStubPresent(H, S, 0));     // swapped
	CHECK(loaderStubPresent(S, S, H));      // +4 is "STUB" but +8 is not "HAXX"; the second layout (+8 "STUB", +12 "HAXX") still matches
}

// L2: only the PC, only a window close, only while the question is open.
static void testSecondClose() {
	CHECK(secondCloseForcesExit(Source::WindowClose, true, true));
	CHECK(!secondCloseForcesExit(Source::WindowClose, true, false));
	CHECK(!secondCloseForcesExit(Source::WindowClose, false, true));
	for (Source s : {Source::Home, Source::Reset, Source::Power}) CHECK(!secondCloseForcesExit(s, true, true));
}

// Increment 18: exit-test mode (core/ExitTest.h) and its devstart key.
static void testExitTest() {
	using namespace exittest;
	CHECK(parseCounter("") == 0 && parseCounter("junk") == 0 && parseCounter("-3") == 0 && parseCounter("99999999999") == 0);
	CHECK(parseCounter("7") == 7 && parseCounter("7\n") == 7 && parseCounter("  12\r\n") == 12 && parseCounter("0") == 0 && parseCounter("42abc") == 42);
	CHECK(runAllowed(1) && runAllowed(200) && !runAllowed(0) && !runAllowed(201) && !runAllowed(-1));
	{ // skip to the first free run number (a damaged or emptied counter must not reuse old runs)
		auto has = [](std::initializer_list<int> l) { return [l](int n) { for (int x : l) if (x == n) return true; return false; }; };
		CHECK(firstFreeRun(0, has({})) == 1 && firstFreeRun(5, has({})) == 6);
		CHECK(firstFreeRun(0, has({1, 2, 3})) == 4);        // counter emptied: skips the existing runs
		CHECK(firstFreeRun(1, has({2, 3, 5})) == 4);        // stops at the first gap
		CHECK(firstFreeRun(-4, has({1})) == 2);             // nonsense counter
		CHECK(firstFreeRun(199, has({200})) == 201 && !runAllowed(firstFreeRun(200, has({}))));
		CHECK(firstFreeRun(0, [](int) { return true; }) == 201); // everything exists: past the cap, no endless loop
	}
	CHECK(runFile(7, "debuglog") == "run-007-debuglog.txt" && runFile(200, "debuglog") == "run-200-debuglog.txt");
	CHECK(label(7) == "Exit test - run 7" && label(12) == "Exit test - run 12");
	// the previous-run summary (run number, log missing / reached / did not reach the handover line)
	CHECK(describePrevious(0, false, "").find("no previous") != std::string::npos);
	CHECK(describePrevious(3, false, "").find("log missing") != std::string::npos && describePrevious(3, false, "").find("previous run 3") != std::string::npos);
	const std::string full = "x\n[App.cpp:2] [exit] handover: foo\n";
	CHECK(describePrevious(3, true, full).find("reached the handover line") != std::string::npos && describePrevious(3, true, full).find("did NOT") == std::string::npos && describePrevious(3, true, full).find("previous run 3: ") != std::string::npos);
	CHECK(describePrevious(2, true, full).find("previous run 2: ") != std::string::npos && describePrevious(2, true, full).find("reached the handover line") != std::string::npos);
	// the Wiimote step's result line
	CHECK(describeChannels(0, 0) == "none connected" && describeChannels(0, 3) == "none connected");
	CHECK(channelNumbers(0) == "" && channelNumbers(0x15) == "0, 2, 4");
	CHECK(listChannels(0) == "none connected" && listChannels(1) == "connected: 0" && listChannels(0x15) == "connected: 0, 2, 4");
	CHECK(describeChannels(1, 1) == "channel 0: disconnected" && describeChannels(0x13, 0x03) == "channel 0: disconnected, channel 1: disconnected, channel 4: no disconnect report (still connected, or it went away by itself before the step started watching)");
	CHECK(describePrevious(2, true, "x\n[exit] audio: y\n").find("did NOT reach the handover") != std::string::npos);
	CHECK(describePrevious(4, true, "").find("did NOT reach the handover") != std::string::npos);
	{ // the line App::handOver really logs ("[exit] " + EXITTEST_HANDOVER_TEXT + " ...") is the one describePrevious looks for
		const std::string real = std::string("[App.cpp:472] [exit] " EXITTEST_HANDOVER_TEXT " main() returns -> exit()\n");
		CHECK(real.find(kHandoverMarker) != std::string::npos && describePrevious(5, true, real).find("reached the handover line") != std::string::npos);
	}
	CHECK(parse("exitprobehold=1500\n").exitProbeHold == 1500 && parse("exitprobehold=9999999\n").exitProbeHold == 60000 && parse("exitprobehold=x\n").exitProbeHold == 0 && !DevOptions().exitProbeHold);
	CHECK(parse("exitprobehold=500\n").active().find("exitprobehold=500") != std::string::npos);
	CHECK(parse("exittest=1\nscreen=home\n").exitTest && parse("exittest=1\n").active().find("exittest=1") != std::string::npos && !parse("exittest=0\n").exitTest && !DevOptions().exitTest);
	CHECK(parse("exittest=1\nscreen=home\n").screen == "home"); // the other keys still apply
}

// Increment 18 Part 3: the music file's sample rate and channels from its first bytes, and the musicram option.
static void testAudioInfo() {
	using audioinfo::Info;
	// MP3 frame headers: FF FB 90 00 = MPEG 1 layer III, 128 kbit, 44100 Hz, stereo; FF FB 94 C0 = 48000 Hz, mono; FF F3 .. = MPEG 2 (24000 / 22050).
	const uint8_t mp44[] = {0xff, 0xfb, 0x90, 0x00, 0, 0, 0, 0};
	Info a = audioinfo::parseMp3(mp44, sizeof mp44);
	CHECK(a.kind == Info::Kind::Mp3 && a.rate == 44100 && a.channels == 2);
	const uint8_t mp48m[] = {0xff, 0xfb, 0x94, 0xc0};
	a = audioinfo::parseMp3(mp48m, sizeof mp48m);
	CHECK(a.rate == 48000 && a.channels == 1);
	const uint8_t mp22[] = {0xff, 0xf3, 0x90, 0x00};
	CHECK(audioinfo::parseMp3(mp22, sizeof mp22).rate == 22050);
	// An ID3v2 tag (size 0x0a as a sync-safe integer) is skipped; garbage before the frame is skipped too.
	uint8_t tagged[10 + 10 + 4] = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 10};
	tagged[20] = 0xff; tagged[21] = 0xfb; tagged[22] = 0x90; tagged[23] = 0x00;
	CHECK(audioinfo::parse(tagged, sizeof tagged).rate == 44100);
	CHECK(audioinfo::id3Size(tagged, sizeof tagged) == 20 && audioinfo::id3Size(mp44, sizeof mp44) == 0 && audioinfo::id3Size(tagged, 5) == 0);
	// A tag that claims more bytes than the buffer holds (cover art, a short peek): no frame found, nothing read out of range.
	CHECK(audioinfo::parse(tagged, 15).kind == Info::Kind::Unknown && audioinfo::parseMp3(tagged, 20).kind == Info::Kind::Unknown);
	// MPEG 2.5 (FF E3 .. : version bits 00, layer III): 11025 Hz.
	const uint8_t mp25[] = {0xff, 0xe3, 0x90, 0x00};
	CHECK(audioinfo::parseMp3(mp25, sizeof mp25).rate == 11025);
	const uint8_t bad[] = {0xff, 0xfb, 0xf0, 0x00, 0xff, 0xfd, 0x90, 0x00, 1, 2, 3}; // bitrate 15, layer II: no frame
	CHECK(audioinfo::parseMp3(bad, sizeof bad).kind == Info::Kind::Unknown);
	CHECK(audioinfo::parse(nullptr, 0).kind == Info::Kind::Unknown);
	// Ogg Vorbis: page header (27 bytes + 1 segment) then 01 "vorbis", version, channels, rate.
	uint8_t ogg[64] = {'O', 'g', 'g', 'S'};
	ogg[26] = 1; ogg[27] = 30;
	const uint8_t id[] = {0x01, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 2, 0x80, 0xbb, 0, 0}; // 48000 = 0xbb80
	for (size_t i = 0; i < sizeof id; i++) ogg[28 + i] = id[i];
	a = audioinfo::parse(ogg, sizeof ogg);
	CHECK(a.kind == Info::Kind::Ogg && a.rate == 48000 && a.channels == 2);
	CHECK(audioinfo::parseOggVorbis(ogg, 40).kind == Info::Kind::Unknown); // too short
	// A page with a full 255-entry segment table: the identification header starts at 27 + 255.
	{
		uint8_t big[320] = {'O', 'g', 'g', 'S'};
		big[26] = 255;
		for (size_t i = 0; i < sizeof id; i++) big[282 + i] = id[i];
		big[282 + 12] = 0x44; big[282 + 13] = 0xac; // 44100 = 0xac44
		a = audioinfo::parse(big, sizeof big);
		CHECK(a.kind == Info::Kind::Ogg && a.rate == 44100 && a.channels == 2);
		CHECK(audioinfo::parseOggVorbis(big, 290).kind == Info::Kind::Unknown); // the table is there but the packet is cut
	}
	// The thread priority reader gives -1 / -1 off the console.
	CHECK(threadprio::current().base == -1 && threadprio::current().effective == -1);
	CHECK(parse("").musicRam && parse("musicram=1\n").musicRam && !parse("musicram=0\n").musicRam); // in memory by default; musicram=0 forces the card
	CHECK(parse("musicram=0\n").active().find("musicram=0") != std::string::npos && parse("").active().find("musicram") == std::string::npos);
	{
		const DevOptions o = parse("bgmpath=sd:/apps/OpenShop\nlogpath=sd:/osaudio-results/2-install.txt\n");
		CHECK(o.bgmPath == "sd:/apps/OpenShop" && o.logPath == "sd:/osaudio-results/2-install.txt");
		CHECK(o.active().find("bgmpath=sd:/apps/OpenShop") != std::string::npos && o.active().find("logpath=sd:/osaudio-results/2-install.txt") != std::string::npos);
		CHECK(parse("").bgmPath.empty() && parse("").logPath.empty());
	}
	// logmem= (Increment 18 Part 4): the debug log kept in memory during a measured run; off by default, and listed when on.
	CHECK(!parse("").logMem && parse("logmem=1\n").logMem && !parse("logmem=0\n").logMem);
	CHECK(parse("logmem=1\n").active().find("logmem=1") != std::string::npos && parse("").active().find("logmem") == std::string::npos);
}

// M5 H11: B on Home does nothing. HomeScreen is not linkable here, so the sources are read (comment lines left out).
static std::string codeOf(const char* path) {
	std::string src;
	if (std::FILE* f = std::fopen(path, "rb")) {
		char buf[4096];
		for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) src.append(buf, n);
		std::fclose(f);
	}
	std::string code;
	for (size_t at = 0, end; at < src.size(); at = end + 1) {
		end = std::min(src.find('\n', at), src.size());
		const std::string line = src.substr(at, end - at);
		code += line.substr(0, line.find("//")) + "\n";
	}
	return code;
}

static void testHomeIgnoresBack() {
	const std::string home = codeOf("src/screens/HomeScreen.cpp");
	CHECK(!home.empty());
	// Home never reads Back (backButton() would, for it) and plays no Back sound.
	CHECK(home.find("BTN_BACK") == std::string::npos && home.find("backButton(") == std::string::npos);
	CHECK(home.find("Sfx::Back") == std::string::npos);
	// The Exit button is Home's one way to the question, its press the ordinary Select (M5 H14a: the question has no chime).
	const size_t ask = home.find("if (exitClicked) app.quitPrompt();");
	CHECK(ask != std::string::npos && home.find("quitPrompt(") == home.rfind("quitPrompt("));
	CHECK(home.find("silenceNextActivation") == std::string::npos);
	// The app's loop hands HOME to App::homeButton (M5 H14a), which asks nothing itself: it opens or closes the HOME menu, or lets the top
	// screen take the press.
	const std::string app = codeOf("src/App.cpp");
	CHECK(app.find("if (in.pressed & BTN_HOME) homeButton();") != std::string::npos);
	const size_t from = app.find("void App::homeButton() {"), to = app.find("\n}\n", from);
	CHECK(from != std::string::npos && to != std::string::npos);
	if (from != std::string::npos && to != std::string::npos) {
		const std::string body = app.substr(from, to - from);
		CHECK(body.find("openHomeMenu()") != std::string::npos);
		CHECK(body.find("quitPrompt") == std::string::npos && body.find("exitRequested") == std::string::npos);
	}
	// Neither question plays the HOME sound: it is the menu's alone.
	CHECK(app.find("Sfx::Home") == std::string::npos);
	CHECK(codeOf("src/screens/LoadingScreen.cpp").find("silenceNextActivation") == std::string::npos);
}

int main() {
	testHomeIgnoresBack();
	testAudioInfo();
	testExitTest();
	testExitPlan();
	testLoaderStub();
	testSecondClose();
	testRoute();
	testStates();
	testQuickExitShowsNothing();
	testDetached();
	testKinds();
	testClockWrap();
	testTriggerHolds();
	testTexts();
	testDevOptions();
	return checkReport("quit_test");
}
