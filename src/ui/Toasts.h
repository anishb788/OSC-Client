// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Toasts (M3 Increment 9a): the small card above the bottom bar that says a job finished, failed or was deleted. Pure model: no SDL,
// no drawing (Widgets' drawToast draws it), host-tested in tests/toasts_test.cpp. App owns one and feeds it from the main
// thread's Jobs snapshot, so nothing here is shared with a worker and nothing is locked.
//
// RULES
//   * Plain values only. A toast holds strings it was given, never an AppEntry, a Catalog pointer or a Screen (the Jobs rule), so it
//     survives push, pop and Refresh.
//   * One toast shows at a time, for kShowSec including its slide in (kInSec) and out (kOutSec). At most kMaxPending wait.
//     A result that would be the 5th waiting collapses all the waiting results into ONE summary ("5 apps installed", "see
//     Downloads"). Notices (the apps-device fallback) are never merged into it and are not subject to the cap of 4 (a safety cap of 8
//     waiting toasts in all drops further notices).
//   * A toast that starts from idle waits until kSettleSec have passed since the last arrival (at most kSettleMaxSec since the first), so
//     results that arrive in a burst (five quick jobs) are summarised instead of the first one flashing by.
//   * update(dt, paused): while `paused` (a dialog is open) the timers and the queue stand still. A toast already on screen stays
//     (it is drawn UNDER the dialog's dim, so it stays visible but dimmed).
//   * Sound: exactly one event per toast that starts showing (Select for success, Error for failure, none for a notice). The
//     caller takes it with takeSound() and plays it. Cancellations never get here: only Done and Failed jobs call addResult().
//   * Sound after a music-pausing dialog (M5 H12; the exit question, later the HOME menu): update() is told while one is open. After it
//     closes, takeSound() holds the sound back until kSoundAfterDialogSec have passed, so it does not land on the dialog's closing sound.
//     The toasts that ARRIVED under the dialog share ONE sound, played by the first of them that has one: Error if any of them failed. The
//     visual timing is not changed, and a toast that was already queued when the dialog opened, or arrived with none open, keeps its own sound.
//   * A toast never takes focus or input; it has no widget id. That is the drawing code's job to keep.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <set>
#include <string>

#include "gfx/Theme.h"     // theme::anim: the slide timings (constants only)
#include "install/JobQueue.h" // JobId, JobKind (pure)

namespace toasts {

enum class Tone { Success, Failure, Info };
enum class Verb { Installed, Updated, Deleted, Mixed, Notice }; // Mixed: a summary of different verbs (or of ok and failed); it merges like any result
enum class Sound { None, Select, Error };

inline constexpr size_t kMaxPending = 4;
inline constexpr float kShowSec = 4.0f;   // timing-ok: how long a toast stays, not a motion
inline constexpr float kInSec = theme::anim::kToastInSec;
inline constexpr float kOutSec = theme::anim::kToastOutSec;
inline constexpr float kSoundAfterDialogSec = theme::anim::kToastSoundAfterDialogSec;
inline constexpr float kGapSec = 0.12f;   // timing-ok: the pause between two toasts, not a motion
inline constexpr float kSettleSec = 0.30f; // timing-ok: from idle, wait this long after the LAST arrival, so a burst is summarised ...
inline constexpr float kSettleMaxSec = 1.2f; // timing-ok: ... but never longer than this after the first

struct Toast {
	Tone tone = Tone::Info;
	Verb verb = Verb::Notice;
	int ok = 0, failed = 0; // how many results it stands for (1 for a single result, more for a summary)
	std::string title, detail;
	bool early = false;  // was already queued when a music-pausing dialog opened (set by update): never becomes held by it
	bool held = false;   // arrived under a music-pausing dialog (set by update)
	bool silent = false; // its sound was already given to another toast of the same wait
};

// The toast for one finished user job. `device` is "sd" / "usb" ("" reads as "sd"). Install and the dev Sleep job say "installed" and
// show "<device>:/apps/<dir>" (dir = the folder the install really wrote, from the manifest; "<device>:/apps" when it is unknown); Update shows "v<version>"; Delete just
// "<name> deleted". An Install or Update that removed other apps to use their folders (Increment 19) says so in the detail instead: `replaced` is
// install::replacedLine ("Replaced WiiMC"). A failure is "<name> couldn't be installed|updated|deleted" with "see Downloads".
Toast resultToast(install::JobKind kind, bool failed, const std::string& name, const std::string& version, const std::string& device,
                  const std::string& slug, const std::string& dir = {}, const std::string& replaced = {});
Toast noticeToast(const std::string& title, const std::string& detail);
// The one summary for `results` (all with verb != Notice): "3 apps installed" / "see Downloads", "4 apps finished", "2 apps couldn't be
// installed", "3 finished, 1 failed".
Toast summarize(const std::deque<Toast>& results);

class Toasts {
public:
	// Queues a toast. A plain push; see the collapse rule above.
	void push(Toast t);
	// For a Done or Failed job of the user's. False (and nothing queued) when this job id was already announced.
	bool addResult(install::JobId id, install::JobKind kind, bool failed, const std::string& name, const std::string& version,
	               const std::string& device, const std::string& slug, const std::string& dir = {}, const std::string& replaced = {});
	// Marks a job as announced without showing anything (nothing queued, no sound): what App does for results that arrive while the Downloads screen,
	// which lists them itself, is on top (Increment 13 review M3). False when it was announced already.
	bool markSeen(install::JobId id) { return seen_.insert(id).second; }
	// `musicDialog`: the open dialog is one that pauses the music (see the sound rule above); it goes together with `paused`.
	void update(float dt, bool paused, bool musicDialog = false);

	bool showing() const { return phase_ == Phase::Showing; }
	const Toast& current() const { return cur_; }
	// 0..1: how far the toast has slid in (and faded in), and back out at the end. 0 when nothing shows.
	float presence() const;
	float shownSec() const { return t_; }
	size_t pending() const { return pending_.size(); }
	bool idle() const { return phase_ != Phase::Showing && pending_.empty(); }
	// The sound owed for the toast that started showing since the last call (None when nothing is owed, or while it is held back after a
	// dialog). At most one per toast.
	Sound takeSound();
	// For the log: whether the toast now showing arrived under a music-pausing dialog, and the seconds since the last one closed.
	bool currentWasHeld() const { return showing() && cur_.held; }
	float sinceDialogSec() const { return sinceDialog_; }
	uint32_t shownCount() const { return shown_; }
	void clear(); // forget everything queued and showing (not the announced ids)

private:
	enum class Phase { Idle, Showing, Gap };
	void startNext();
	Phase phase_ = Phase::Idle;
	Toast cur_;
	float t_ = 0;     // Showing: seconds on screen. Idle: seconds since the last arrival. Gap: seconds since the last left.
	float waited_ = 0; // Idle: seconds since the first pending toast arrived
	std::deque<Toast> pending_;
	std::set<install::JobId> seen_;
	Sound sound_ = Sound::None;
	bool musicDialog_ = false;                  // the last update had a music-pausing dialog
	float sinceDialog_ = kSoundAfterDialogSec; // seconds since such a dialog closed (before the first one: at least the wait)
	uint32_t shown_ = 0;
};

} // namespace toasts
