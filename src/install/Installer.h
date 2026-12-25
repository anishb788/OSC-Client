// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::Installer (M3 Increments 8 and 8a): the Install / Update job's runner: pre-flight, download, verify (Increment 8), then
// validate the archive, re-check space against its declared total, extract in steps on the install worker, and hand over to
// install::Commit (Increment 8a). No UI path queues it yet (the dev trigger `install=<slug>` does).
//
// WHO DOES WHAT (the Threading rule)
//   main thread    makeInstallSpec() copies the catalog entry into a JobSpec, queueTimeCheck() answers "may it be queued", Jobs::add()
//                  queues it. Nothing else here runs on the main thread.
//   install worker the runner (this file) runs on it as the RUNNING HEAD of the FIFO for the job's whole life, download phase
//                  included, so nothing else (the Cleanup job above all) runs there meanwhile. It holds the staging claim
//                  (RunCtx::claimStaging, made before the dir exists and before the start journal is written) and the journal check
//                  the wrapper made before calling it. It submits ONE Background HttpGetJob to the net worker and waits for it in
//                  slices of 100 ms (cancel, progress, "the net job vanished" checks); that wait is the install worker's only work
//                  meanwhile. It then verifies and cleans up, all disk work.
//   net worker     the HttpGetJob streams the body through Md5Sink into FileSink (<staging>/download.zip.tmp); its onDone (net worker
//                  thread) commits the FileSink (rename to download.zip) and hands a COPY of the result (digest, byte count,
//                  HttpResult) to the runner through a mutex-protected cell. No sockets are opened here and no net_* is called: only
//                  net::Worker's public API is used (submit, cancel, progress), which any thread may call.
//
// ONE CHANGE FROM THE PLAN: the plan says the result is "posted" to the main thread; here it goes straight to the waiting runner,
// because the runner must stay the job (the main thread would have to hand it back to the install worker, and the job could not
// keep the claim and the journal check as one continuous piece of code). The main thread still sees everything through the
// ProgressCell (stage, bytes done / total) and Jobs' snapshot.
//
// RETRY: one automatic retry from zero after NoNetwork, Dns, Connect, Timeout or a 5xx (Messages::isRetryable), after
// retryDelayMs. A damaged download (checksum or size mismatch) is never retried blindly; the user retries.
//
// CHECK DOWNLOADS (M4 28a): with JobSpec::checkMd5 false, a digest that differs from the listing's is only logged: no "damaged", no refresh, and the
// file goes on to validation and the commit; the record holds the digest of that file. Every size check, the allowlist and every archive check are
// unchanged, and a size mismatch takes the road below as before (a second round after a changed catalog then compares the size only).
// So wherever STALE CATALOG below says the second download "verified" or "matches" before the new facts reach the cache and App, with the check off that
// means its size only.
//
// STALE CATALOG (user decision 2026-12-03): a mismatch may only mean that the catalog this job was queued from (or the SD cache it came from) is
// older than the file on the server. So BEFORE failing as "damaged", the job refreshes that one app from the shop: it submits ONE Catalog-class
// HttpGetJob for <catalogBaseUrl>/contents (the existing endpoint; there is no per-app one), which on the NET worker parses the body
// (oscapi::parseContents: URLs rebuilt and allowlisted) and keeps the body when the slug's archive URL, MD5 or size differ from this job's. The
// install worker only waits for it, in 100 ms slices, with the cancel flag. The SD cache is updated only AFTER the second download verified: the
// runner then submits a small net-worker job (makeReplaceContentsJob -> catalog::replaceCachedContents, keeping the cache's age), so a catalog
// whose facts did not hold up never reaches the cache. That write is synchronous SD I/O on the net worker, like every cache read and write.
// ONLY the download facts are refreshed (url, md5, archive and uncompressed size, version): flags, subdirectories, packageType and the text fields
// are NOT (the job keeps what it was queued with; the undeclared-folder check still runs at install time against the archive, and the flag
// confirmation the user saw used the old flags). The version that was installed goes to the job's result (TaskOutcome::version / archiveSize), so
// JobView, the toasts and the installed index name the refreshed version, and to Config::fresh for the in-memory entry. If the new values are allowlisted again here (isAllowedDownloadUrl), pass the same pre-flight (installRefusal, free space) and
// differ, the job logs "catalog changed for <slug>: md5 old->new; downloading again", downloads once more FROM ZERO and verifies against the NEW
// values; a second mismatch is "damaged" and nothing loops (one refresh and one retry per job). Once that second download matches, the new facts also go to
// Config::fresh (a FreshBox) for App to apply to its in-memory entry on the main thread (a hash that did not match is never handed on). A failed fetch (no answer, 503, not JSON, no entry for the slug), no refresh (no catalog address, dev badmd5) or a second mismatch ends as "damaged". An UNCHANGED answer (user decision 2026-12-05: the fetch worked, the slug was found, and its url, md5 and size are the ones this job already had, so the shop's file and the shop's listing disagree, e.g. a stale cached copy served by its CDN) ends as InstallError::ListingMismatch, "The shop's file doesn't match its listing right now. Try again later."; the card is untouched either way.
// A TooLarge answer to the download (Content-Length or body not the catalog's size) takes the same road.
//
// COMMIT CONTRACT: until the hand-over this runner changes nothing outside <root>/apps/OpenShop/{staging,installed/.journal}. It calls
// enterCommit() right before commit() (the commit-phase journal is the first change outside staging) and gives up as Cancelled when
// that returns false. After the hand-over a cancel is refused.
//
// CLEANUP: a scope guard (ScrubGuard in Installer.cpp), created right after the staging claim, removes the staging dir and then the
// start journal on EVERY exit: success, failure, cancel, early return. It is disarmed only by an explicit hand-over, guard.release(),
// which the runner calls at the commit hand-over (after enterCommit(), just before commit(), when the commit's own cleanup takes over
// staging and journal). Nothing else may disarm it. A commit that refuses at PLAN time (nothing changed) leaves staging and the start
// journal behind, so the runner scrubs them itself then; a rolled-back or journal-left commit has dealt with them already.
//
// CONFIRMATION (Increment 10): after the archive is validated (ZipExtract::open) and before begin() writes a byte, the runner asks when
// it must: a top-level folder the shop did not list, or an app folder that exists on the device, has no manifest and is not this app's.
// It publishes ONE ConfirmRequest on the job's ProgressCell, sets Stage::Confirming (state AwaitingConfirmation) and polls the answer and
// the cancel flag every confirmPollMs, on the install worker (the main thread never waits). While it waits it is still the RUNNING HEAD:
// the staging claim, the start journal and the ScrubGuard are all held, nothing outside staging has changed (no enterCommit), so a
// Cleanup job cannot run and a cancel or the shutdown simply ends the wait (guard scrubs staging and the journal). Yes continues
// (confirmUndeclared(), the update path), No ends the job as Cancelled with everything scrubbed. A folder is "not this app's" when
// no readable manifest of this app lists it and its name is not the slug; a record this runner could not read counts against the
// folder too (owner cannot be ruled out), so it asks instead of adopting. Increment 19: the same channel carries the REPLACE question (ConfirmRequest::replaceApps),
// asked on its own after the download and its checks when another installed app's record owns a folder of the archive and the user was not asked before queueing
// (Update all included): Yes adds those apps to the job's replace set, No / Cancel ends the job with nothing changed.
//
// NET WORKER REFUSAL: Worker::submit() returning 0 (not started or stopping) fails the job at once with InstallError::Unavailable: no
// retry, and the shared NetState is not touched (it is not a network result).
//
// TEST HOOKS: the Config members marked "Tests" exist only when OPENSHOP_INSTALLER_TESTHOOKS is 1 (OPENSHOP_TESTS, which Makefile.pc
// defines for the test binaries only, or OPENSHOP_DEVHOOKS), so a release build cannot weaken the allowlist re-check.
//
// CHECKSUM WORDING: archives come over plain http; MD5 detects corruption and truncation, not tampering.
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "catalog/Catalog.h"
#include "core/FileUtil.h"
#include "install/FreshApps.h"
#include "install/Jobs.h"
#include "install/Preflight.h"
#include "install/TestHooks.h"

namespace net { class Worker; }

namespace install {

// Copies an entry into an Install JobSpec, like the UI will. `root` is App::appsRoot() ("" = no device), `device` its id
// ("sd" | "usb"). `flipMd5` is the dev hook OPENSHOP_TEST_BAD_MD5: the expected hash gets its first digit changed. Pure.
JobSpec makeInstallSpec(const AppEntry& app, const std::string& root, const std::string& device, bool flipMd5 = false);

class Installer {
public:
	struct Config {
		net::Worker* worker = nullptr;          // the app's net worker; App::shutdown joins the install worker (Jobs::shutdown) before the net worker stops
		std::vector<std::string> removeRoots;   // FileUtil::removeTree's roots (platform::storageRoots())
		FileOps fileOps;                        // tests
#if OPENSHOP_INSTALLER_TESTHOOKS
		PreflightEnv preflight;                 // Tests (refusal / urlAllowed / freeSpace); `net` is ignored, the runner reads net::netState
#endif
		std::function<uint32_t()> nowMs;        // default SDL_GetTicks
		uint32_t retryDelayMs = 1000;           // the pause before the automatic retry
		uint32_t stepBudgetMs = 12;             // how long one ZipExtract::step() works before the runner looks at cancel and reports progress
		uint32_t cancelWaitMs = 5000;           // how long a cancelled job waits for the net worker to let go of the transfer
		uint32_t confirmPollMs = 50;            // while AwaitingConfirmation: how often the paused job looks at the answer and at cancel
		// The stale-catalog refresh (see above). Empty catalogBaseUrl = no refresh: a mismatch is "damaged" at once.
		std::string catalogBaseUrl;             // "<base>" of "<base>/contents" (App: the API base, oscapi::kBaseUrl unless overridden)
		std::string catalogCacheDir;            // <dataDir>/cache: the SD cache the net job updates when the shop's data changed ("" = none)
		std::string appVersion;                 // the cache's app version for that write ("" = OPENSHOP_VERSION)
		std::shared_ptr<FreshBox> fresh;        // where the changed facts go for App (null = nobody listens)
#if OPENSHOP_INSTALLER_TESTHOOKS
		// Tests: called on the install worker with the absolute staging dir after the start journal is written and before the
		// download is submitted (a test plants a symlink to /dev/full there to get a real ENOSPC).
		std::function<void(const std::string& stagingDir)> beforeDownload;
		// Tests: called with the absolute path of the verified download.zip just before the job cleans its staging.
		std::function<void(const std::string& zipPath)> onVerified;
		// Tests: stop after the verify (the Increment 8 behaviour), for download tests whose body is not an archive.
		bool verifyOnly = false;
		// Tests: after ZipExtract::begin() and before the first step / after the extraction and before enterCommit(); the absolute staging dir.
		std::function<void(const std::string& stagingDir)> beforeExtract, beforeCommit;
		// Tests and DEBUGTOOLS: maps the archive URL the refreshed catalog gives (always the shop's own host) to the URL the job downloads from
		// (a loopback server). Null = no mapping. The allowlist check (preflight.urlAllowed in tests) sees the MAPPED url.
		std::function<std::string(const std::string&)> freshUrlMap;
		// Tests and the DEBUGTOOLS dev option undeclared=<folder> (Increment 10): the shop's subdirectory hint is treated as NOT listing this
		// top-level folder (case-insensitive), so an archive that really ships it reaches AwaitingConfirmation with it as undeclared.
		std::string devUndeclared;
		// Tests and the DEBUGTOOLS dev option commitdelayms=<ms> (Increment 16): the commit pauses this long after its journal is written and before the
		// first rename, so an exit during a REAL commit can be tried (the app waits for it, "Finishing up...").
		uint32_t devCommitDelayMs = 0;
		// Tests: replaces fwrite for the extracted data (an injected ENOSPC).
		size_t (*zipWriteFn)(const void*, size_t, size_t, std::FILE*) = nullptr;
#endif
	};
	explicit Installer(Config cfg);

	// Registers with Jobs::setRunner(JobKind::Install, ...). The runner owns a copy of the config and shared state only, so it stays
	// valid for a detached worker.
	// `kind` is Install or Update: it only names the start journal's kind. Both do the same thing (update or fresh install is decided
	// from what is on the card, see extractAndCommit in Installer.cpp).
	Runner runner(JobKind kind = JobKind::Install) const;

private:
	std::shared_ptr<const Config> cfg_;
};

// Queue-time pre-flight (main thread): the same decision the job makes again when it starts, minus rule 4 (free space; skipSpace,
// the disk is only asked on the install worker when the job starts). `device` is the apps device.
PreflightResult queueTimeCheck(const JobSpec& spec, Device device, uint32_t nowMs, const PreflightEnv& env = {});

} // namespace install
