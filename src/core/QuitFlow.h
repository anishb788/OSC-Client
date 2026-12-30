// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The pending-quit state machine (M3 Increment 16). Pure: no SDL, no libogc, no clock of its own (the caller passes `nowMs`), so every rule
// is host-tested (tests/core_test.cpp). App owns one, feeds it from Jobs::pollShutdown() once per frame and acts on the answer.
//
// WHAT IT DECIDES
//   route()      what an exit request does, by where it came from and whether a user job is queued or running:
//                  HOME            no job: the "Exit OpenShop?" menu (as before). A job: the stop question.
//                  window close    no job: leave at once (as before). A job: the stop question. (PC: the window's close button.)
//                  Wii Reset/Power no question: the user pressed a console button, so the graceful path starts now.
//                While an exit is already pending, HOME and window close are ignored; Reset and Power may raise the kind (below).
//   QuitFlow     Idle -> Waiting (begin) -> finished. While Waiting the main loop keeps drawing; input is off; the "Finishing up..."
//                dialog opens after kDialogDelayMs of waiting (a wait that ends sooner shows nothing at all, so a quit with no job is
//                exactly what it was). `finished` turns true when the install worker is joined (Stop::Stopped) or was given up on
//                (Stop::Detached; Jobs bounds the wait: 1.5 s for a job that can be cancelled, 30 s for one in its commit phase).
//   Kind         what happens AFTER the wait: Quit = return to the loader (HBC); Reset = the same (the Wii Reset button leaves for
//                the Homebrew Channel; a hot reset of the whole console would also cut the commit the wait protects); PowerOff =
//                SYS_ResetSystem(SYS_POWEROFF) once everything is torn down. A stronger request while waiting replaces a weaker
//                one (Quit < Reset < PowerOff); a weaker one never replaces a stronger one.
//   detached     true when the install worker was given up on: nothing may be unmounted or torn down under it (App skips the
//                storage hand-back and says so in the log).
#include "core/I18n.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace quitflow {

enum class Kind : uint8_t { Quit = 0, Reset = 1, PowerOff = 2 };
enum class Source : uint8_t { Home, WindowClose, Reset, Power };
enum class Route : uint8_t {
	ExitMenu,     // "Exit OpenShop?" (nothing to stop)
	StopQuestion, // "Downloads are in progress. Stop them and exit?"
	BeginQuit,    // start the pending-quit state now (`kind` says how it ends)
	Ignore,       // an exit is already pending, or the question is already open
};
// What Jobs::pollShutdown() reports (kept separate so this header stays free of the install code).
enum class Stop : uint8_t { Waiting, Stopped, Detached };

constexpr uint32_t kDialogDelayMs = 300; // the "Finishing up..." dialog appears only when the wait lasts this long

struct Decision {
	Route route = Route::Ignore;
	Kind kind = Kind::Quit; // BeginQuit only
};

// `jobsActive`: a user job (not Cleanup / Scan) is queued or running. `pending`: an exit is already under way. `questionOpen`: the stop
// question is on screen now.
inline Decision route(Source s, bool jobsActive, bool pending, bool questionOpen) {
	switch (s) {
	case Source::Reset: return {Route::BeginQuit, Kind::Reset};
	case Source::Power: return {Route::BeginQuit, Kind::PowerOff};
	case Source::Home:
		if (pending) return {Route::Ignore};
		return {jobsActive ? Route::StopQuestion : Route::ExitMenu};
	case Source::WindowClose:
		if (pending || questionOpen) return {Route::Ignore};
		return jobsActive ? Decision{Route::StopQuestion} : Decision{Route::BeginQuit, Kind::Quit};
	}
	return {Route::Ignore};
}

// An "Exit" button (the HOME menu's, the loading error screen's) asks the way a window close does. True: the press raises the stop
// question, whose chime is then its only sound (no button Select).
inline bool exitPressRaisesQuestion(bool jobsActive, bool pending) {
	return route(Source::WindowClose, jobsActive, pending, false).route == Route::StopQuestion;
}

// How the app leaves once the wait is over (App::shutdown acts on it; pure so the decision is host-tested).
//   Normal   (the install worker was joined): the whole teardown, then main() destroys the App (a logged step) and hands over
//            (App::handOver(plan.end)): PowerOff -> platform::powerOff() and a wait (it returns on the Wii); otherwise handOver() returns and main()
//            returns, so the standard exit() runs (Increment 18: an explicit _exit(0) was NOT equivalent in Dolphin; see the notes).
//   Detached (the install worker was given up on and may still be running and writing): nothing it could touch is torn down (screens, icons,
//            IMG, TTF, the renderer, SDL_Quit, audio), because a use-after-free there is a crash while a commit is half done. The video IS
//            quiesced (a frame left on the XFB while the loader takes over is the red-screen suspect), the audio DMA is stopped, then:
//            PowerOff -> powerOff(); Quit / Reset -> _exit(0) (Wii: libogc's __syscall_exit: SYS_ResetSystem + the loader's stub, without
//            atexit handlers or static destructors, which would race with the worker's own objects).
enum class End : uint8_t { Handover, PowerOff, FastExit };
struct ExitPlan {
	bool teardown = true;     // screens, icons, IMG_Quit, audio, TTF, Gfx, SDL_Quit
	bool destroyApp = true;   // main() destroys the App (its member destructors) in a logged step before the handover; never while a worker may still use it
	bool quiesceVideo = true; // always: blank the video and wait for it before anything frees or abandons the XFBs
	End end = End::Handover;
	bool callsPowerOff = false; // platform::powerOff() runs (inside shutdown() when detached, from main() otherwise)
	bool fastExitAfter = false; // _exit(0) follows (detached only; also after a powerOff() that returns, as on the PC)
};
inline ExitPlan planExit(Kind k, bool detached) {
	ExitPlan p;
	p.teardown = !detached;
	p.destroyApp = !detached;
	p.callsPowerOff = k == Kind::PowerOff;
	p.fastExitAfter = detached;
	p.end = detached ? (k == Kind::PowerOff ? End::PowerOff : End::FastExit) : (k == Kind::PowerOff ? End::PowerOff : End::Handover);
	return p;
}

// The loader stub libogc's __syscall_exit looks for (Increment 18 audit, disassembled): the words at 0x80001804 / 0x80001808 / 0x8000180C. The stub is
// present when (+4 == "STUB" and +8 == "HAXX") or (+8 == "STUB" and +12 == "HAXX"). Present: SYS_ResetSystem(SYS_SHUTDOWN) then a jump to 0x80001800.
// Absent: SYS_ResetSystem(SYS_HOTRESET), or SYS_POWEROFF when the power state is "shutting down". Only used to log which one will happen.
inline bool loaderStubPresent(uint32_t w4, uint32_t w8, uint32_t w12) {
	constexpr uint32_t kStub = 0x53545542, kHaxx = 0x48415858; // "STUB", "HAXX"
	return (w4 == kStub && w8 == kHaxx) || (w8 == kStub && w12 == kHaxx);
}

// PC only (the Wii has no window): a second window-close / SIGINT / SIGTERM while the stop question is open means "yes, stop and exit"
// (an impatient Ctrl+C must not be swallowed by a question nobody can see answered). The wait for a commit still applies.
inline bool secondCloseForcesExit(Source s, bool questionOpen, bool isPc) { return isPc && s == Source::WindowClose && questionOpen; }

struct Status {
	bool pending = false;     // an exit is under way: input is off, toasts wait
	bool showDialog = false;  // "Finishing up..." should be on screen
	bool committing = false;  // ... and says why (a commit is being finished)
	bool finished = false;    // the wait is over: leave the main loop
	bool detached = false;    // finished, but the install worker was given up on
};

class QuitFlow {
public:
	bool pending() const { return pending_; }
	Kind kind() const { return kind_; }
	bool detached() const { return detached_; }
	bool finished() const { return finished_; }
	uint32_t waitedMs(uint32_t nowMs) const { return pending_ ? nowMs - t0_ : 0; }

	// Starts the wait. True when this call started it; false when one was already under way (the kind is only ever raised).
	bool begin(Kind k, uint32_t nowMs) {
		if (pending_) {
			if (k > kind_) kind_ = k;
			return false;
		}
		pending_ = true;
		kind_ = k;
		t0_ = nowMs;
		return true;
	}

	// Once per frame while pending. `committing`: the install worker is in a commit phase it cannot leave early.
	Status poll(Stop stop, bool committing, uint32_t nowMs) {
		Status s;
		s.pending = pending_;
		if (!pending_) return s;
		if (stop != Stop::Waiting) finished_ = true;
		if (finished_) {
			detached_ = detached_ || stop == Stop::Detached;
			s.finished = true;
			s.detached = detached_;
			return s;
		}
		s.committing = committing;
		s.showDialog = nowMs - t0_ >= kDialogDelayMs;
		return s;
	}

private:
	bool pending_ = false, finished_ = false, detached_ = false;
	Kind kind_ = Kind::Quit;
	uint32_t t0_ = 0;
};

// The dev exit triggers' "triggerat=" condition (DEBUGTOOLS builds; Increment 16). `at` is "" (always), job, download, extract, commit, question or delete.
struct JobFacts {
	bool running = false;     // a user job is running (not just queued)
	bool downloading = false; // ... in its Downloading stage
	bool extracting = false;  // ... Installing / Extracting
	bool committing = false;  // ... in its commit phase (cannot be cancelled)
	bool question = false;    // ... paused on a question
	bool deleting = false;    // a Delete job is running
};
inline bool triggerHolds(const std::string& at, const JobFacts& f) {
	if (at.empty()) return true;
	if (at == "job") return f.running;
	if (at == "download") return f.downloading;
	if (at == "extract") return f.extracting;
	if (at == "commit") return f.committing;
	if (at == "question") return f.question;
	if (at == "delete") return f.deleting;
	return true; // unknown names never reach here (DevOptions drops them)
}

// The stop question's text (its title and buttons are the caller's): `downloads` = some queued or running job is an install / update,
// `deletes` = some is a delete.
inline std::string questionText(bool downloads, bool deletes) {
	if (downloads && deletes) return std::string(tr("exit.stop_both"));
	if (deletes) return std::string(tr("exit.stop_delete"));
	return std::string(tr("exit.stop_download"));
}
// What "Finishing up..." says under its title.
inline std::string finishingText(bool committing, const std::string& deviceLabel) {
	if (committing) return trf("exit.keep_power", {deviceLabel});
	return std::string(tr("exit.stopping"));
}

} // namespace quitflow
