// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::Jobs (M3 Increment 7): the job system App owns. It outlives every screen and every Refresh (resetTo and
// refreshCatalog() never touch it), so, like everything that outlives a screen (net/Worker.h), it holds NO AppEntry*, AppEntry&,
// Catalog* or Screen: a JobSpec is a plain-value copy and apps are named by slug; the UI re-resolves them with catalog.find().
//
// THREADING (the Threading rule)
//   main thread   every public member except where noted. Owns the JobQueue (all job state), starts the head of the line when
//                 idle, and in update() (once per frame, right after net::Worker::drainResults()) applies what the worker
//                 reported and builds the snapshot. It never waits for the worker, never does file I/O, never takes a lock for
//                 longer than a vector swap: update() is O(jobs).
//   install worker  (InstallWorker.h) runs one job at a time, DISK work only, in the task update() handed it. It talks back
//                 through (1) the job's ProgressCell, 32-bit atomics: stage, bytes, and the cancel / in-commit phase; and (2) ONE
//                 mutex-protected vector of finished results, which update() swaps out. The mutex also guards the set of staging
//                 dirs claimed by live jobs (what Cleanup must not touch). No other shared state.
//   net worker    Increment 8 submits the download there; this file opens no sockets.
// SNAPSHOT: update() rebuilds `snapshot()`, a plain value (strings, ints), from the queue and the progress cells. The UI reads only
// that, so no screen touches a cell, an entry or a lock. Valid until the next update().
//
// RUNNERS: what a job kind DOES lives in a Runner: a function run on the install worker. Increment 7 provides Cleanup and the dev
// Sleep; Increments 8 and 8a install the Install/Update runner (download hand-off, verify, extract, commit), 12 Delete, 11 Scan (ScanRunner.h).
// A kind without a runner fails at start with "not available yet". Before an Install, Update or Delete runner runs, the wrapper
// checks that no journal is present on the job's root (an interrupted job must be recovered first; writeStartJournal would
// overwrite it) and fails the job with the reason otherwise.
//
// RUNNER CONTRACTS (what Increments 8, 8a and 12 must keep)
//   * Commit. A runner that changes ANYTHING outside its staging dir (the first rename into apps/, a manifest, the journal's commit
//     phase, a delete) must have called ctx.cell.enterCommit() first, and must give up when that returns false (the job was
//     cancelled before). Once the runner has returned, the task wrapper marks the cell finished (ProgressCell::markFinished): from
//     then on cancel() is refused and the job ends with the runner's own result. A runner that returns Done without having called
//     enterCommit() must not have changed anything outside staging (a cancel that arrived before the return turns the job into
//     Cancelled whatever the runner says, so the books would say "cancelled" about a job that did change the card).
//   * Staging claim. A job that creates <root>/apps/OpenShop/staging/<id> claims it with ctx.claimStaging(root, id) BEFORE the dir
//     exists (and before the start journal is written); the claim ends when the runner returns. The Cleanup job (cleanStaging with
//     the claims of that root as CleanGuard::activeJobIds) never touches a claimed dir. The Install job (Increments 8/8a) is the
//     RUNNING HEAD of the FIFO for its whole life, including the net-worker download phase: it claims its dir and keeps the
//     journal check for as long as it runs, so a Cleanup job can never run concurrently on the install worker. The claim is the
//     second line of defence (and what the probe `claimprobe=1` exercises on the device): ctx.cleanup() runs the Cleanup routine
//     inside a runner, while that runner holds a claim.
//   * Questions (Increment 10). A runner may PAUSE for the user after it has validated its input and before it changes anything outside
//     staging: ProgressCell::requestConfirmation(request), Stage::Confirming (state AwaitingConfirmation), then poll confirmAnswer() and
//     cancelled() on its own thread (SDL_Delay between polls; the main thread never waits). It stays the RUNNING HEAD with its staging
//     claim, its start journal and its scrub guard the whole time, so Cleanup cannot run and nothing is half-written; a cancel (the
//     user's or the shutdown's) ends the pause like any other. App raises the dialog from JobView::confirmPending and answers through
//     Jobs::answerConfirmation. A runner must not call enterCommit() before the answer.
//   * add() refuses (returns 0) once the job system is not running (never started, start() failed, or shutting down). Callers
//     (Increments 8, 9, 12) answer with "not available" and queue nothing.
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/FileUtil.h"
#include "install/InstallWorker.h"
#include "install/JobQueue.h"

namespace install {

// What a runner reports. Done, Failed (with a UI-ready text) or Cancelled.
struct TaskOutcome {
	JobState state = JobState::Done;
	std::string error;
	// Failed only: the card may be in a state recovery has yet to settle (an install that was interrupted and could not be undone, a
	// journal an earlier install left behind, a runner that threw). The UI then never says "Nothing was changed on your SD card."
	// (Increment 9 review 2026-11-28: a field, not a comparison of texts).
	bool cardMaybeChanged = false;
	// Done only (Increment 9a review): the app folder the install created or updated under <device>/apps (the manifest's first dir),
	// "" when unknown (dev Sleep jobs, a Delete). The toast names it.
	std::string dir = {};
	// Failed only: the one-line reason Downloads' row shows ("download damaged"); "" falls back to the generic one. See Messages.h.
	std::string summary = {};
	// Done only (Increment 13 review round 2, M1): download facts the job learned from the shop's current catalog (stale-catalog refresh) and
	// actually installed. "" / 0 = the job used the facts it was queued with. JobQueue::finish overwrites the entry's spec.version / archiveSize,
	// so JobView, the toasts and the index (applyFinishedJobs) all name the version that is really on the card.
	std::string version = {};
	uint64_t archiveSize = 0;
	// Done only (Increment 19): the installed apps this job removed completely to use their folders. JobView, the toasts and the index name them.
	std::vector<ReplaceTarget> replaced = {};
};

// What a runner may use. Worker thread only.
struct RunCtx {
	ProgressCell& cell;
	JobId id = 0;
	// Marks <root>/apps/OpenShop/staging/<jobDirId> as the dir of a live job, so the Cleanup job leaves it alone (released when the
	// runner returns). Claim BEFORE creating the dir (and before the start journal is written).
	std::function<void(const std::string& root, int64_t jobDirId)> claimStaging;
	// Runs the Cleanup routine (the one the Cleanup job runs: cleanStaging with the claims of `root` as active ids, polling this job's
	// cancel flag) right now, inside this runner. Dev probe and tests; a normal runner never needs it.
	std::function<TaskOutcome(const std::string& root, const std::string& device)> cleanup;
	// True once the app is shutting down (Jobs::beginShutdown). A runner in its commit phase cannot be cancelled, so a long one (Delete's whole-folder
	// removal, Increment 12 review L2) polls this and stops at a safe point instead of making the exit wait for the end of the work.
	std::function<bool()> shuttingDown;
};
using Runner = std::function<TaskOutcome(const JobSpec&, RunCtx&)>;

struct JobView {
	JobId id = 0;
	JobKind kind = JobKind::Sleep;
	JobState state = JobState::Queued;
	std::string slug, name, version;
	std::string dir;        // Done: the real folder under apps/ ("" when unknown); the toasts name it
	std::vector<ReplaceTarget> replaced; // Done (Increment 19): the apps this job removed completely to make room; the toasts, Downloads and the index name them
	std::string deleteDir;  // Delete jobs: the folder the user asked about (JobSpec::deleteDir): how the index finds the entry of a delete that has no slug
	std::string device;     // "sd" | "usb" the job acts on ("" for the dev Sleep jobs); the toasts name it
	Stage stageId = Stage::Waiting; // the raw stage a running job reports (Waiting while Queued or finished)
	const char* stage = ""; // UI-ready label of what the worker reports ("" while Queued or finished)
	std::string error;      // Failed
	std::string summary;    // Failed: one line ("download damaged"); the full reason is `error`
	bool cardMaybeChanged = false; // Failed: see TaskOutcome
	uint64_t done = 0, total = 0;
	uint64_t archiveSize = 0; // the catalog's download size, copied at queue time (0 for Delete and dev jobs): "6.0 MB · waiting" on Downloads
	bool inCommit = false;  // cannot be cancelled now
	int position = -1;      // USER jobs only: 0 = the first user job (running or next, whatever Cleanup does ahead of it), -1 for
	                        // internal jobs and in the history
	bool internal = false;  // Cleanup / Scan: the UI does not list these
	bool cancelling = false; // cancelled, the worker has not stopped yet
	// AwaitingConfirmation with the question still open (Increment 10): a COPY of the worker's request. `pending` goes false the moment
	// the user answers (before the worker moves on), so App never raises the same question twice.
	bool confirmPending = false;
	ConfirmRequest confirm;
};
struct JobSnapshot {
	std::vector<JobView> line;    // running first, then queued
	std::vector<JobView> history; // newest first, at most kHistoryMax
	size_t active = 0;            // running + queued, user jobs only (the top-bar badge)
	JobId next = 0;               // the first queued USER job
	bool busy = false;
	uint32_t seq = 0;             // bumped on every rebuild
};

// "" when nothing blocks a job from starting on `root`: the journal is cleanly missing (lstat ENOENT on ".journal" and its
// backup). Otherwise the reason, UI-ready: the restart text for a readable journal that recovery has not dealt with yet, a
// different text (what to remove, or to use the other device) for one that is corrupt, foreign, unreadable or only a backup.
// Does disk I/O: worker thread (or a test) only.
std::string journalBlocker(const std::string& root, const std::string& device, const FileOps& ops = {});

class Jobs {
public:
	struct Config {
		std::vector<std::string> removeRoots; // FileUtil::removeTree's roots (platform::storageRoots() in the app)
		size_t stackBytes = 64 * 1024;
		bool measureStack = false;            // perf=1: log the worker's stack high-water at exit
		bool logProgress = false;             // log progress lines of running jobs (from the snapshot, ~1/s)
		FileOps fileOps;                      // tests
		std::function<uint32_t()> nowMs;      // default SDL_GetTicks
		uint32_t commitWaitMs = 30000;        // shutdown waits this long for a job that is committing
		uint32_t exitWaitMs = 1500;           // ... and this long for one that is not (it stops within a chunk)
	};

	Jobs();
	~Jobs(); // shutdown() if it was not called

	bool start(const Config& cfg);
	bool running() const { return started_; }
	// Phase 1 of shutdown, does not wait: refuses new jobs, drops queued ones, requests cancel of the running one (unless it is
	// committing) and asks the worker to stop. App's pending-quit state calls it, then asks the net worker to cancel, so the
	// waits overlap. Idempotent.
	void beginShutdown();
	// Phase 2, non-blocking, once per frame while the app is leaving (App's pending-quit state, Increment 16): calls beginShutdown() if
	// that has not happened, then checks the install worker. Stopped = it exited and was joined. Detached = it did not stop within the
	// budget (commitWaitMs while committing, exitWaitMs otherwise, from beginShutdown) and was given up on (logged; the journal makes a cut
	// commit recoverable). Waiting = keep drawing and ask again. After Stopped / Detached the answer stays the same. Main thread.
	enum class StopState { Waiting, Stopped, Detached };
	StopState pollShutdown();
	// True when pollShutdown() gave up on the worker: it may still write, so nothing may be unmounted or torn down under it.
	bool detachedWorker() const { return detached_; }
	// The running job is in a commit phase (it cannot be cancelled, so a shutdown waits for it). False once the system stopped.
	bool committingNow() const;
	// beginShutdown(), then pollShutdown() until it is no longer Waiting (blocks the calling thread: tests, and App::shutdown as a
	// last resort when the main loop ended without the pending-quit state). Main thread.
	void shutdown();

	// ---- the pipeline driver ----
	void update(); // once per frame

	// ---- queue (main thread) ----
	// 0 = refused: the job system is not running (never started, start() failed, or shutting down); nothing was queued, so busy()
	// cannot get stuck. Callers show "not available". Adding a USER job while a Cleanup job is running requests that Cleanup's
	// cancel (it is retried at the next start), so a user's job never waits behind housekeeping.
	JobId add(JobKind kind, JobSpec spec);
	// Dev: like add(), but `r` runs this one job instead of the kind's registered runner (the claim probe; tests).
	JobId addWithRunner(JobKind kind, JobSpec spec, Runner r);
	// Internal housekeeping: removes abandoned staging dirs under <root>/apps/OpenShop/staging (cleanStaging with its guard).
	// Queued per mounted root at start-up after recovery, never for a root whose recovery was LeftAlone or Failed.
	JobId queueCleanup(const std::string& root, const std::string& device);
	// Internal: the installed-apps scan of the apps device (Increment 11). `epoch` is AppsDeviceSetting::epoch() now; the result (ScanRunner.h)
	// carries it so a result that outlived a device switch is dropped. Scan jobs do not count for busy(). 0 when the system is not running.
	JobId queueScan(const std::string& root, const std::string& device, uint32_t epoch, bool refresh = false);
	// Cancels every queued and running Scan job (a device switch: their result is of no use). Returns how many were asked.
	// `refresh`: a quiet re-scan (Increment 12), queued after a finished Install / Update / Delete so the index's per-app Delete facts are fresh.
	int cancelScans();
	bool cancel(JobId id) { return q_.cancel(id); }
	bool remove(JobId id) { return q_.remove(id); }
	// Answers the open question of AwaitingConfirmation job `id` (Increment 10): yes continues (the worker unpacks and commits), no ends the
	// job as Cancelled (the worker removes its staging and the start journal). False when that job has no open question. Never blocks.
	bool answerConfirmation(JobId id, bool yes);
	JobId retry(JobId id, JobSpec spec); // 0 when `id` is not a Failed history entry or the job system is not running
	// add(), and only when that queued a job (not 0) the history entry `replaces` (Downloads' Retry of a failed Delete, Increment 13 review L6) leaves the
	// history. A refused add leaves it alone. Returns the new id or 0.
	JobId addReplacing(JobKind kind, JobSpec spec, JobId replaces);
	void clearFinished() { q_.clearFinished(); }
	// The sum of: any queued or running job but Cleanup. Backs AppsDeviceSetting::setBusy (user decision 2026-11-25).
	// False when the system is not running (see add()).
	bool busy() const { return started_ && !stopping_ && q_.busy(); }
	const JobQueue& queue() const { return q_; }
	const JobSnapshot& snapshot() const { return snap_; }
	void setRunner(JobKind kind, Runner r);

	// Dev: queues `n` Sleep jobs; the last fails when `failLast`. `commit` makes the second half of each count as the commit phase. A
	// non-empty `appSlug` (devjobslug=) gives the LAST job that app's slug and name `appName` and makes it walk through the install stages
	// (stage and progress as a real install reports them), so the app's Detail screen shows every state with no network.
	// `failKind` (devjobfailkind=) picks the failure text of the last job: "" = "Dev job failed on purpose.", "restart", "unreadable"
	// (the journal-blocker texts), "interrupted", "commit" (the Installer's texts); all but "commit" leave cardMaybeChanged set.
	// `failFirst` (devjobfailfirst=): the FIRST job fails too (Downloads shows a failure while the others still run).
	// `askLast` (devjobask=): the LAST job asks an undeclared-folder question when it starts and waits for the answer (AwaitingConfirmation).
	void queueDevSleeps(int n, uint32_t ms, bool failLast, bool commit, const std::string& root, const std::string& appSlug = {},
	                    const std::string& appName = {}, const std::string& failKind = {}, bool failFirst = false, bool askLast = false);

	size_t stackHighWater() const { return worker_.stackHighWater(); } // valid after shutdown() with measureStack

private:
	struct Shared;
	void buildSnapshot();
	void startHead();
	void applyResults();
	void logProgress();
	JobView view(const JobEntry& e) const;

	JobQueue q_;
	JobSnapshot snap_;
	Config cfg_;
	InstallWorker worker_;
	std::shared_ptr<Shared> shared_;
	std::map<JobKind, Runner> runners_;
	std::function<TaskOutcome(const JobSpec&, ProgressCell&)> cleanFn_; // the Cleanup routine (owns refs only; safe for a detached worker)
	std::map<JobId, Runner> jobRunners_; // addWithRunner overrides, consumed when the job starts
	bool started_ = false, stopping_ = false;
	uint32_t shutdownT0_ = 0;
	bool stuckAtShutdown_ = false;
	bool detached_ = false;
	bool sawCommit_ = false, commitEnded_ = false; // pollShutdown: a commit was seen, and then ended (the short budget restarts from commitEndMs_)
	uint32_t commitEndMs_ = 0;
	uint32_t lastLogMs_ = 0;
	std::map<JobId, JobState> logged_; // last state logged per job (transitions only)
};

} // namespace install
