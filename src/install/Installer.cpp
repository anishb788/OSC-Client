// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/Installer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>

#include <SDL_mutex.h>
#include <SDL_timer.h>

#include "catalog/NetLoader.h"
#include "catalog/OscApi.h"
#include "core/Log.h"
#include "core/NameRules.h"
#include "core/Version.h"
#include "core/PathRoot.h"
#include "install/Commit.h"
#include "install/Journal.h"
#include "install/Manifest.h"
#include "install/Md5Sink.h"
#include "install/RecordIo.h"
#include "install/Rules.h"
#include "install/Uninstall.h"
#include "install/UninstallPlan.h"
#include "install/ZipExtract.h"
#include "net/NetState.h"
#include "net/Worker.h"

namespace install {

namespace {

constexpr uint32_t kWaitSliceMs = 100; // how often the runner looks at cancel, progress and the net job while it waits

#if OPENSHOP_INSTALLER_TESTHOOKS
// Installer::Config::devCommitDelayMs: Commit's onPhase hook is a plain function pointer, so the delay travels in a global (one commit runs at a time).
std::atomic<uint32_t> gDevCommitDelayMs{0};
void devCommitPause(const char* phase) {
	if (std::strcmp(phase, "journal") != 0) return; // the commit journal is written: from here a cut would need recovery, so this is the window to quit in
	const uint32_t ms = gDevCommitDelayMs.load();
	LOG("install: dev commit delay: pausing %u ms inside the commit (journal written, no rename yet)", ms);
	SDL_Delay(ms);
}
#endif

// The copy of the download's result that the net worker hands to the runner (nothing in it points into the job or the sink).
struct DownloadShared {
	struct Mutex {
		SDL_mutex* m = SDL_CreateMutex();
		SDL_cond* c = SDL_CreateCond();
		~Mutex() {
			if (c) SDL_DestroyCond(c);
			if (m) SDL_DestroyMutex(m);
		}
	} sync;
	bool done = false;      // guarded by sync.m
	HttpResult http;
	std::string digest;     // the MD5 of what arrived (32 hex), "" unless the transfer ended ok
	uint64_t bytes = 0;     // body bytes that went through the sink
	bool committed = false; // FileSink renamed download.zip.tmp to download.zip
};

struct Lock {
	explicit Lock(SDL_mutex* m) : m_(m) { SDL_LockMutex(m_); }
	~Lock() { SDL_UnlockMutex(m_); }
	Lock(const Lock&) = delete;
	Lock& operator=(const Lock&) = delete;
	SDL_mutex* m_;
};

TaskOutcome failed(InstallError e, Device d = Device::None, const std::string& name = {}) {
	// Interrupted: a step failed and could not be undone, so the card is settled only after recovery (the next start).
	return {JobState::Failed, installErrorText(e, d, 0, 0, name), e == InstallError::Interrupted, {}, installErrorSummary(e)};
}

uint32_t nowOf(const Installer::Config& c) { return c.nowMs ? c.nowMs() : static_cast<uint32_t>(SDL_GetTicks()); }

// What one download attempt came to.
// Rejected: Worker::submit() returned 0 (the net worker is not running or is stopping), so nothing was sent and the network was not asked.
enum class Attempt { Finished, Vanished, Rejected };

Attempt downloadOnce(const Installer::Config& c, const JobSpec& spec, RunCtx& ctx, const std::string& zipPath,
                     std::shared_ptr<DownloadShared>& sh) {
	// FileSink writes <zipPath>.tmp and commit() renames it; a retry opens (truncates) the tmp again, the previous attempt's sink
	// already removed it.
	auto file = std::make_unique<FileSink>(zipPath);
	file->setFileOps(c.fileOps);
	auto sink = std::make_unique<Md5Sink>(std::move(file), spec.archiveSize);

	HttpRequest req;
	req.url = spec.url;
	req.maxBody = 0;           // unlimited at the client: Md5Sink holds the body to archiveSize
	req.totalTimeoutMs = 0;    // the 10 s idle timer is the bound; archives are long
	req.idleTimeoutMs = 10000;
	req.connectTimeoutMs = 8000;
	req.maxRedirects = 0;      // archive URLs never redirect: a 3xx fails with Redirects and the target is never contacted

	sh = std::make_shared<DownloadShared>();
	std::shared_ptr<DownloadShared> shared = sh;
	auto onDone = [shared](HttpSink& s, const HttpResult& r, net::JobContext&) {
		// Net worker thread, the sink still alive. Commit the file here (a rename), then publish a copy.
		Md5Sink& m = static_cast<Md5Sink&>(s);
		bool committed = false;
		if (r.ok()) committed = static_cast<FileSink&>(m.inner()).commit();
		Lock l(shared->sync.m);
		shared->http = r;
		shared->digest = m.digestHex();
		shared->bytes = m.bytes();
		shared->committed = committed;
		shared->done = true;
		SDL_CondSignal(shared->sync.c);
	};
	const net::JobId nid = c.worker->submit(net::JobClass::Background, "install:" + spec.slug,
	                                        std::make_unique<net::HttpGetJob>(std::move(req), std::move(sink), std::move(onDone)));
	if (nid == 0) return Attempt::Rejected; // not a network result: no retry, and the network state is left alone

	bool cancelSent = false;
	uint32_t cancelAt = 0;
	for (;;) {
		{
			Lock l(sh->sync.m);
			if (!sh->done) SDL_CondWaitTimeout(sh->sync.c, sh->sync.m, kWaitSliceMs);
			if (sh->done) return Attempt::Finished;
		}
		uint64_t rec = 0;
		int64_t tot = -1;
		if (c.worker->progress(nid, rec, tot)) {
			ctx.cell.setProgress(rec, spec.archiveSize);
		} else {
			// The job left the worker without its onDone (the worker stopped and destroyed it). Look once more under the lock: onDone
			// runs before the entry is removed, so a finished job has set `done` already.
			Lock l(sh->sync.m);
			if (sh->done) return Attempt::Finished;
			return Attempt::Vanished;
		}
		if (ctx.cell.cancelled()) {
			if (!cancelSent) {
				cancelSent = true;
				cancelAt = nowOf(c);
				c.worker->cancel(nid);
			} else if (nowOf(c) - cancelAt > c.cancelWaitMs) {
				LOG("install %s: the net worker did not release the cancelled transfer within %u ms", spec.slug.c_str(), c.cancelWaitMs);
				return Attempt::Vanished;
			}
		}
	}
}

// ---- the stale-catalog refresh (user decision 2026-12-03) -----------------------------------------------------------------

NetLoaderConfig cacheConfigOf(const Installer::Config& c) {
	NetLoaderConfig nc;
	nc.baseUrl = c.catalogBaseUrl;
	nc.cacheDir = c.catalogCacheDir;
	nc.appVersion = c.appVersion;
	nc.fileOps = c.fileOps;
	return nc;
}

// What the net worker hands back for the catalog refresh (a copy; nothing in it points into the job or the sink).
struct FreshShared {
	DownloadShared::Mutex sync;
	bool done = false;   // guarded by sync.m
	HttpResult http;
	bool found = false;  // the contents body parsed and held the slug
	FreshApp app;
	bool changed = false; // its url, md5 or size differ from what the job used
	std::string body;     // the contents body, kept only when `changed`: the runner has the SD cache replaced by it once the second download verified (L3)
};

enum class FetchEnd { Got, Cancelled, Failed };

// Fetches /contents once (Catalog class, net worker; the parse and the cache update run there too) and waits for it in slices. `got` is set when
// the slug was found. Install worker thread.
FetchEnd fetchFresh(const Installer::Config& c, RunCtx& ctx, const JobSpec& spec, std::shared_ptr<FreshShared>& out) {
	HttpRequest req;
	req.url = c.catalogBaseUrl + oscapi::kContentsPath;
	req.maxBody = oscapi::kMaxContentsBytes; // the same bound the catalog loader uses: an oversized body is never buffered
	req.totalTimeoutMs = 60000;
	req.headers.emplace_back("Accept", "application/json");
	auto sink = std::make_unique<MemorySink>(req.maxBody);
	out = std::make_shared<FreshShared>();
	std::shared_ptr<FreshShared> shared = out;
	const NetLoaderConfig nc = cacheConfigOf(c); // only its base URL is used here (the parse); the cache is written later, by the runner
	const std::string slug = spec.slug, oldUrl = spec.url, oldMd5 = spec.md5;
	const uint64_t oldSize = spec.archiveSize;
	std::function<std::string(const std::string&)> urlMap;
#if OPENSHOP_INSTALLER_TESTHOOKS
	urlMap = c.freshUrlMap;
#endif
	auto onDone = [shared, hasCache = !nc.cacheDir.empty(), slug, oldUrl, oldMd5, oldSize, urlMap](HttpSink& s, const HttpResult& r, net::JobContext&) {
		// Net worker thread, the sink still alive: parse here (jansson work belongs on this thread, like the catalog loader's), then publish a copy.
		MemorySink& m = static_cast<MemorySink&>(s);
		bool found = false, changed = false;
		FreshApp app;
		std::string body;
		if (r.ok() && m.finishedOk()) {
			{ // the parsed catalog (every app's strings) is gone before anything else is held or written
				Catalog cat;
				const oscapi::ApiError e = oscapi::parseContents(m.body(), cat);
				if (e.ok()) {
					cat.finalize(); // sanitises every text field, like any catalog that reaches the UI
					for (const AppEntry& a : cat.apps)
						if (a.slug == slug) {
							app.slug = a.slug;
							app.version = a.version;
							app.archiveUrl = urlMap ? urlMap(a.archiveUrl) : a.archiveUrl;
							app.archiveMd5 = a.archiveMd5;
							app.archiveSize = a.archiveSize;
							app.uncompressedSize = a.uncompressedSize;
							found = true;
							changed = app.archiveUrl != oldUrl || !sameHex(app.archiveMd5, oldMd5) || app.archiveSize != oldSize;
							break;
						}
				} else {
					LOG("install %s: the shop's catalog could not be read: %s", slug.c_str(), e.message.c_str());
				}
			}
			// The SD cache learns it too, but only once the second download verified (the runner posts it then): the body is handed over, not copied.
			if (changed && hasCache) body = std::move(m.body());
		}
		Lock l(shared->sync.m);
		shared->http = r;
		shared->found = found;
		shared->changed = changed;
		shared->app = std::move(app);
		shared->body = std::move(body);
		shared->done = true;
		SDL_CondSignal(shared->sync.c);
	};
	const net::JobId nid = c.worker->submit(net::JobClass::Catalog, "install-refresh:" + spec.slug,
	                                        std::make_unique<net::HttpGetJob>(std::move(req), std::move(sink), std::move(onDone)));
	if (nid == 0) return FetchEnd::Failed;
	bool cancelSent = false;
	uint32_t cancelAt = 0;
	for (;;) {
		{
			Lock l(shared->sync.m);
			if (!shared->done) SDL_CondWaitTimeout(shared->sync.c, shared->sync.m, kWaitSliceMs);
			if (shared->done) return ctx.cell.cancelled() ? FetchEnd::Cancelled : FetchEnd::Got;
		}
		uint64_t rec = 0;
		int64_t tot = -1;
		if (!c.worker->progress(nid, rec, tot)) {
			Lock l(shared->sync.m);
			if (shared->done) return ctx.cell.cancelled() ? FetchEnd::Cancelled : FetchEnd::Got;
			return ctx.cell.cancelled() ? FetchEnd::Cancelled : FetchEnd::Failed; // the worker stopped and destroyed the job
		}
		if (ctx.cell.cancelled()) {
			if (!cancelSent) {
				cancelSent = true;
				cancelAt = nowOf(c);
				c.worker->cancel(nid);
			} else if (nowOf(c) - cancelAt > c.cancelWaitMs) {
				return FetchEnd::Cancelled;
			}
		}
	}
}

enum class Refresh { Same, Unchanged, Changed, Cancelled, Fail };

// A download did not match the catalog's MD5 or size. Asks the shop's current catalog about this app; on Changed `spec` holds the new download
// facts (url, md5, sizes, version, ...) and the job downloads again (`accepted` holds them for App); Unchanged = the refresh worked, the slug was found and its url/md5/size are the job's own (the caller fails as ListingMismatch);
// Same = no refresh was possible or meaningful (no catalog address, dev badmd5, fetch failed, no entry, new facts not usable or not allowed: the caller fails
// as "damaged"); Fail = the new facts are fine but this device cannot take them (`why` is the outcome, e.g. not enough space).
Refresh refreshAfterMismatch(const Installer::Config& c, RunCtx& ctx, JobSpec& spec, Device device, TaskOutcome& why, std::optional<FreshApp>& accepted,
                             std::string& cacheBody) {
	if (c.catalogBaseUrl.empty() || !c.worker || spec.noRefresh) return Refresh::Same;
	LOG("install %s: the download does not match the catalog; asking the shop for this app's current data", spec.slug.c_str());
	std::shared_ptr<FreshShared> fr;
	switch (fetchFresh(c, ctx, spec, fr)) {
	case FetchEnd::Cancelled: return Refresh::Cancelled;
	case FetchEnd::Failed:
		LOG("install %s: the catalog refresh could not be started", spec.slug.c_str());
		return Refresh::Same;
	case FetchEnd::Got: break;
	}
	HttpResult http;
	bool found, changed;
	FreshApp app;
	std::string body;
	{
		Lock l(fr->sync.m);
		http = fr->http;
		found = fr->found;
		changed = fr->changed;
		app = fr->app;
		body = std::move(fr->body);
	}
	if (!http.ok()) {
		LOG("install %s: the catalog refresh failed (%d, status %d): %s", spec.slug.c_str(), static_cast<int>(http.error), http.status, http.detail.c_str());
		return Refresh::Same;
	}
	if (!found) {
		LOG("install %s: the shop's catalog has no usable entry for it any more", spec.slug.c_str());
		return Refresh::Same;
	}
	if (!changed) {
		LOG("install %s: the shop's data for it is unchanged (md5 %s, %llu bytes); the file does not match the shop's own listing", spec.slug.c_str(), app.archiveMd5.c_str(),
		    (unsigned long long)app.archiveSize);
		return Refresh::Unchanged;
	}
	// The new facts must pass everything a fresh install would: the allowlist (again, here), installRefusal, an apps device, free space.
	JobSpec next = spec;
	next.url = app.archiveUrl;
	next.md5 = app.archiveMd5;
	next.archiveSize = app.archiveSize;
	next.uncompressedSize = app.uncompressedSize;
	if (!app.version.empty()) next.version = app.version;
#if OPENSHOP_INSTALLER_TESTHOOKS
	PreflightEnv env = c.preflight;
#else
	PreflightEnv env;
#endif
	env.net = net::netState(nowOf(c));
	const PreflightResult pf = preflight(next, device, env);
	if (!pf.ok()) {
		LOG("install %s: the shop's new data is not usable: %s", spec.slug.c_str(), pf.message.c_str());
		if (pf.fail == PreflightFail::NoSpace || pf.fail == PreflightFail::DiskUnreadable) {
			why = {JobState::Failed, pf.message, false, {}, pf.summary};
			return Refresh::Fail;
		}
		return Refresh::Same;
	}
	LOG("install %s: catalog changed for %s: md5 %s->%s; downloading again (%llu->%llu bytes%s)", spec.slug.c_str(), spec.slug.c_str(), spec.md5.c_str(),
	    next.md5.c_str(), (unsigned long long)spec.archiveSize, (unsigned long long)next.archiveSize, spec.url == next.url ? "" : ", another URL");
	accepted = std::move(app); // given to App (and the SD cache) only once the second download passes the checks (runInstall; with "Check downloads" off, the size alone)
	cacheBody = std::move(body);
	spec = std::move(next);
	return Refresh::Changed;
}

// Removes the job's staging dir (guarded: only under apps/OpenShop/staging) and then its start-phase journal, so the next job on this
// root is not blocked by journalBlocker. A staging dir that cannot be removed is left for the Cleanup job (a staging dir with no
// journal is abandoned); the journal goes either way.
void scrub(const Installer::Config& c, const std::string& root, int64_t jobDirId) {
	const std::string stage = stagingAbs(root, jobDirId);
	const RemoveResult rr = removeTree(stage, stagingBase(root), c.removeRoots, c.fileOps);
	if (!rr.ok) LOG("install: staging %s was not fully removed (%s); the Cleanup job retries it", stage.c_str(), rr.error.c_str());
	if (!removeJournal(root, c.fileOps)) LOG("install: the start journal under %s could not be removed", root.c_str());
}

// Scrubs on EVERY exit of runInstall from the moment the staging dir is claimed (success, failure, cancel, early return), so no path can
// forget it. Disarmed only by release(): the explicit hand-over to the commit (Increment 8a), after which the commit's own cleanup
// owns staging and the journal.
class ScrubGuard {
public:
	ScrubGuard(const Installer::Config& c, std::string root, int64_t id) : c_(c), root_(std::move(root)), id_(id) {}
	~ScrubGuard() {
		if (armed_) scrub(c_, root_, id_);
	}
	ScrubGuard(const ScrubGuard&) = delete;
	ScrubGuard& operator=(const ScrubGuard&) = delete;
	void release() { armed_ = false; } // Increment 8a: only at the commit hand-over, after enterCommit()
private:
	const Installer::Config& c_;
	std::string root_;
	int64_t id_;
	bool armed_ = true;
};

// ---- extract and commit (Increment 8a) ---------------------------------------------------------------------------------

// What a failed ZipExtract::open / begin / step means to the user.
TaskOutcome zipFailureOutcome(const ZipFailure& f, Device device, uint64_t freeBytes) {
	switch (f.code) {
	case ZipError::Cancelled: return {JobState::Cancelled, {}};
	case ZipError::NoSpace:
		return {JobState::Failed, installErrorText(InstallError::NoSpace, device, f.needed, freeBytes), false, {}, installErrorSummary(InstallError::NoSpace)};
	case ZipError::Io: return failed(InstallError::WriteFailed, device);
	case ZipError::Open:
	case ZipError::Corrupt:
	case ZipError::SizeMismatch: return failed(InstallError::UnreadableArchive);
	case ZipError::NotOwned: return failed(InstallError::FolderOwned); // ownsDir refused: another installed app owns that folder
	default: return failed(InstallError::UnsupportedArchive);           // Forbidden (apps/OpenShop, a system root) and every layout refusal
	}
}

TaskOutcome commitFailureOutcome(const CommitResult& r, Device device) {
	if (r.error == CommitError::OpFailed) return failed(r.journalLeft ? InstallError::Interrupted : InstallError::CommitFailed, device);
	switch (r.error) {
	case CommitError::Exists: return failed(InstallError::FolderExists, device);
	case CommitError::TooMany: return failed(InstallError::TooManyFiles);
	case CommitError::Conflict:
	case CommitError::Unsafe:
	case CommitError::NameRefused: return failed(InstallError::UnsupportedArchive);
	default: return failed(InstallError::CommitFailed, device);
	}
}

enum class Answer { Yes, No, Cancelled };

// Pauses the job for a question (Increment 10) and waits on THIS thread (the install worker). The main thread is never involved in the
// wait: it reads the request from the job's snapshot, shows the dialog and answers through Jobs::answerConfirmation. Cancel (the user's, or
// the shutdown's) ends the wait. The staging claim and the start journal stay held by the caller for the whole time.
Answer waitForAnswer(const Installer::Config& c, RunCtx& ctx, ConfirmRequest req) {
	ctx.cell.setProgress(0, 0);
	ctx.cell.requestConfirmation(std::move(req));
	ctx.cell.setStage(Stage::Confirming); // after the request is published: the state the UI sees never has no question behind it
	for (;;) {
		if (ctx.cell.cancelled()) return Answer::Cancelled;
		switch (ctx.cell.confirmAnswer()) {
		case ProgressCell::Answer::Yes: return Answer::Yes;
		case ProgressCell::Answer::No: return Answer::No;
		case ProgressCell::Answer::None: break;
		}
		SDL_Delay(c.confirmPollMs);
	}
}

// ---- REPLACE (Increment 19) ----------------------------------------------------------------------------------------------------------------
// What an install that needs another installed app's folder does at job time. The user was asked before the job was queued (JobSpec::replaces), but
// the dialog is never trusted: everything is derived again here from the card, and ANY surprise ends the job with nothing changed.

// Nothing found at all (the archive's folders are nobody else's) leaves `needed` false.
struct ReplacePrep {
	bool needed = false;
	std::optional<TaskOutcome> failure;              // set: end the job with this, nothing was changed
	std::vector<CommitInput::Replaced> replaced;     // what Commit moves aside
	std::vector<ReplaceTarget> targets;              // the same apps by slug and name, for the result
	std::vector<std::string> emptyDirs;              // outside folders the old records created: removed after the commit when empty (best effort)
	std::set<std::string> shipped;                   // foldKeyUnicode("apps/<dir>") of the archive's folders that belong to a replaced app
};

std::string replaceNameOf(const std::vector<ReplaceTarget>& agreed, const std::vector<ReplaceTarget>& known, const std::string& slug) {
	for (const std::vector<ReplaceTarget>* list : {&agreed, &known})
		for (const ReplaceTarget& t : *list)
			if (foldKey(t.slug) == foldKey(slug) && !t.name.empty()) return t.name;
	return slug;
}

// Which other installed apps' records claim the archive's app folders: by app (foldKey(slug) -> slug and the archive's folder names it claims), the folders
// themselves (real spelling) and the first claimant of each folder (for the message).
struct Claims {
	std::map<std::string, ReplaceOwner> byApp;     // the apps whose record LISTS a folder of the archive as one of its dirs: the owners, the only apps that can be replaced
	std::map<std::string, ReplaceOwner> fileOnly;  // apps that claim a folder of the archive only through a file inside it or a short alias, and do not list it: refused
	std::vector<std::string> dirs;
	std::map<std::string, std::string> firstOwner; // foldKeyUnicode("apps/<dir>") -> slug
};

Claims claimsOn(const ManifestIndex& ix, const ZipPlan& plan, const std::string& ownSlug) {
	Claims cl;
	for (const ZipPlan::AppDir& ad : plan.appDirs) {
		const std::vector<std::string> who = manifestsClaiming(ix, "apps/" + ad.name, ownSlug);
		if (who.empty()) continue;
		const std::vector<std::string> lists = dirListers(ix, "apps/" + ad.name, ownSlug);
		cl.dirs.push_back(ad.name);
		cl.firstOwner[foldKeyUnicode("apps/" + ad.name)] = who.front();
		for (const std::string& s : who) {
			const bool owns = std::any_of(lists.begin(), lists.end(), [&](const std::string& l) { return foldKey(l) == foldKey(s); });
			ReplaceOwner& o = (owns ? cl.byApp : cl.fileOnly)[foldKey(s)];
			o.slug = s;
			o.shared.push_back(ad.name);
		}
	}
	return cl;
}

// `owners` indexes every record found at the start of the job (before the download's archive was opened): it only decides whether anything is claimed at all.
// Then the records are listed AGAIN, so what is decided is what the card says now. Every claimant the user did not agree to replace (JobSpec::replaces: the
// question before queueing may have missed it, or the owner only appeared since) is asked about HERE, by the job, after the download and its checks and before a
// byte is extracted or anything removed (Cancel and No end the job with nothing changed, like every other question). After an answer everything is read again.
// Disk reads only, besides the question.
ReplacePrep prepareReplace(const Installer::Config& c, const JobSpec& spec, RunCtx& ctx, Device device, const ZipPlan& plan, const ManifestIndex& owners,
                           bool anyUnreadable) {
	ReplacePrep rp;
	const std::string& root = spec.targetRoot;
	{
		const Claims first = claimsOn(owners, plan, spec.slug);
		if (first.byApp.empty() && first.fileOnly.empty()) return rp;
	}
	rp.needed = true;
	auto stop = [&](TaskOutcome o) {
		rp.failure = std::move(o);
		return rp;
	};
	if (anyUnreadable) {
		LOG("install %s: some app records cannot be read, so what other apps share is unknown; nothing is replaced", spec.slug.c_str());
		return stop(failed(InstallError::RecordsUnreadable, device));
	}
	std::vector<ReplaceTarget> agreed = spec.replaces; // the apps the user agreed to replace (before queueing, then at job time)
	std::set<std::string> agreedKeys;
	for (const ReplaceTarget& t : agreed) agreedKeys.insert(foldKey(t.slug));
	ManifestList fresh;
	Claims cl;
	for (int round = 0;; round++) {
		if (ctx.cell.cancelled()) return stop({JobState::Cancelled, {}});
		fresh = listManifests(root, spec.device, c.fileOps);
		if (fresh.truncated || !fresh.corrupt.empty() || !fresh.listed) {
			LOG("install %s: the records changed or cannot all be read now (%zu unreadable%s); nothing is replaced", spec.slug.c_str(), fresh.corrupt.size(),
			    fresh.truncated ? ", too many" : "");
			return stop(failed(InstallError::RecordsUnreadable, device));
		}
		cl = claimsOn(buildManifestIndex(fresh.manifests), plan, spec.slug);
		if (!cl.fileOnly.empty()) { // an app that only keeps a file in a folder this archive ships cannot be replaced for it: the user deletes it first (nothing is asked)
			std::vector<ReplaceOwner> who;
			for (auto& [k, o] : cl.fileOnly) {
				ReplaceOwner ro = o;
				ro.name = replaceNameOf(agreed, spec.names, o.slug);
				who.push_back(std::move(ro));
			}
			LOG("install %s: %s also keeps files in a folder of this archive without owning it; nothing is replaced", spec.slug.c_str(), who.front().slug.c_str());
			return stop({JobState::Failed, replaceFileOnlyText(who, deviceId(device)), false, {}, installErrorSummary(InstallError::ReplaceFileOnly)});
		}
		if (cl.byApp.empty()) { // the claimants went away while we waited: nothing to replace after all
			LOG("install %s: no other app's record claims its folders any more; nothing to replace", spec.slug.c_str());
			rp.needed = false;
			return rp;
		}
		bool missing = false;
		for (const auto& [k, o] : cl.byApp) missing = missing || !agreedKeys.count(k);
		if (!missing) break;
		if (round > 0) { // a claim appeared while the user was answering: not what was asked
			LOG("install %s: apps/ is claimed by an app the user was not asked about; nothing is changed", spec.slug.c_str());
			return stop(failed(InstallError::FolderOwned));
		}
		// Ask about EVERY claimant (the ones agreed before queueing too), ONE question per app, in order (user decision 2026-12-18). The old app's other folders are
		// removed too but not listed. A question is never shown trimmed: when any of them would not fit the dialog, nothing is asked and nothing is changed.
		std::vector<ConfirmRequest> asks;
		for (auto& [k, o] : cl.byApp) {
			ReplaceOwner ro = o;
			ro.name = replaceNameOf(agreed, spec.names, o.slug);
			ConfirmRequest ask;
			ask.replaceApps.push_back(std::move(ro));
			asks.push_back(std::move(ask));
		}
		for (size_t i = 0; i < asks.size(); i++) {
			asks[i].replacePos = i;
			asks[i].replaceCount = asks.size();
			if (!replaceTextFits(replaceConfirmText(spec.name, asks[i].replaceApps[0], device, deviceId(device), true, i, asks.size()))) {
				LOG("install %s: the question about %s would not fit the dialog in full; nothing is asked and nothing is changed", spec.slug.c_str(), asks[i].replaceApps[0].slug.c_str());
				return stop(failed(InstallError::ReplaceTooLong, device));
			}
		}
		LOG("install %s: %zu installed app(s) use the folders of this archive and were not asked about at queue time; asking the user now, once per app", spec.slug.c_str(), asks.size());
		for (ConfirmRequest& ask : asks) {
			switch (waitForAnswer(c, ctx, std::move(ask))) {
			case Answer::Cancelled: return stop({JobState::Cancelled, {}});
			case Answer::No:
				LOG("install %s: the user declined to replace; nothing was changed", spec.slug.c_str());
				return stop({JobState::Cancelled, {}}); // the apps after this one are not asked
			case Answer::Yes: break;
			}
		}
		LOG("install %s: the user agreed to replace them", spec.slug.c_str());
		ctx.cell.setStage(Stage::Extracting);
		for (const auto& [k, o] : cl.byApp)
			if (agreedKeys.insert(k).second) agreed.push_back({o.slug, replaceNameOf(agreed, spec.names, o.slug)});
	}
	LOG("install %s: %zu folder(s) of the archive belong to %zu other installed app(s); checking that they may be replaced", spec.slug.c_str(), cl.dirs.size(),
	    cl.byApp.size());
	std::vector<const Manifest*> olds;
	std::vector<Manifest> others; // every record except the old apps' and this app's own: the third apps
	for (const Manifest& m : fresh.manifests) {
		if (foldKey(m.slug) == foldKey(spec.slug)) continue;
		if (cl.byApp.count(foldKey(m.slug))) olds.push_back(&m);
		else others.push_back(m);
	}
	const ManifestIndex third = buildManifestIndex(others);
	std::vector<Manifest>().swap(others);
	// This app's OWN record (an update) is not among `third`, so the planner cannot see it. If it and an app being replaced both list a folder or an outside file, removing
	// the old app completely would take this app's own files with it: refused, nothing changed.
	for (const Manifest& m : fresh.manifests) {
		if (foldKey(m.slug) != foldKey(spec.slug)) continue;
		const ManifestIndex mine = buildManifestIndex({m});
		for (const Manifest* o : olds) {
			std::string where;
			for (const ManifestDir& d : o->dirs)
				if (where.empty() && !manifestsClaiming(mine, d.path).empty()) where = d.path;
			for (const ManifestFile& f : o->files)
				if (where.empty() && !f.preexisting && !manifestsReferencing(mine, f.path).empty()) where = f.path;
			if (where.empty()) continue;
			LOG("install %s: its own record and %s both list %s; removing %s completely would take this app's files; nothing is changed", spec.slug.c_str(), o->slug.c_str(),
			    where.c_str(), o->slug.c_str());
			return stop(failed(InstallError::ReplaceShared, device, replaceNameOf(agreed, spec.names, o->slug)));
		}
	}
	Ownership own;
	own.known = true;
	own.others = &third;
	// What is at a record's path, the way FAT sees it: "apps/Foo" on record and "apps/foo" on the card are the same folder, so it is not "gone". An exact lookup
	// first (one stat); only when that finds nothing is each folder along the path listed (once per folder) and the names compared folded.
	std::map<std::string, std::vector<std::string>> listings;
	const FsView fsv = [&](const std::string& rel) {
		FileStat st;
		Presence p = presenceOf(root + "/" + rel, c.fileOps, &st);
		if (p == Presence::Absent) {
			std::string real; // the path as the card spells it so far
			size_t at = 0;
			bool found = true;
			while (found && at <= rel.size()) {
				size_t end = rel.find('/', at);
				if (end == std::string::npos) end = rel.size();
				const std::string seg = rel.substr(at, end - at);
				found = false;
				auto it = listings.find(real);
				if (it == listings.end()) {
					std::vector<std::string> names;
					if (!listDir(real.empty() ? root : root + "/" + real, names, c.fileOps)) names.clear();
					it = listings.emplace(real, std::move(names)).first;
				}
				for (const std::string& n : it->second)
					if (foldKeyUnicode(n) == foldKeyUnicode(seg)) {
						real += (real.empty() ? "" : "/") + n;
						found = true;
						break;
					}
				at = end + 1;
			}
			if (found) p = presenceOf(root + "/" + real, c.fileOps, &st);
		}
		switch (p) {
		case Presence::Absent: return PathKind::Absent;
		case Presence::Error: return PathKind::Error;
		case Presence::Present: break;
		}
		return st.isLink ? PathKind::Link : st.isDir ? PathKind::Dir : PathKind::File;
	};
	const auto canRemove = [&](const std::string& rel) { return !deleteGuardFor(root, rel, DeleteOpKind::File).empty(); };
	std::set<std::string> covered; // folders of the archive that the plans below remove, or that the old record lists and are already gone
	for (const Manifest* m : olds) {
		const std::string name = replaceNameOf(agreed, spec.names, m->slug);
		const ReplaceOldPlan pl = planReplaceOld(*m, own, fsv, canRemove);
		if (!pl.ok()) {
			LOG("install %s: %s cannot be removed completely (%s at %s); nothing is changed", spec.slug.c_str(), m->slug.c_str(),
			    pl.block == ReplaceBlock::Unreadable ? "records unknown" : pl.block == ReplaceBlock::Shared ? "shared" : "not a plain folder", pl.path.c_str());
			if (pl.block == ReplaceBlock::Unreadable) return stop(failed(InstallError::RecordsUnreadable, device));
			return stop(failed(pl.block == ReplaceBlock::Shared ? InstallError::ReplaceShared : InstallError::ReplaceBlocked, device, name));
		}
		for (const std::string& d : pl.dirs) covered.insert(foldKeyUnicode(d));
		for (const std::string& d : pl.goneDirs) covered.insert(foldKeyUnicode(d)); // a shipped folder the user already deleted by hand: only the record is parked
		CommitInput::Replaced r;
		r.slug = m->slug;
		r.dirs = pl.dirs;
		r.files = pl.files;
		rp.replaced.push_back(std::move(r));
		rp.targets.push_back({m->slug, name});
		for (const std::string& e : pl.emptyDirs) rp.emptyDirs.push_back(e);
		LOG("install %s: %s will be removed completely: %zu folder(s) (%zu already gone), %zu file(s) outside apps/", spec.slug.c_str(), m->slug.c_str(),
		    pl.dirs.size(), pl.goneDirs.size(), pl.files.size());
	}
	// Every folder of the archive that another record claims must be one of those whole trees: a claim that only lists a file INSIDE a folder, or an
	// alias, is not a folder the old app may be removed from, and the new app's folder would mix with its files.
	for (const std::string& d : cl.dirs) {
		const std::string key = foldKeyUnicode("apps/" + d);
		if (!covered.count(key)) {
			LOG("install %s: apps/%s is claimed by another record but is not one of the folders being removed; nothing is changed", spec.slug.c_str(), d.c_str());
			return stop(failed(InstallError::ReplaceBlocked, device, replaceNameOf(agreed, spec.names, cl.firstOwner[key])));
		}
		rp.shipped.insert(key);
	}
	return rp;
}

// Everything after a verified download: validate (ZipExtract::open), the space re-check against the zip's own declared total, stepped
// extraction on this worker with cancel checks, then the commit hand-over. `guard` is released ONLY at the hand-over.
//
// QUESTIONS (Increment 10): an undeclared top-level folder (one the shop's `subdirectories` hint does not list), or an app folder that is
// already on the card and is not this app's (no manifest of this app, name != slug), pauses the job in AwaitingConfirmation before a
// single byte is extracted (waitForAnswer); No ends it Cancelled with nothing changed. Another installed app's record that owns a folder of the
// archive (Increment 19, prepareReplace) is asked about the same way (ConfirmRequest::replaceApps), on its own, when the user was not asked at queue time.
//
// UPDATE: decided from the card, not from the job kind. An old manifest of this slug (Increment 11's Update, or a plain re-install), or an
// existing apps/<dir> of the archive that is not recorded anywhere but is named like the slug (user decision 2026-11-25), takes
// Commit's update path (park, rename, carry the other files over). With neither, apps/<dir> is created.
TaskOutcome extractAndCommit(const Installer::Config& c, const JobSpec& spec, RunCtx& ctx, ScrubGuard& guard, int64_t id, Device device,
                             const std::string& zipPath, const std::string& archiveMd5) {
	const std::string& root = spec.targetRoot;
	const std::string stage = stagingAbs(root, id);

	// ---- who owns what on this device (disk reads only) ----
	ctx.cell.setStage(Stage::Extracting);
	if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
	const uint32_t tList = nowOf(c);
	ManifestList all = listManifests(root, spec.device, c.fileOps);
	LOG("install %s: listed the installed-app records in %u ms: %zu readable, %zu unreadable%s", spec.slug.c_str(), nowOf(c) - tList,
	    all.manifests.size(), all.corrupt.size(), all.truncated ? ", TRUNCATED" : "");
	if (all.truncated) {
		LOG("install %s: the installed-app records on %s are too many to read completely; ownership is unknown", spec.slug.c_str(), root.c_str());
		return failed(InstallError::RecordsUnreadable, device);
	}
	if (!all.listed) {
		// "Not listed" is "no apps recorded" only when installed/ is really absent; present but unreadable (or a stat error) hides the owners.
		const std::string dir = rec::installedDir(root);
		const Presence ip = presenceOf(dir, c.fileOps);
		if (ip != Presence::Absent) {
			LOG("install %s: %s is %s but cannot be listed; ownership is unknown", spec.slug.c_str(), dir.c_str(), ip == Presence::Present ? "there" : "not readable");
			return failed(InstallError::RecordsUnreadable, device);
		}
	}
	// Unreadable records: this app's own is "no manifest" (a reinstall repairs it); anyone else's might be the owner of the folder this
	// archive writes to, which matters when the decision below rests on the folder's NAME alone.
	size_t othersCorrupt = 0;
	for (const std::string& cs : all.corrupt) {
		if (pathroot::equalsNoCase(cs, spec.slug)) LOG("install %s: its own manifest is unreadable; treated as no manifest", spec.slug.c_str());
		else othersCorrupt++;
	}
	if (othersCorrupt) LOG("install %s: %zu other app record(s) under installed/ are unreadable", spec.slug.c_str(), othersCorrupt);
	Manifest old;
	bool haveOld = false;
	for (const Manifest& m : all.manifests) {
		if (pathroot::equalsNoCase(m.slug, spec.slug)) {
			old = m;
			haveOld = true;
			break;
		}
	}
	// ONE index of the records for the whole job (prepareReplace asks it once per app folder of the archive, and each answer is a lookup).
	auto owners = std::make_shared<const ManifestIndex>(buildManifestIndex(all.manifests));
	std::vector<Manifest>().swap(all.manifests); // the records are only needed as the index from here on (and `old`)
	if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};

	ZipOptions zo;
	zo.packageType = static_cast<PackageType>(spec.packageType);
	zo.subdirHint = filterSubdirHint(spec.dirs);
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (!c.devUndeclared.empty()) { // dev/test: pretend the shop did not list this top-level folder
		const size_t before = zo.subdirHint.size();
		zo.subdirHint.erase(std::remove_if(zo.subdirHint.begin(), zo.subdirHint.end(),
		                                   [&](const std::string& h) {
			                                   size_t b = h.find_first_not_of('/');
			                                   if (b == std::string::npos) return false;
			                                   const size_t e = h.find('/', b);
			                                   return pathroot::equalsNoCase(h.substr(b, e == std::string::npos ? e : e - b), c.devUndeclared);
		                                   }),
		                    zo.subdirHint.end());
		LOG("install %s: dev option undeclared=%s dropped %zu hint entr%s", spec.slug.c_str(), c.devUndeclared.c_str(), before - zo.subdirHint.size(),
		    before - zo.subdirHint.size() == 1 ? "y" : "ies");
	}
#endif
	zo.uncompressedSize = spec.uncompressedSize; // informational: logged, never a limit
	// (A folder another installed app's record claims is not refused here: prepareReplace, below, asks the user and checks it all against fresh records.)
	zo.cancel = [&ctx] { return ctx.cell.cancelled(); }; // polled by open() every few entries: Cancel works during a big validation
	zo.removeRoots = c.removeRoots;
	zo.fileOps = c.fileOps;
#if OPENSHOP_INSTALLER_TESTHOOKS
	zo.testWriteFn = c.zipWriteFn;
#endif
	auto zx = std::make_unique<ZipExtract>(std::move(zo)); // on the heap: the worker's stack is 64 KB
	const uint32_t tOpen = nowOf(c);
	const bool opened = zx->open(zipPath);
	LOG("install %s: validated the archive in %u ms (%s)", spec.slug.c_str(), nowOf(c) - tOpen, opened ? "ok" : "refused");
	if (!opened) {
		LOG("install %s: the archive was refused: %s (%s) %s", spec.slug.c_str(), describe(zx->failure().code), zx->failure().detail.c_str(),
		    zx->failure().entry.c_str());
		return zipFailureOutcome(zx->failure(), device, 0);
	}
	const ZipPlan plan = zx->plan();
	LOG("install %s: archive ok: %zu entries, %zu app folder(s), %zu other folder(s), declared %llu bytes, skipped %zu root file(s) and %zu __MACOSX entr%s",
	    spec.slug.c_str(), plan.entryCount, plan.appDirs.size(), plan.otherFolders.size(), (unsigned long long)plan.declaredTotal,
	    plan.skippedRootFiles, plan.skippedMacosx, plan.skippedMacosx == 1 ? "y" : "ies");

	// Another installed app's folder: checked now, against fresh records, before anything is asked or extracted (Increment 19).
	ReplacePrep rep = prepareReplace(c, spec, ctx, device, plan, *owners, !all.corrupt.empty());
	if (rep.failure) return *rep.failure;

	// What the user must answer before a byte is extracted (Increment 10): undeclared top-level folders, and app folders that are already
	// on the device and are not this app's.
	ConfirmRequest ask;
	for (const ZipPlan::Folder& f : plan.otherFolders)
		if (f.needsConfirmation) ask.undeclared.push_back(f.name);

	// An app folder that is already there: ours (recorded in this app's manifest, or named like the slug with no doubt about the owner)
	// is updated with no question; any other is a replace question. Either way the commit takes its update path for it.
	std::vector<std::string> existing;
	if (!listDir(root + "/apps", existing, c.fileOps)) {
		LOG("install %s: cannot read %s/apps", spec.slug.c_str(), root.c_str());
		return failed(InstallError::WriteFailed, device);
	}
	bool update = haveOld;
	for (const ZipPlan::AppDir& ad : plan.appDirs) {
		bool there = false;
		for (const std::string& n : existing)
			if (pathroot::equalsNoCase(n, ad.name)) { there = true; break; }
		if (!there) continue;
		if (rep.shipped.count(foldKeyUnicode("apps/" + ad.name))) continue; // another app's folder the user agreed to replace: the commit moves it aside whole
		bool recorded = false;
		if (haveOld)
			for (const ManifestDir& d : old.dirs)
				if (foldKeyUnicode(d.path) == foldKeyUnicode("apps/" + ad.name)) recorded = true;
		const bool ownName = pathroot::equalsNoCase(ad.name, spec.slug);
		if (!recorded && (!ownName || othersCorrupt)) {
			// Not this app's by record or name; or only its name says it is ours while a record we could not read may say otherwise.
			LOG("install %s: apps/%s already exists and is not known to be this app's%s", spec.slug.c_str(), ad.name.c_str(),
			    ownName ? " (other records are unreadable)" : "");
			(ownName ? ask.unsureDirs : ask.replaceDirs).push_back(ad.name);
		}
		update = true;
	}
	if (!ask.empty()) {
		LOG("install %s: asking the user first: %zu undeclared folder(s), %zu existing app folder(s), %zu of unsure owner", spec.slug.c_str(), ask.undeclared.size(),
		    ask.replaceDirs.size(), ask.unsureDirs.size());
		const bool hadUndeclared = !ask.undeclared.empty();
		switch (waitForAnswer(c, ctx, std::move(ask))) {
		case Answer::Cancelled: return {JobState::Cancelled, {}};
		case Answer::No:
			LOG("install %s: the user declined; nothing was changed", spec.slug.c_str());
			return {JobState::Cancelled, {}};
		case Answer::Yes: break;
		}
		LOG("install %s: the user agreed", spec.slug.c_str());
		if (hadUndeclared) zx->confirmUndeclared();
		ctx.cell.setStage(Stage::Extracting);
	}
	LOG("install %s: %s", spec.slug.c_str(), update ? "an update of what is on the card (old files the archive does not ship are kept)" : "a new install");

	// ---- post-download space re-check: the zip's OWN declared total (begin()) against what is free now ----
	if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
	std::optional<uint64_t> freeNow;
	uint64_t clusterBytes = kDefaultClusterBytes; // the device's allocation unit; the default when the free space was injected
	bool injected = false;
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (c.preflight.freeSpace) {
		freeNow = c.preflight.freeSpace(root);
		injected = true;
	}
#endif
	if (!injected) {
		const std::optional<FreeSpace> fi = freeSpaceInfo(root);
		if (fi) {
			freeNow = fi->freeBytes;
			if (fi->clusterBytes) clusterBytes = fi->clusterBytes;
		}
	}
	if (!freeNow) return failed(InstallError::DiskUnreadable, device);
	if (!zx->begin(stage, *freeNow, clusterBytes)) {
		LOG("install %s: cannot start extracting: %s (%s)", spec.slug.c_str(), describe(zx->failure().code), zx->failure().detail.c_str());
		return zipFailureOutcome(zx->failure(), device, *freeNow);
	}
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (c.beforeExtract) c.beforeExtract(stage);
#endif

	// ---- extraction in steps (install worker), cancel checked between steps and between 64 KB chunks ----
	uint32_t lastLog = nowOf(c);
	for (;;) {
		if (ctx.cell.cancelled()) zx->requestCancel();
		const StepResult sr = zx->step(c.stepBudgetMs);
		ctx.cell.setProgress(zx->bytesWritten(), zx->totalBytes());
		if (sr == StepResult::Done) break;
		if (sr == StepResult::Error) {
			const ZipFailure f = zx->failure();
			LOG("install %s: extraction failed: %s (%s) %s; staging tree %s", spec.slug.c_str(), describe(f.code), f.detail.c_str(), f.entry.c_str(),
			    zx->rootRemoved() ? "removed" : "NOT removed (the staging removal on return retries)");
			if (ctx.cell.cancelled() && f.code == ZipError::Cancelled) return {JobState::Cancelled, {}};
			return zipFailureOutcome(f, device, *freeNow);
		}
		if (sr == StepResult::NeedsConfirmation) { // cannot happen (refused above); never write an unconfirmed folder
			zx->requestCancel();
			zx->step(c.stepBudgetMs);
			return failed(InstallError::UndeclaredFolders, device);
		}
		if (nowOf(c) - lastLog >= 2000) {
			lastLog = nowOf(c);
			LOG("install %s: extracted %llu of %llu bytes", spec.slug.c_str(), (unsigned long long)zx->bytesWritten(), (unsigned long long)zx->totalBytes());
		}
		SDL_Delay(1); // the install worker yields between steps so the main thread keeps its frame time (on the Wii, one core)
	}
	LOG("install %s: extracted %llu bytes", spec.slug.c_str(), (unsigned long long)zx->bytesWritten());
	zx.reset(); // closes the archive; the extracted tree stays

	// ---- commit hand-over ----
	// enterCommit() BEFORE the first change outside staging (the commit-phase journal is the first one). False: the job was cancelled
	// first, and nothing outside staging has changed.
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (c.beforeCommit) c.beforeCommit(stage);
#endif
	if (!ctx.cell.enterCommit()) return {JobState::Cancelled, {}};
	ctx.cell.setStage(Stage::Committing);
	CommitInput in;
	in.root = root;
	in.device = spec.device;
	in.jobId = id;
	in.slug = spec.slug;
	in.version = spec.version;
	in.archiveMd5 = archiveMd5; // the digest of the file actually installed (with "Check downloads" off it may differ from the listing's)
	for (char& ch : in.archiveMd5) ch = static_cast<char>(ch >= 'A' && ch <= 'F' ? ch - 'A' + 'a' : ch);
	in.installedAt = static_cast<int64_t>(std::time(nullptr));
	in.update = update;
	in.oldManifest = haveOld ? &old : nullptr;
	in.plan = plan;
	in.replaced = rep.replaced;
	in.removeRoots = c.removeRoots;
	in.fileOps = c.fileOps;
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (c.devCommitDelayMs) {
		gDevCommitDelayMs.store(c.devCommitDelayMs);
		in.onPhase = &devCommitPause;
	}
#endif
	guard.release(); // from here the commit's own cleanup owns the staging dir and the journal
	const CommitResult cr = commit(in);
	if (!cr.ok) {
		LOG("install %s: the commit failed: %s (error %d)%s%s", spec.slug.c_str(), cr.detail.c_str(), static_cast<int>(cr.error),
		    cr.rolledBack ? "; everything was put back" : "", cr.journalLeft ? "; the journal stays for recovery" : "");
		// A plan-time refusal changed nothing and left the start journal and the staging dir: scrub them like every other failure.
		// (OpFailed with the journal left stays for recovery; a rolled-back OpFailed was cleaned up by the commit.)
		if (cr.error != CommitError::OpFailed) scrub(c, root, id);
		return commitFailureOutcome(cr, device);
	}
	for (const CommitResult::Kept& k : cr.kept) LOG("install %s: kept the old %s as %s", spec.slug.c_str(), k.from.c_str(), k.to.c_str());
	LOG("install %s: installed (%d commit steps)%s", spec.slug.c_str(), cr.ops, cr.stagingRemoved ? "" : "; the staging dir is left for the Cleanup job");
	TaskOutcome done;
	done.dir = cr.dir;
	if (rep.needed) {
		// The old apps are gone (parked in the staging dir the commit has just removed, or left for the Cleanup job). Folders their records created outside
		// apps/ go too when they are empty: best effort and not journaled (a cut leaves an empty folder, which is harmless).
		// A folder the NEW app's record lists, or that holds a file it lists, is the new app's now and is never touched (it is not empty anyway unless the
		// archive shipped it empty). Without the new record there is nothing to compare with: nothing is removed.
		std::set<std::string> keep;
		const ManifestLoad nm = loadManifest(root, spec.slug, spec.device, c.fileOps);
		if (nm.status == LoadStatus::Ok) {
			auto keepWithParents = [&](std::string p) {
				for (;;) {
					keep.insert(foldKeyUnicode(p));
					const size_t s = p.rfind('/');
					if (s == std::string::npos) break;
					p.resize(s);
				}
			};
			for (const ManifestFile& f : nm.manifest.files) keepWithParents(f.path);
			for (const ManifestPath& p : nm.manifest.createdDirs) keepWithParents(p.path);
		}
		for (const std::string& d : rep.emptyDirs) {
			const std::string guardDir = deleteGuardFor(root, d, DeleteOpKind::EmptyDir);
			if (nm.status != LoadStatus::Ok || keep.count(foldKeyUnicode(d)) || guardDir.empty()) continue;
			removeTree(root + "/" + d, guardDir, c.removeRoots, c.fileOps, nullptr, RemoveKind::EmptyDir);
		}
		done.replaced = rep.targets;
		LOG("install %s: replaced %zu app(s)", spec.slug.c_str(), rep.targets.size());
	}
	return done;
}

// The facts the stale-catalog refresh changed and the install used, for the job's result (JobQueue::finish copies them into the entry; Increment 13 review round 2, M1).
void learnedFacts(const JobSpec& queued, const JobSpec& used, TaskOutcome& o) {
	if (used.version != queued.version) o.version = used.version;
	if (used.archiveSize != queued.archiveSize) o.archiveSize = used.archiveSize;
}

TaskOutcome runInstall(const Installer::Config& c, const JobSpec& specIn, RunCtx& ctx, JobKind kind) {
	JobSpec spec = specIn; // a copy: a stale catalog's refresh may replace the download facts once (refreshAfterMismatch)
	ctx.cell.setStage(Stage::Checking);
	const std::optional<Device> dev = parseDeviceId(spec.device);
	const Device device = dev ? *dev : Device::None;
#if OPENSHOP_INSTALLER_TESTHOOKS
	PreflightEnv env = c.preflight;
#else
	PreflightEnv env; // release: the real checks only
#endif
	env.net = net::netState(nowOf(c));
	const PreflightResult pf = preflight(spec, device, env);
	if (!pf.ok()) {
		LOG("install %s: pre-flight refused at job start: %s", spec.slug.c_str(), pf.message.c_str());
		return {JobState::Failed, pf.message, false, {}, pf.summary};
	}
	if (!c.worker) return failed(InstallError::Unavailable);
	const std::string& root = spec.targetRoot;

	// The staging dir: a fresh id (never one that exists), CLAIMED before the dir exists and before the journal is written.
	const int64_t id = freshJobId(root, ctx.id, c.fileOps);
	if (id < 0) return failed(InstallError::WriteFailed, device);
	ctx.claimStaging(root, id);
	ScrubGuard guard(c, root, id); // every return below removes the staging dir and then the start journal
	const std::string stage = stagingAbs(root, id);
	const std::string zipPath = stage + "/download.zip";

	if (!writeStartJournal(root, spec.device, id, kind == JobKind::Update ? JournalKind::Update : JournalKind::Install, spec.slug, c.fileOps)) {
		return failed(InstallError::WriteFailed, device);
	}
	// (A crash between the journal write and makeDirs leaves a journal with no staging dir: Increment 6's recovery covers it.)
	if (!makeDirs(stage, c.fileOps)) {
		return failed(InstallError::WriteFailed, device);
	}
	LOG("install %s: job %u, staging %s, %s over plain http into download.zip", spec.slug.c_str(), ctx.id, stage.c_str(), spec.url.c_str());
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (c.beforeDownload) c.beforeDownload(stage);
#endif

	// ---- download (net worker), with one automatic retry from zero ----
	// A second ROUND happens only when the download does not match the catalog AND the shop's current catalog says the app changed (see Installer.h,
	// STALE CATALOG): once per job, from zero, verified against the new values.
	bool refreshed = false;
	std::optional<FreshApp> accepted; // the shop's new facts, published for App once the download that used them passed the checks (with "Check downloads" off, the size only, not the MD5)
	std::string cacheBody;            // the contents body they came from: the SD cache gets it at the same moment (net worker job)
	std::shared_ptr<DownloadShared> sh;
	std::string archiveMd5; // the digest of the download that passed the checks
	for (;;) {
		ctx.cell.setStage(Stage::Downloading);
		ctx.cell.setProgress(0, spec.archiveSize);
		bool mismatch = false;
		std::optional<TaskOutcome> sizeFailure; // the TooLarge answer, when it was the mismatch
		for (int attempt = 0;; attempt++) {
			if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
			const Attempt a = downloadOnce(c, spec, ctx, zipPath, sh);
			if (a == Attempt::Rejected) return failed(InstallError::Unavailable);
			if (a == Attempt::Vanished) {
				if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
				return failed(InstallError::Unavailable);
			}
			HttpResult http;
			{
				Lock l(sh->sync.m);
				http = sh->http;
			}
			if (http.error == HttpError::NoNetwork) net::setNetState(net::NetState::Down, nowOf(c));
			else if (http.ok() || http.error == HttpError::HttpStatus || http.error == HttpError::Redirects || http.error == HttpError::TooLarge)
				net::setNetState(net::NetState::Up, nowOf(c)); // the server answered
			if (http.ok()) break;
			if (http.error == HttpError::Cancelled || ctx.cell.cancelled()) {
				return {JobState::Cancelled, {}};
			}
			LOG("install %s: download failed (%d, status %d): %s", spec.slug.c_str(), static_cast<int>(http.error), http.status, http.detail.c_str());
			if (attempt == 0 && isRetryable(http.error, http.status)) {
				LOG("install %s: one automatic retry from zero in %u ms", spec.slug.c_str(), c.retryDelayMs);
				ctx.cell.setProgress(0, spec.archiveSize);
				for (uint32_t t = 0; t < c.retryDelayMs && !ctx.cell.cancelled();) {
					const uint32_t step = std::min<uint32_t>(50, c.retryDelayMs - t);
					SDL_Delay(step);
					t += step;
				}
				continue;
			}
			TaskOutcome o{JobState::Failed, downloadErrorText(http.error, http.status), false, {}, downloadErrorSummary(http.error)};
			if (http.error != HttpError::TooLarge || refreshed) return o; // the file is not the size the catalog says: maybe the catalog is stale
			mismatch = true;
			sizeFailure = std::move(o);
			break;
		}

		// ---- verify (install worker): the byte count and the digest against what the catalog says ----
		if (!mismatch) {
			ctx.cell.setStage(Stage::Verifying);
			std::string digest;
			uint64_t bytes = 0;
			bool committed = false;
			{
				Lock l(sh->sync.m);
				digest = sh->digest;
				bytes = sh->bytes;
				committed = sh->committed;
			}
			if (!committed) {
				LOG("install %s: the finished download could not be moved into place", spec.slug.c_str());
				return failed(InstallError::WriteFailed, device);
			}
			FileStat st;
			const Presence pres = presenceOf(zipPath, c.fileOps, &st);
			const bool onDisk = pres == Presence::Present && !st.isDir && st.size == spec.archiveSize;
			const bool md5Ok = sameHex(digest, spec.md5);
			// "Check downloads" off (spec.checkMd5 false): the digest alone never fails the job; the size checks stay.
			if (bytes != spec.archiveSize || (spec.checkMd5 && !md5Ok) || !onDisk) {
				LOG("install %s: damaged download: %llu of %llu bytes, md5 %s, expected %s, on disk %s", spec.slug.c_str(), (unsigned long long)bytes,
				    (unsigned long long)spec.archiveSize, digest.c_str(), spec.md5.c_str(), onDisk ? "yes" : "no");
				// Delete the file (the guard removes the whole staging dir anyway; this is the explicit step the plan names).
				const int rm = c.fileOps.remove ? c.fileOps.remove(zipPath.c_str()) : std::remove(zipPath.c_str());
				if (rm != 0) LOG("install %s: could not delete the damaged download (the staging removal on return retries)", spec.slug.c_str());
				mismatch = true;
			} else {
				if (spec.checkMd5)
					LOG("install %s: download complete, %llu bytes, md5 matches the catalog's", spec.slug.c_str(), (unsigned long long)bytes);
				else if (md5Ok)
					LOG("install %s: download complete, %llu bytes, md5 %s matches the listing's (Check downloads is off)", spec.slug.c_str(), (unsigned long long)bytes,
					    digest.c_str());
				else
					LOG("install %s: md5 %s differs from the listing's %s; not compared (Check downloads is off)", spec.slug.c_str(), digest.c_str(), spec.md5.c_str());
				archiveMd5 = digest;
				if (accepted && c.fresh) c.fresh->put(std::move(*accepted)); // the app's in-memory entry (and later installs) take the new facts
				if (!cacheBody.empty() && c.worker && !c.catalogCacheDir.empty()) // the SD cache too, now that a download made with the shop's data passed the checks: MD5 and size, or the size only with "Check downloads" off (the net worker writes it)
					c.worker->submit(net::JobClass::Catalog, "install-refresh-cache:" + spec.slug, makeReplaceContentsJob(cacheConfigOf(c), std::move(cacheBody)));
				break;
			}
		}
		if (refreshed) return failed(InstallError::Damaged); // the second round did not match either: no loop
		refreshed = true;
		ctx.cell.setStage(Stage::Verifying);
		TaskOutcome why;
		bool unchanged = false;
		switch (refreshAfterMismatch(c, ctx, spec, device, why, accepted, cacheBody)) {
		case Refresh::Changed: {
			// Round two starts from a clean slate: the damaged file of round one must be gone (L5; the delete above may have failed).
			FileStat zst;
			if (presenceOf(zipPath, c.fileOps, &zst) == Presence::Present) {
				const int rm = c.fileOps.remove ? c.fileOps.remove(zipPath.c_str()) : std::remove(zipPath.c_str());
				if (rm != 0 && presenceOf(zipPath, c.fileOps, &zst) != Presence::Absent) {
					LOG("install %s: the damaged download could not be deleted; not downloading again", spec.slug.c_str());
					return failed(InstallError::WriteFailed, device);
				}
			}
			continue; // downloads again from zero, with the new url / md5 / size
		} // downloads again from zero, with the new url / md5 / size
		case Refresh::Cancelled: return {JobState::Cancelled, {}};
		case Refresh::Fail: return why;
		case Refresh::Unchanged: unchanged = true; break;
		case Refresh::Same: break;
		}
		if (sizeFailure) return *sizeFailure;
		return failed(unchanged ? InstallError::ListingMismatch : InstallError::Damaged);
	}
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (c.onVerified) c.onVerified(zipPath);
	if (c.verifyOnly) { // Tests: the Increment 8 behaviour, for bodies that are not archives
		LOG("install %s: verified, extraction skipped (test hook)", spec.slug.c_str());
		if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
		TaskOutcome o;
		learnedFacts(specIn, spec, o);
		return o;
	}
#endif
	if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
	TaskOutcome o = extractAndCommit(c, spec, ctx, guard, id, device, zipPath, archiveMd5);
	if (o.state == JobState::Done) learnedFacts(specIn, spec, o);
	return o;
}

} // namespace

JobSpec makeInstallSpec(const AppEntry& app, const std::string& root, const std::string& device, bool flipMd5) {
	JobSpec s;
	s.slug = app.slug;
	s.name = app.name;
	s.version = app.version;
	s.url = app.archiveUrl;
	s.md5 = app.archiveMd5;
	if (flipMd5 && !s.md5.empty()) s.md5[0] = s.md5[0] == '0' ? '1' : '0'; // OPENSHOP_TEST_BAD_MD5: a hash the archive can't match
	s.archiveSize = app.archiveSize;
	s.uncompressedSize = app.uncompressedSize;
	s.packageType = static_cast<uint8_t>(app.packageType);
	s.dirs = app.subdirectories;
	s.targetRoot = root;
	s.device = device;
	s.noRefresh = flipMd5;
	return s;
}

PreflightResult queueTimeCheck(const JobSpec& spec, Device device, uint32_t nowMs, const PreflightEnv& env) {
	PreflightEnv e = env;
	e.net = net::netState(nowMs); // Unknown passes; only a known-down network refuses here
	// Main thread, once per click. It does NOT ask the card for its free space: statvfs on the SD card took 850-922 ms on a real Wii (hardware
	// test 2026-12-18, a ~1 s freeze per click, release builds too). The space rule (4) is checked by the job itself when it starts
	// (runInstall's preflight, on the install worker, authoritative as before): a card that is too full shows as a Failed job in Downloads with the
	// same "not enough space" wording, before anything is downloaded or created. Everything else (refusal, URL, apps device, network) is
	// pure and stays here.
	e.skipSpace = true;
	const auto t0 = std::chrono::steady_clock::now();
	PreflightResult r = preflight(spec, device, e);
	const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
	LOG("queue-time check for %s took %lld ms (%s)", spec.slug.c_str(), ms, r.ok() ? "ok" : "refused");
	return r;
}

Installer::Installer(Config cfg) : cfg_(std::make_shared<const Config>(std::move(cfg))) {}

Runner Installer::runner(JobKind kind) const {
	std::shared_ptr<const Config> c = cfg_;
	return [c, kind](const JobSpec& spec, RunCtx& ctx) { return runInstall(*c, spec, ctx, kind); };
}

} // namespace install
