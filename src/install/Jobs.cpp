// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/Jobs.h"

#include <algorithm>
#include <exception>

#include <SDL_mutex.h>
#include <SDL_timer.h>

#include "core/Log.h"
#include "core/PerfPhase.h"
#include "install/Journal.h"
#include "install/Messages.h"
#include "install/Recovery.h"

namespace install {

namespace {
struct Lock {
	// `label`: the main thread's wait for this lock is timed under that name in perf=1 (PerfPhase.h; a worker thread is never measured).
	explicit Lock(SDL_mutex* m, const char* label = nullptr) : m_(m) {
		perfphase::LockWait wait(label ? label : "");
		SDL_LockMutex(m_);
		if (label) wait.acquired();
	}
	~Lock() { SDL_UnlockMutex(m_); }
	Lock(const Lock&) = delete;
	Lock& operator=(const Lock&) = delete;
	SDL_mutex* m_;
};

constexpr uint32_t kSleepChunkMs = 50; // a Sleep job looks at its cancel flag this often ("within one chunk interval")

bool writesJournal(JobKind k) { return k == JobKind::Install || k == JobKind::Update || k == JobKind::Delete; }
} // namespace

std::string journalBlocker(const std::string& root, const std::string& device, const FileOps& ops) {
	// The two texts live in Messages.h (the UI tells them from other failures).
	static const char* const kRestart = kJournalRestartText;
	static const char* const kUnreadable = kJournalUnreadableText;
	switch (journalState(root, device, ops)) {
	case JournalState::Unreadable: return kUnreadable; // corrupt, unreadable, for another device, or a lone backup: never overwritten
	case JournalState::Readable: return kRestart;      // present and readable
	case JournalState::Clear: break;
	}
	return {};
}

struct Jobs::Shared {
	struct Result {
		JobId id = 0;
		JobState state = JobState::Done;
		std::string error;
		bool cardMaybeChanged = false;
		std::string dir;
		std::string summary;
		std::string version;
		uint64_t archiveSize = 0;
		std::vector<ReplaceTarget> replaced;
	};
	struct Claim {
		JobId owner = 0;
		std::string root;
		int64_t dirId = 0;
	};
	SDL_mutex* mutex = SDL_CreateMutex();
	std::vector<Result> results; // worker -> main
	std::vector<Claim> claims;   // staging dirs of live jobs
	std::atomic<bool> stopping{false}; // set by beginShutdown(): RunCtx::shuttingDown (a runner that is in its commit phase and cannot be cancelled may still stop)
	~Shared() {
		if (mutex) SDL_DestroyMutex(mutex);
	}
};

Jobs::Jobs() = default;
Jobs::~Jobs() { shutdown(); }

bool Jobs::start(const Config& cfg) {
	if (started_) return false;
	stopping_ = false;
	cfg_ = cfg;
	if (!cfg_.nowMs) cfg_.nowMs = [] { return (uint32_t)SDL_GetTicks(); };
	shared_ = std::make_shared<Shared>();
	if (!shared_->mutex) return false;

	// Cleanup: the first real job.
	std::shared_ptr<Shared> sh = shared_;
	const std::vector<std::string> removeRoots = cfg_.removeRoots;
	const FileOps ops = cfg_.fileOps;
	// The Cleanup routine: ONE function, used by the Cleanup job and by RunCtx::cleanup (probe and tests). The guard's active ids are
	// the claims of the job's root at this moment (read under the mutex), and its stop poll is the calling job's cancel flag.
	cleanFn_ = [sh, removeRoots, ops](const JobSpec& s, ProgressCell& cellRef) {
		CleanGuard g;
		g.device = s.device;
		{
			Lock l(sh->mutex);
			for (const Shared::Claim& c : sh->claims)
				if (c.root == s.targetRoot) g.activeJobIds.push_back(c.dirId);
		}
		ProgressCell* cell = &cellRef;
		g.stop = [cell] { return cell->cancelled(); };
		CleanStats st;
		const bool ok = cleanStaging(s.targetRoot, removeRoots, g, ops, &st);
		if (st.stopped) return TaskOutcome{JobState::Cancelled, {}};
		if (st.removed || st.skippedJournal || st.skippedActive || st.failed)
			LOG("cleanup[%s]: removed %d, kept %d (journal %d, active %d), failed %d", s.device.c_str(), st.removed,
			    st.skippedJournal + st.skippedActive, st.skippedJournal, st.skippedActive, st.failed);
		if (!ok) return TaskOutcome{JobState::Failed, "Staging cleanup is incomplete; it is retried at the next start.", false, {}, "cleanup incomplete"};
		return TaskOutcome{};
	};
	const auto cleanFn = cleanFn_;
	runners_[JobKind::Cleanup] = [cleanFn](const JobSpec& s, RunCtx& ctx) {
		ctx.cell.setStage(Stage::Cleaning);
		return cleanFn(s, ctx.cell);
	};
	// The dev Sleep job: chunked, cancellable, optionally "in commit" for its second half, optionally failing.
	runners_[JobKind::Sleep] = [](const JobSpec& s, RunCtx& ctx) {
		ctx.cell.setStage(s.sleepStages ? Stage::Downloading : Stage::Sleeping);
		const uint32_t total = s.sleepMs ? s.sleepMs : 1;
		bool committing = false;
		if (s.sleepAsk) { // like Installer after validation: publish the request, show Confirming, poll the answer (and the cancel flag)
			ConfirmRequest r;
			r.undeclared = {"devfolder"};
			ctx.cell.requestConfirmation(r);
			ctx.cell.setStage(Stage::Confirming);
			for (;;) {
				if (ctx.cell.cancelled()) return TaskOutcome{JobState::Cancelled, {}};
				const ProgressCell::Answer a = ctx.cell.confirmAnswer();
				if (a == ProgressCell::Answer::No) return TaskOutcome{JobState::Cancelled, {}};
				if (a == ProgressCell::Answer::Yes) break;
				SDL_Delay(kSleepChunkMs);
			}
			ctx.cell.setStage(s.sleepStages ? Stage::Downloading : Stage::Sleeping);
		}
		for (uint32_t t = 0; t < total;) {
			if (ctx.cell.cancelled()) return TaskOutcome{JobState::Cancelled, {}};
			if (s.sleepCommit && !committing && t >= total / 2) {
				if (!ctx.cell.enterCommit()) return TaskOutcome{JobState::Cancelled, {}};
				committing = true;
				if (!s.sleepStages) ctx.cell.setStage(Stage::Committing);
			}
			const uint32_t step = std::min(kSleepChunkMs, total - t);
			SDL_Delay(step); // yields the CPU between chunks
			t += step;
			if (s.sleepStages) {
				// 0-40 % downloading (an 11 MB archive), 40-55 % checking, 55-85 % unpacking (34 MB), then finishing.
				const uint64_t pct = (uint64_t)t * 100 / total;
				constexpr uint64_t kMB = 1024 * 1024;
				if (pct < 40) {
					ctx.cell.setStage(Stage::Downloading);
					ctx.cell.setProgress(11 * kMB * pct / 40, 11 * kMB);
				} else if (pct < 55) {
					ctx.cell.setStage(Stage::Verifying);
				} else if (pct < 85) {
					ctx.cell.setStage(Stage::Extracting);
					ctx.cell.setProgress(34 * kMB * (pct - 55) / 30, 34 * kMB);
				} else {
					ctx.cell.setStage(Stage::Finalizing);
				}
			} else {
				ctx.cell.setProgress(t, total);
			}
		}
		if (s.sleepFail) {
			switch (s.sleepFailKind) {
			case 1: return TaskOutcome{JobState::Failed, kJournalRestartText, true, {}, journalBlockerSummary(kJournalRestartText)};
			case 2: return TaskOutcome{JobState::Failed, kJournalUnreadableText, true, {}, journalBlockerSummary(kJournalUnreadableText)};
			case 3: return TaskOutcome{JobState::Failed, installErrorText(InstallError::Interrupted), true, {}, installErrorSummary(InstallError::Interrupted)};
			case 4: return TaskOutcome{JobState::Failed, installErrorText(InstallError::CommitFailed, Device::Sd), false, {}, installErrorSummary(InstallError::CommitFailed)};
			default: break;
			}
			return TaskOutcome{JobState::Failed, "Dev job failed on purpose.", false, {}, "dev job failed on purpose"};
		}
		return TaskOutcome{};
	};

	InstallWorker::Options wo;
	wo.stackBytes = cfg_.stackBytes;
	wo.measureStack = cfg_.measureStack;
	if (!worker_.start(wo)) return false;
	started_ = true;
	return true;
}

void Jobs::setRunner(JobKind kind, Runner r) { runners_[kind] = std::move(r); }

JobId Jobs::add(JobKind kind, JobSpec spec) {
	if (!started_ || stopping_) return 0;
	// A user's job never waits behind housekeeping: the running Cleanup is asked to stop (it ends Cancelled, leaves any dir it was in
	// partly deleted, and runs again at the next start).
	if (!isInternal(kind))
		if (const JobEntry* r = q_.running(); r && r->kind == JobKind::Cleanup && r->state != JobState::Cancelled) {
			LOG("Cleanup: job %u asked to stop, a user job was queued", r->id);
			q_.cancel(r->id);
		}
	return q_.add(kind, std::move(spec));
}

JobId Jobs::addWithRunner(JobKind kind, JobSpec spec, Runner r) {
	const JobId id = add(kind, std::move(spec));
	if (id && r) jobRunners_[id] = std::move(r);
	return id;
}

bool Jobs::answerConfirmation(JobId id, bool yes) {
	if (!started_ || stopping_) return false;
	const JobEntry* e = q_.find(id);
	if (!e || !e->running || e->state != JobState::AwaitingConfirmation) return false;
	return e->cell->answerConfirmation(yes);
}

JobId Jobs::retry(JobId id, JobSpec spec) {
	if (!started_ || stopping_) return 0;
	return q_.retry(id, std::move(spec));
}

JobId Jobs::addReplacing(JobKind kind, JobSpec spec, JobId replaces) {
	const JobId id = add(kind, std::move(spec));
	if (id && replaces) q_.remove(replaces); // a no-op when "Clear finished" took the entry already
	return id;
}

JobId Jobs::queueCleanup(const std::string& root, const std::string& device) {
	JobSpec s;
	s.name = "Cleanup";
	s.targetRoot = root;
	s.device = device;
	return add(JobKind::Cleanup, std::move(s));
}

JobId Jobs::queueScan(const std::string& root, const std::string& device, uint32_t epoch, bool refresh) {
	JobSpec s;
	s.name = "Scan";
	s.targetRoot = root;
	s.device = device;
	s.scanEpoch = epoch;
	s.scanRefresh = refresh;
	return add(JobKind::Scan, std::move(s));
}

int Jobs::cancelScans() {
	std::vector<JobId> ids;
	for (const JobEntry& e : q_.line())
		if (e.kind == JobKind::Scan && e.state != JobState::Cancelled) ids.push_back(e.id);
	int n = 0;
	for (JobId id : ids) n += q_.cancel(id) ? 1 : 0;
	return n;
}

void Jobs::queueDevSleeps(int n, uint32_t ms, bool failLast, bool commit, const std::string& root, const std::string& appSlug,
                          const std::string& appName, const std::string& failKind, bool failFirst, bool askLast) {
	for (int i = 1; i <= n; i++) {
		JobSpec s;
		s.slug = "devjob" + std::to_string(i);
		s.name = "Dev sleep job " + std::to_string(i);
		if (i == n && !appSlug.empty()) {
			s.slug = appSlug;
			s.name = appName.empty() ? appSlug : appName;
			s.sleepStages = true;
		}
		s.sleepMs = ms;
		s.sleepFail = (failLast && i == n) || (failFirst && i == 1);
		s.sleepFailKind = failKind == "restart" ? 1 : failKind == "unreadable" ? 2 : failKind == "interrupted" ? 3 : failKind == "commit" ? 4 : 0;
		s.sleepCommit = commit;
		s.sleepAsk = askLast && i == n;
		s.targetRoot = root;
		add(JobKind::Sleep, std::move(s));
	}
}

void Jobs::startHead() {
	const JobEntry* n = q_.nextToStart();
	if (!n) return;
	const JobId id = n->id;
	const JobKind kind = n->kind;
	const JobSpec spec = n->spec;
	std::shared_ptr<ProgressCell> cell = n->cell;
	std::shared_ptr<Shared> sh = shared_;
	Runner runner;
	if (auto it = runners_.find(kind); it != runners_.end()) runner = it->second;
	if (auto it = jobRunners_.find(id); it != jobRunners_.end()) runner = std::move(it->second);
	// Overrides of jobs that left the line unstarted (cancelled while queued) are dropped here.
	for (auto it = jobRunners_.begin(); it != jobRunners_.end();)
		it = (it->first == id || !q_.find(it->first)) ? jobRunners_.erase(it) : std::next(it);
	const FileOps ops = cfg_.fileOps;
	const auto cleanFn = cleanFn_;
	if (!worker_.running()) {
		q_.markStarted(id);
		q_.finish(id, JobState::Failed, "The install worker is not running.", false, {}, installErrorSummary(InstallError::Unavailable));
		return;
	}
	auto task = [id, kind, spec, cell, sh, runner, ops, cleanFn] {
		TaskOutcome out;
		RunCtx ctx{*cell, id, [&](const std::string& root, int64_t dirId) {
			Lock l(sh->mutex);
			sh->claims.push_back({id, root, dirId});
		}, [&](const std::string& root, const std::string& device) {
			JobSpec cs;
			cs.name = "Cleanup";
			cs.targetRoot = root;
			cs.device = device;
			return cleanFn(cs, *cell);
		}, [sh] { return sh->stopping.load(std::memory_order_acquire); }};
		bool run = true;
		if (writesJournal(kind)) {
			// An interrupted job's journal must be recovered first: writeStartJournal would overwrite it.
			cell->setStage(Stage::Checking);
			const std::string why = journalBlocker(spec.targetRoot, spec.device, ops);
			// A Delete runs on an UNREADABLE journal (user decision 2026-12-02, round 2): runDelete re-reads it and limits itself to the whole-folder delete of the
			// app's own folder (it never touches the journal or staging). A READABLE one (recovery pending) blocks every kind, Delete included.
			const bool deleteOnDamagedJournal = kind == JobKind::Delete && why == kJournalUnreadableText;
			if (!why.empty() && !deleteOnDamagedJournal) {
				out = TaskOutcome{JobState::Failed, why, true, {}, journalBlockerSummary(why)}; // an earlier install's journal is still waiting for recovery
				run = false;
			}
		}
		if (run) {
			if (cell->cancelled()) out = TaskOutcome{JobState::Cancelled, {}};
			else if (!runner) out = TaskOutcome{JobState::Failed, "This is not available yet.", false, {}, "not available yet"};
			else {
				try {
					out = runner(spec, ctx);
				} catch (const std::exception& e) {
					LOG("job %u: the runner threw: %s", id, e.what());
					out = TaskOutcome{JobState::Failed, "Something went wrong.", true, {}, kSummaryGeneric}; // unknown how far it got
				} catch (...) {
					out = TaskOutcome{JobState::Failed, "Something went wrong.", true, {}, kSummaryGeneric};
				}
			}
		}
		cell->markFinished(); // the result is decided: a cancel that arrives from now on is refused (JobQueue::cancel returns false)
		{
			Lock l(sh->mutex);
			sh->claims.erase(std::remove_if(sh->claims.begin(), sh->claims.end(), [id](const Shared::Claim& c) { return c.owner == id; }),
			                 sh->claims.end());
			sh->results.push_back({id, out.state, out.error, out.cardMaybeChanged, out.dir, out.summary, out.version, out.archiveSize, out.replaced});
		}
	};
	q_.markStarted(id);
	if (!worker_.submit(std::move(task)))
		q_.finish(id, JobState::Failed, "The install worker is not running.", false, {}, installErrorSummary(InstallError::Unavailable));
}

void Jobs::applyResults() {
	std::vector<Shared::Result> got;
	{
		Lock l(shared_->mutex, "jobs results");
		got.swap(shared_->results);
	}
	for (const Shared::Result& r : got) {
		const JobEntry* e = q_.find(r.id);
		const JobKind kind = e ? e->kind : JobKind::Sleep;
		const std::string name = e ? e->spec.name : std::string();
		const bool wasCancelled = e && e->state == JobState::Cancelled;
		q_.finish(r.id, r.state, r.error, r.cardMaybeChanged, r.dir, r.summary, r.version, r.archiveSize, r.replaced);
		const JobState final = wasCancelled ? JobState::Cancelled : r.state;
		// Internal jobs that go well stay quiet (a Cleanup that found nothing is not news).
		if (!(isInternal(kind) && final == JobState::Done))
			LOG("job %u [%s%s%s] %s%s%s", r.id, kindName(kind), name.empty() ? "" : " ", name.c_str(), stateName(final),
			    r.error.empty() || wasCancelled ? "" : ": ", wasCancelled ? "" : r.error.c_str());
		logged_.erase(r.id);
	}
}

JobView Jobs::view(const JobEntry& e) const {
	JobView v;
	v.id = e.id;
	v.kind = e.kind;
	v.state = e.state;
	v.slug = e.spec.slug;
	v.name = e.spec.name;
	v.version = e.spec.version;
	v.device = e.spec.device;
	v.dir = e.dir;
	v.replaced = e.replaced;
	v.archiveSize = e.spec.archiveSize;
	if (e.kind == JobKind::Delete) v.deleteDir = e.spec.deleteDir;
	v.error = e.error;
	v.summary = e.summary;
	v.cardMaybeChanged = e.cardMaybeChanged;
	v.position = q_.position(e.id); // user jobs only; -1 for internal jobs and history entries (not in the line)
	v.internal = isInternal(e.kind);
	if (e.running) {
		v.stageId = e.stage; // the stage syncRunning read for this frame (state came from the same read)
		v.stage = e.state == JobState::Cancelled ? "Cancelling" : stageLabel(v.stageId);
		v.done = e.cell->done();
		v.total = e.cell->total();
		v.inCommit = e.cell->inCommit();
		v.cancelling = e.state == JobState::Cancelled;
		if (e.state == JobState::AwaitingConfirmation)
			if (const ConfirmRequest* r = e.cell->confirmation()) {
				v.confirmPending = true;
				v.confirm = *r;
			}
	}
	return v;
}

void Jobs::buildSnapshot() {
	snap_.line.clear();
	snap_.history.clear();
	for (const JobEntry& e : q_.line()) snap_.line.push_back(view(e));
	for (const JobEntry& e : q_.history()) snap_.history.push_back(view(e));
	snap_.active = q_.userActiveCount();
	snap_.next = q_.nextQueued();
	snap_.busy = q_.busy();
	snap_.seq++;
}

// Progress is logged from the main thread's snapshot only (never from the worker): every state change, and about once a second
// for the running job when logProgress is on.
void Jobs::logProgress() {
	const uint32_t now = cfg_.nowMs();
	for (const JobView& v : snap_.line) {
		if (v.internal) continue;
		auto it = logged_.find(v.id);
		if (it == logged_.end() || it->second != v.state) {
			logged_[v.id] = v.state;
			LOG("job %u [%s%s%s] %s%s%s position %d", v.id, kindName(v.kind), v.name.empty() ? "" : " ", v.name.c_str(), stateName(v.state),
			    v.stage[0] ? " / " : "", v.stage, v.position);
			lastLogMs_ = now;
		} else if (cfg_.logProgress && v.position == 0 && v.total && now - lastLogMs_ >= 1000) {
			LOG("job %u [%s%s%s] %s %llu/%llu (%d%%)%s", v.id, kindName(v.kind), v.name.empty() ? "" : " ", v.name.c_str(), v.stage, (unsigned long long)v.done,
			    (unsigned long long)v.total, (int)(v.done * 100 / v.total), v.inCommit ? " (committing)" : "");
			lastLogMs_ = now;
		}
	}
	if (logged_.size() > snap_.line.size() + 8) { // forget jobs that have left the line
		for (auto it = logged_.begin(); it != logged_.end();) {
			const bool inLine = std::any_of(snap_.line.begin(), snap_.line.end(), [&](const JobView& v) { return v.id == it->first; });
			it = inLine ? std::next(it) : logged_.erase(it);
		}
	}
}

void Jobs::update() {
	if (!started_ || stopping_) return;
	applyResults();
	q_.syncRunning();
	startHead();
	q_.syncRunning();
	buildSnapshot();
	logProgress();
}

void Jobs::beginShutdown() {
	if (!started_ || stopping_) return;
	stopping_ = true;
	if (shared_) shared_->stopping.store(true, std::memory_order_release);
	shutdownT0_ = cfg_.nowMs();
	stuckAtShutdown_ = q_.cancelAll();
	if (stuckAtShutdown_) LOG("shutdown: a job is committing; waiting for it (up to %u s)", cfg_.commitWaitMs / 1000);
	worker_.requestStop();
}

Jobs::StopState Jobs::pollShutdown() {
	if (!started_) return detached_ ? StopState::Detached : StopState::Stopped; // never started, or already settled
	beginShutdown();
	const uint32_t t0 = shutdownT0_;
	if (worker_.exited()) {
		worker_.join();
		if (cfg_.measureStack) LOG("perf: install worker stack: deepest use about %zu of %zu bytes (a lower bound)", worker_.stackHighWater(), worker_.stackBytes());
		LOG("install worker stopped in %u ms", cfg_.nowMs() - t0);
		applyResults(); // settles the books
		started_ = false;
		return StopState::Stopped;
	}
	const JobEntry* r = q_.running();
	const bool committing = r && r->cell->inCommit();
	// A commit that ended while we were waiting (inCommit true -> false) restarts the clock with the short budget: the worker now only has to
	// stop, and it must get its full exitWaitMs from that moment, not whatever is left of the time the commit used up.
	const uint32_t nowT = cfg_.nowMs();
	if (committing) sawCommit_ = true;
	else if (sawCommit_ && !commitEnded_) {
		commitEnded_ = true;
		commitEndMs_ = nowT;
		LOG("shutdown: the commit ended after %u ms; giving the worker %u ms to stop", nowT - t0, cfg_.exitWaitMs);
	}
	const uint32_t from = commitEnded_ && !committing ? commitEndMs_ : t0;
	const uint32_t budget = committing ? cfg_.commitWaitMs : cfg_.exitWaitMs;
	if (nowT - from > budget) {
		// A detached worker keeps running on its own copy of the state and may still LOG after the App has torn down logging
		// (debuglog::closeFile, SDL_Quit): at exit only, PC and DEBUGTOOLS builds, harmless to the card (the journal covers a cut).
		LOG("shutdown: the install worker did not stop within %u ms%s; leaving it (the journal makes a cut commit recoverable)", budget,
		    committing ? " (committing)" : "");
		worker_.detach();
		detached_ = true;
		applyResults(); // a no-op for a detached worker
		started_ = false;
		return StopState::Detached;
	}
	return StopState::Waiting;
}

bool Jobs::committingNow() const {
	if (!started_) return false;
	const JobEntry* r = q_.running();
	return r && r->cell->inCommit();
}

void Jobs::shutdown() {
	if (!started_) return;
	while (pollShutdown() == StopState::Waiting) SDL_Delay(5);
}

} // namespace install
