// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The pure job queue model (M3 Increment 7). No SDL, no disk, no threads: host-tested in install_test. install::Jobs (Jobs.h)
// owns one of these, drives it from the main thread and feeds it the results of the install worker.
//
// RULES
//   * MAIN THREAD ONLY. Nothing here is locked. The only state shared with the worker is a ProgressCell (atomics, reference
//     counted), so a worker task can outlive a removed entry.
//   * No pointers into the catalog (M2 decision, Worker.h): a JobSpec is a plain-value copy and apps are named by slug.
//   * FIFO. Delete shares the queue (no jump-ahead). One job runs at a time.
//   * History: the 20 newest Done / Failed USER jobs (never Cleanup or Scan), newest first, not persisted. A cancelled or removed
//     job leaves no entry.
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace install {

using JobId = uint32_t; // 0 = none

enum class JobKind {
	Install,
	Update,
	Delete,  // the code may say Uninstall; the UI never does
	Cleanup, // internal: removes abandoned staging (Increment 7)
	Scan,    // internal: the installed-apps scan (Increment 11)
	Sleep,   // dev only (devjobs=<n>)
};
const char* kindName(JobKind k);
// Cleanup and Scan are the app's own housekeeping: never in the history, never in the user-facing counts.
inline bool isInternal(JobKind k) { return k == JobKind::Cleanup || k == JobKind::Scan; }

enum class JobState {
	Queued,
	Downloading,
	Verifying,
	Installing,
	AwaitingConfirmation, // Increment 10: the archive is validated and the user must answer a question before anything is extracted
	Finalizing,
	Done,
	Failed,
	Cancelled,
};
const char* stateName(JobState s);
inline bool isFinished(JobState s) { return s == JobState::Done || s == JobState::Failed || s == JobState::Cancelled; }

// What the worker reports about itself (an atomic in the ProgressCell). The state the UI shows for a running job follows from it.
enum class Stage : uint8_t {
	Waiting,    // handed to the worker, nothing reported yet
	Checking,   // the journal check before the job writes anything
	Downloading,
	Verifying,
	Extracting,
	Committing,
	Finalizing,
	Confirming, // Increment 10: paused after validation, waiting for the user's OK (nothing extracted yet, nothing outside staging changed)
	Cleaning,   // Cleanup job
	Scanning,   // Scan job (Increment 11)
	Sleeping,   // dev Sleep job
	Deleting,   // Delete job (Increment 12): removing files and folders (it enters the commit phase first, so it cannot be cancelled from then on)
};
const char* stageLabel(Stage s); // UI-ready ("Downloading", "Installing", ...)
JobState stateForStage(Stage s);

// What the replace question (Increment 19) names for one installed app: the one that owns a folder the new app needs.
struct ReplaceOwner {
	std::string slug;                 // the record's slug
	std::string name;                 // what the dialog calls it (the catalog name, else meta.xml's, else the folder)
	std::vector<std::string> shared;  // folder names under apps/ that the new app needs and this app's record lists
	std::vector<std::string> others;  // the rest of its record's folders (they are removed too; the question does not list them: user decision 2026-12-18)
};

// What the install worker asks the user after it has validated the archive and before it extracts a byte (Increment 10). Plain values (real
// names from the archive, already validated by ZipExtract), copied into JobView for the UI.
struct ConfirmRequest {
	std::vector<std::string> undeclared;  // top-level folders outside apps/ that the shop's hint did not list
	std::vector<std::string> replaceDirs; // app folders under apps/ that exist on the device and are not this app's (no manifest names them)
	std::vector<std::string> unsureDirs;  // app folders named like the app (name == slug) with no record of it, while another app's record could not be read: the owner cannot be ruled out
	// (Increment 19) installed apps whose record owns a folder this archive ships, found at job time. ONE question per app (user decision 2026-12-18): replaceApps holds that ONE
	// app, `replacePos` (from 0) of `replaceCount` is the question's place ("1 of 2"). The job asks about every claimant, in order, and stops at the first No.
	std::vector<ReplaceOwner> replaceApps;
	size_t replacePos = 0, replaceCount = 1;
	bool empty() const { return undeclared.empty() && replaceDirs.empty() && unsureDirs.empty() && replaceApps.empty(); }
};

enum class DeleteScope : uint8_t { OnlyInstalled, Everything };

// An installed app that an Install / Update job removes completely because the new app needs its folder (Increment 19). Plain values.
struct ReplaceTarget {
	std::string slug; // the record's slug
	std::string name; // what the dialog and the result call it
};

// "Replaced WiiMC" / "Replaced WiiMC and Foo" / "Replaced 3 apps": the toast's and Downloads' line for a job that removed apps to make room ("" when none).
// Names are cut to 24 bytes and control characters shown as '?'. Pure; lives here (not in Messages) so the toast code needs nothing else.
std::string replacedLine(const std::vector<ReplaceTarget>& replaced);

// Everything a job needs, copied at queue time. Later increments fill the install fields; Cleanup and Sleep use only what is noted.
struct JobSpec {
	std::string slug, name, version;
	std::string url, md5;           // the rebuilt, allowlisted archive URL and the catalog's MD5 (Increment 8)
	uint64_t archiveSize = 0, uncompressedSize = 0;
	uint8_t packageType = 0;        // Catalog's PackageType value
	std::vector<std::string> dirs;  // the catalog's subdirectories hint (never a delete list)
	std::string targetRoot;         // the device root the job acts on ("sd:", "./sdcard", ...), copied at queue time
	bool scanRefresh = false;       // Scan only (Increment 12): a quiet re-scan after a finished Install/Update/Delete; its result replaces the index in place (no "Checking...")
	uint32_t scanEpoch = 0;         // Scan only: AppsDeviceSetting::epoch() the scan started under (its result is dropped when that has moved on)
	std::string device;             // "sd" | "usb": which device targetRoot is (the journal is bound to it)
	// Install / Update: compare the download's MD5 with `md5` ("Check downloads", M4 28a), copied from the setting when the job is queued. False: a
	// different digest is only logged. The size checks and every archive check stay on whatever it says.
	bool checkMd5 = true;
	bool noRefresh = false;         // dev badmd5=1: the expected MD5 was spoiled on purpose, so a mismatch must NOT be "healed" by asking the shop again (Installer.h, STALE CATALOG)
	// Install / Update (Increment 19): the installed apps whose folder this app needs and the user agreed to REPLACE (removed completely, after the download
	// is checked). The job never trusts it: it recomputes the owners from the card at job time and refuses (nothing changed) when a record cannot be read.
	// An owner that is not in this list (the queue-time question missed it, or it appeared since) is not refused: the JOB asks about the whole set
	// (ConfirmRequest::replaceApps) after the download and its checks and before anything is extracted. Empty = nobody was asked yet.
	std::vector<ReplaceTarget> replaces;
	// Install / Update (Increment 19 review): what the apps on the card (and the ones still in line) are called, copied at queue time, so a question or a result the JOB words
	// about an app it found at job time ("Replace WiiMC?", "..., replaced WiiMC") shows the name and not the record's slug. Names only; nothing is decided from it.
	std::vector<ReplaceTarget> names;
	uint32_t confirmedFlags = 0;    // the warnings the user confirmed before the job was queued (install::kFlagNand | kFlagDeprecated | kFlagConsole, Messages.h)
	DeleteScope deleteScope = DeleteScope::OnlyInstalled;
	// Delete only (Increment 12; copied at queue time, re-checked by the job against the card):
	//   deleteDir    the app folder the user was shown, a name under apps/ (the manifest must still list it; for a delete with no record it IS
	//                the folder that goes);
	//   deleteWhole  the user confirmed the whole-folder warning for an app OpenShop has no record of. Only then may a missing record lead to
	//                removing a whole folder; a record that exists wins (the job then removes only what it lists) - except while some app records on the
	//                device cannot be read: then this is the only delete allowed, the app's own folder apps/<slug> as a whole (user decision 2026-12-02).
	//   deleteEverythingDirs  the folder names (under apps/) the scope dialog offered "Everything" for. At job time "Everything" is applied to those
	//                folders only (and only if they still qualify): a folder an Update added between the dialog and the job gets "only what installed".
	//                Empty = nothing was offered.
	std::string deleteDir;
	bool deleteWhole = false;
	std::vector<std::string> deleteEverythingDirs;
	// Cleanup: targetRoot and device only. Sleep (dev): how long, whether the last stretch counts as a commit, whether it fails.
	uint32_t sleepMs = 3000;
	bool sleepCommit = false;
	bool sleepFail = false;
	uint8_t sleepFailKind = 0; // dev: 0 plain, 1 journal restart text, 2 journal unreadable text, 3 interrupted, 4 commit failed
	bool sleepAsk = false; // dev (devjobask=): ask a made-up undeclared-folder question first, through the same gate the Installer uses
	bool sleepStages = false; // dev (devjobslug=): act out an install: Downloading, Verifying, Extracting, Finalizing (progress for the first and third)
};

// Shared between the main thread and the one worker task that runs the job. 32-bit atomics only (the Wii is 32-bit PowerPC).
// Cancel and "in commit" are ONE atomic so that they exclude each other: a job that has begun to commit can no longer be
// cancelled, and a cancelled job can no longer begin to commit.
class ProgressCell {
public:
	// ---- worker side ----
	void setStage(Stage s) { stage_.store(static_cast<uint8_t>(s), std::memory_order_relaxed); }
	void setProgress(uint64_t done, uint64_t total) {
		done_.store(sat(done), std::memory_order_relaxed);
		total_.store(sat(total), std::memory_order_relaxed);
	}
	bool cancelled() const { return phase_.load(std::memory_order_acquire) == kCancelled; }
	// The question channel (Increment 10). The worker publishes ONE request, then polls confirmAnswer() (and cancelled()) every few
	// milliseconds; it never blocks the main thread and holds no lock. The request is written before the release store that publishes it
	// and is never touched again, so the main thread may read it (after an acquire load saw it pending) without a mutex.
	enum class Answer : uint8_t { None, Yes, No };
	void requestConfirmation(ConfirmRequest r) {
		req_ = std::move(r);
		gate_.store(kAsk, std::memory_order_release);
	}
	Answer confirmAnswer() const {
		const int g = gate_.load(std::memory_order_acquire);
		return g == kYes ? Answer::Yes : g == kNo ? Answer::No : Answer::None;
	}
	// Call just before the first change outside staging. False: the job was cancelled first, so do not commit.
	bool enterCommit() {
		int expect = kRunning;
		return phase_.compare_exchange_strong(expect, kCommit, std::memory_order_acq_rel) || expect == kCommit;
	}
	// The task wrapper calls this when the runner has RETURNED (whatever it returned). From then on requestCancel() fails: a result
	// that is already decided cannot be cancelled afterwards. A cancelled or committing cell keeps its phase.
	void markFinished() {
		int expect = kRunning;
		phase_.compare_exchange_strong(expect, kFinished, std::memory_order_acq_rel);
	}
	// ---- main thread side ----
	Stage stage() const { return static_cast<Stage>(stage_.load(std::memory_order_relaxed)); }
	uint64_t done() const { return done_.load(std::memory_order_relaxed); }
	uint64_t total() const { return total_.load(std::memory_order_relaxed); }
	bool inCommit() const { return phase_.load(std::memory_order_acquire) == kCommit; }
	bool finished() const { return phase_.load(std::memory_order_acquire) == kFinished; }
	// The request while the worker waits for an answer (null before it asks and after it was answered). Main thread.
	const ConfirmRequest* confirmation() const { return gate_.load(std::memory_order_acquire) == kAsk ? &req_ : nullptr; }
	// Answers a pending question. False when none is pending (not asked yet, or already answered).
	bool answerConfirmation(bool yes) {
		int expect = kAsk;
		return gate_.compare_exchange_strong(expect, yes ? kYes : kNo, std::memory_order_acq_rel);
	}
	// True when the flag is set now or was set before. False when the job is committing (enterCommit won) or its runner has already
	// returned (markFinished): in both cases the job will end with the result it has.
	bool requestCancel() {
		int expect = kRunning;
		return phase_.compare_exchange_strong(expect, kCancelled, std::memory_order_acq_rel) || expect == kCancelled;
	}

private:
	static uint32_t sat(uint64_t v) { return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(v); }
	enum : int { kRunning = 0, kCancelled = 1, kCommit = 2, kFinished = 3 };
	enum : int { kNone = 0, kAsk = 1, kYes = 2, kNo = 3 };
	std::atomic<int> gate_{kNone};
	ConfirmRequest req_; // written by the worker before gate_ becomes kAsk, read by the main thread only while it is kAsk
	std::atomic<uint8_t> stage_{static_cast<uint8_t>(Stage::Waiting)};
	std::atomic<uint32_t> done_{0}, total_{0};
	std::atomic<int> phase_{kRunning};
};

struct JobEntry {
	JobId id = 0;
	JobKind kind = JobKind::Sleep;
	JobSpec spec;
	JobState state = JobState::Queued;
	std::string error; // Failed: UI-ready text
	std::string summary; // Failed: the one-line version ("download damaged"), what Downloads' row shows after "Failed: " (Messages.h)
	std::string dir; // Done: the installed app folder (TaskOutcome::dir)
	std::vector<ReplaceTarget> replaced; // Done (Increment 19): the apps this job removed to make room (TaskOutcome::replaced)
	bool cardMaybeChanged = false; // Failed: the card may not be settled (TaskOutcome::cardMaybeChanged)
	std::shared_ptr<ProgressCell> cell;
	Stage stage = Stage::Waiting; // the stage syncRunning read ONCE this frame; `state` was derived from it (the snapshot shows this, never a second read of the cell)
	bool running = false; // handed to the worker and not finished yet (a cancelled running job stays here until the worker is done)
};

constexpr size_t kHistoryMax = 20;

class JobQueue {
public:
	// Adds a Queued job at the tail. Never returns 0.
	JobId add(JobKind kind, JobSpec spec);

	// The head of the line, when nothing is running and it is Queued; null otherwise. Does not change anything.
	const JobEntry* nextToStart() const;
	// Marks `id` (the one nextToStart returned) as running. Its state follows the stage it reports (update). False for any other id.
	bool markStarted(JobId id);
	// Copies the stage the running job reports into its state (unless it was cancelled).
	void syncRunning();
	// The worker finished `id` with `outcome` (Done, Failed or Cancelled). A job that was cancelled meanwhile stays Cancelled whatever
	// the worker says. User jobs that end Done or Failed go to the history; every finished job leaves the line. False for an unknown id.
	// A Delete that ends Done also drops the OLDER Failed Delete entries of the same app (same slug, or same folder when there is no slug) from the
	// history: their reasons are stale (Increment 13 review L3).
	bool finish(JobId id, JobState outcome, const std::string& error, bool cardMaybeChanged = false, const std::string& dir = {},
	            const std::string& summary = {}, const std::string& version = {}, uint64_t archiveSize = 0,
	            const std::vector<ReplaceTarget>& replaced = {});

	// Queued: removed, no history entry, true. Running and not committing: flagged (the worker notices within a chunk), state
	// Cancelled now, the entry stays until finish() (so the next job waits for it), true. Running in commit, already cancelled,
	// finished or unknown: false.
	bool cancel(JobId id);
	// Cancel every queued job and request cancel of the running one; returns true if a running job could not be cancelled
	// (it is committing). Used at shutdown.
	bool cancelAll();
	// A Queued job or a history entry. A running job is cancelled instead (false here).
	bool remove(JobId id);
	// A Failed history entry: queues a new job of the same kind with `spec` (the caller re-resolved it) and drops the old entry.
	// 0 if `id` is not a Failed history entry.
	JobId retry(JobId id, JobSpec spec);
	void clearFinished();

	// ---- queries ----
	const JobEntry* find(JobId id) const;           // line or history
	const std::deque<JobEntry>& line() const { return line_; }       // running first, then Queued, in order
	const std::deque<JobEntry>& history() const { return history_; } // newest first
	const JobEntry* running() const;                 // the job handed to the worker (even if cancelled), or null
	// running + queued, all kinds / user kinds only (what the top-bar badge counts).
	size_t activeCount() const { return line_.size(); }
	size_t userActiveCount() const;
	// USER jobs only (user decision 2026-11-27, review M1): 0 = the first user job (running or next), 1 = one behind it, ...; an
	// internal job (Cleanup, Scan) ahead of it does not count, so a user job queued behind Cleanup is position 0 / "next". -1 for an
	// internal job and when `id` is not in the line.
	int position(JobId id) const;
	// The first Queued USER job (not the running one, never an internal one), or 0.
	JobId nextQueued() const;
	// True while anything but a Cleanup or Scan job is queued or running. Backs AppsDeviceSetting's busy guard (user decision 2026-11-25):
	// the apps device cannot be switched under a job. Cleanup works on every mounted root regardless of the setting, so it does not
	// count.
	// Scan does not count either (Increment 11, the reviewer's view from the Increment 7 review): the refusal text "Finish or cancel
	// downloads first" would show with nothing to cancel. A switch while a scan runs is safe because the scan's result carries the
	// AppsDeviceSetting::epoch() it started under and App drops it when the epoch has moved on (and cancels the stale scan).
	bool busy() const;

private:
	JobId nextId_ = 1;
	std::deque<JobEntry> line_, history_;
	void pushHistory(JobEntry e);
};

} // namespace install
