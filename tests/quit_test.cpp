// SPDX-License-Identifier: GPL-3.0-or-later
// M3 Increment 16: the pending-quit state machine (core/QuitFlow.h, pure) and the dev exit options (core/DevOptions).
#include <cstdlib>
#include <string>

#include "Check.h"
#include "core/DevOptions.h"
#include "core/QuitFlow.h"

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
		CHECK(d.stepMs == 0 && d.audioBuf == 0);
	}
}

// M2: how the app leaves, by exit kind and whether the install worker was given up on.
static void testExitPlan() {
	for (Kind k : {Kind::Quit, Kind::Reset, Kind::PowerOff}) {
		const ExitPlan n = planExit(k, false);
		CHECK(n.teardown && n.quiesceVideo && !n.fastExitAfter && n.callsPowerOff == (k == Kind::PowerOff));
		CHECK(n.end == (k == Kind::PowerOff ? End::PowerOff : End::ReturnFromMain));
		const ExitPlan d = planExit(k, true);
		CHECK(!d.teardown && d.quiesceVideo && d.fastExitAfter && d.callsPowerOff == (k == Kind::PowerOff)); // never torn down under the worker; the video is always blanked
		CHECK(d.end == (k == Kind::PowerOff ? End::PowerOff : End::FastExit));
	}
}

// L2: only the PC, only a window close, only while the question is open.
static void testSecondClose() {
	CHECK(secondCloseForcesExit(Source::WindowClose, true, true));
	CHECK(!secondCloseForcesExit(Source::WindowClose, true, false));
	CHECK(!secondCloseForcesExit(Source::WindowClose, false, true));
	for (Source s : {Source::Home, Source::Reset, Source::Power}) CHECK(!secondCloseForcesExit(s, true, true));
}

int main() {
	testExitPlan();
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
