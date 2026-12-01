// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::InstalledIndex (M3 Increment 11): which apps are on the apps device ("Show apps on"), what version each is, and which catalog
// app it is. Pure and SDL-free (host-tested in install_test); App owns one.
//
// TWO PARTS
//   scanDevice()      the disk half. Runs on the install worker as the Scan job (ScanRunner.h), reads ONLY the apps device, and returns a
//                     plain-value ScanResult: one ScanApp per OpenShop manifest whose folder is still there, and one per other folder
//                     under apps/ (a hand install) with the <name>/<version> of its meta.xml. It never touches the catalog.
//   InstalledIndex    the main-thread half. Takes a ScanResult (dropping a stale one), matches it to the catalog (rematch(), also run
//                     again on every catalogGeneration() change, no rescan) and answers the UI's questions by slug.
//
// MATCHING (a pure function of the scan and the catalog; no pointers into the catalog, only copied slugs and versions)
//   1. an app with a manifest matches the catalog app of the manifest's slug (case-insensitive);
//   2. otherwise a folder whose name equals a slug (case-insensitive) matches that app, unless a manifest already claimed the slug;
//   3. otherwise "Not in catalog".
//   The installed version is the manifest's (the catalog version recorded at install), else the meta.xml <version>. The status comes
//   from compareVersions(installed, catalog): Same, or a catalog version that is older than the installed one, is "Installed"; a newer
//   or any other different catalog version is "Update available" (a missing installed version counts as different). A folder whose
//   meta.xml could not be READ (I/O error, over the cap) is matched but stays "Installed": we do not know its version, so no update is
//   claimed from a failed read.
//   `status` is that plain fact. Whether the UI OFFERS the update is `InstalledApp::updatable`: status is Update AND the catalog entry is
//   installable (AppEntry::installRefusal() == None; Detail shows "Can't be installed" for those, so the Home count, the list chip and
//   "Update all" (Increment 14a) must skip them) AND the ownership of the card is known (see BOUNDS: after a truncated or failed scan the
//   index may be missing apps, so it claims no update at all).
//
// COST. Folder names come from ONE listing of apps/ (no stat per entry). A folder that an OpenShop manifest covers is not opened at all
// (its version is in the manifest). Every other folder costs ONE open of apps/<dir>/meta.xml (a miss is ENOENT/ENOTDIR); only a miss
// is followed by a stat, to tell a folder from a file. The log line "scan[<dev>]: ..." carries the timings. libfat's per-entry cost
// grows with the size of apps/ (about 1.5 ms per stat in a 380-entry folder on Dolphin), so the scan is O(folders) such operations on
// the worker thread; the UI never waits for it.
//
// BOUNDS. At most kMaxScanApps entries are kept (3000 folders listed at most), every text field is cut to 256 bytes, so the index
// is under about 1.5 MB in the worst case and about 100 KB for a normal card. No path index is kept (Delete builds its own on the
// worker). When a bound is hit `ownershipKnown()` turns false: callers that would act on "no other app owns this" must then say no.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/FileUtil.h"
#include "install/JobQueue.h"
#include "install/Version.h"

namespace install {

constexpr size_t kMaxScanFolders = 3000; // entries read from apps/
constexpr size_t kMaxScanApps = 2000;    // entries kept

// One thing found on the device (before matching).
struct ScanApp {
	std::string dir;          // the real folder name under apps/ (an app with several folders: the one named like the slug, else the first)
	std::string name;         // meta.xml <name>, "" when none
	std::string version;      // the manifest's, else meta.xml's, "" when unknown
	std::string manifestSlug; // "" = no OpenShop manifest (a hand install)
	bool hasMeta = false;     // a meta.xml was read
	bool metaUnreadable = false; // a meta.xml exists but could not be read (I/O error or over the size cap): the version is UNKNOWN, not absent
};

struct ScanResult {
	uint32_t epoch = 0;       // AppsDeviceSetting::epoch() the scan started under
	std::string device;       // "sd" | "usb"
	bool listed = false;      // apps/ could be listed (false: it is missing or unreadable, and nothing was found by folder)
	bool cancelled = false;   // the job was cancelled (the apps are what was found so far; do not use it)
	bool foldersTruncated = false;   // more folders than kMaxScanFolders / kMaxScanApps: some were not looked at
	bool manifestsTruncated = false; // ManifestList::truncated: the manifest list was cut short
	std::vector<ScanApp> apps;
	// statistics (logged, and tested)
	int folders = 0;          // names listed in apps/
	int manifests = 0, corrupt = 0, stale = 0; // read / unusable (or for the other device) / whose folder is gone
	int metaOpened = 0, statCalls = 0;
	uint32_t listMs = 0, manifestMs = 0, metaMs = 0, totalMs = 0;
};

struct ScanOptions {
	FileOps ops;                          // tests inject failures
	std::function<bool()> cancelled;      // polled once per folder; null = never
	std::function<uint32_t()> nowMs;      // timing; null = no timing (all *Ms stay 0)
	size_t maxFolders = kMaxScanFolders;
	size_t maxApps = kMaxScanApps;
};

// The disk half. `root` is the apps device's root ("sd:", "./sdcard", ...), `device` its id ("sd" | "usb"). Worker thread (or a test).
// A manifest for the other device, or an unreadable one, is not an install (it is counted in `corrupt`); a manifest whose folder is gone
// is not either (`stale`). Never throws, never writes.
ScanResult scanDevice(const std::string& root, const std::string& device, const ScanOptions& opt = {});

// ---- the catalog side of matching ---------------------------------------------------------------------------------------------------------------------------
struct CatalogRef {
	std::string slug;    // the catalog's own spelling
	std::string version; // the catalog version
	bool installable = true; // AppEntry::installRefusal() == None: an app that cannot be installed is never "updatable"
};
// Keyed by foldKey(slug). Built by the caller (App) from the catalog on every rematch; copied values only.
using CatalogRefs = std::unordered_map<std::string, CatalogRef>;

enum class AppStatus { NotInCatalog, Installed, UpdateAvailable };

struct InstalledApp : ScanApp {
	std::string slug;           // the matched catalog slug, "" = not in the catalog
	std::string catalogVersion; // the catalog's version at the last match
	AppStatus status = AppStatus::NotInCatalog;
	bool updatable = false;     // status == UpdateAvailable AND the catalog entry is installable AND ownershipKnown(): what the UI offers
	bool hasManifest() const { return !manifestSlug.empty(); }
};

class InstalledIndex {
public:
	// Idle: no apps device, the job system is not running, or nothing asked yet. Scanning: a scan is out. Ready: the index is usable
	// (it may be empty: an unreadable apps/ gives an empty, Ready index and a log line, so "Checking..." never sticks).
	enum class State { Idle, Scanning, Ready };

	State state() const { return state_; }
	bool ready() const { return state_ == State::Ready; }
	uint32_t epoch() const { return epoch_; } // the AppsDeviceSetting epoch the current scan / data belongs to

	// A new scan starts for `epoch` (the start-up scan, a device switch, Refresh is NOT one): drops everything shown so far.
	void beginScan(uint32_t epoch);
	// Back to Idle with nothing in it (no apps device, or the scan could not be queued).
	void clear();
	// A scan result arrived. `currentEpoch` is AppsDeviceSetting::epoch() now: a result of another epoch, or a cancelled one, is DROPPED
	// (returns false, nothing changes). Otherwise the index becomes Ready with those apps, matched against `refs`.
	bool applyScan(ScanResult&& r, uint32_t currentEpoch, const CatalogRefs& refs);
	// The scan job failed or was cancelled for good: Ready and empty, so the UI stops saying "Checking...".
	void scanFailed();

	// Re-match against a (new) catalog: on the main thread when catalogGeneration() changes. No disk access.
	void rematch(const CatalogRefs& refs);

	// An Install or Update job finished: the app is now installed with a manifest, at `version` (the catalog version recorded at install),
	// in folder `dir` ("" = unknown: the slug is used). Replaces the manifest entry of that slug, or the hand-install entry of that folder.
	void jobInstalled(const std::string& slug, const std::string& dir, const std::string& version, const CatalogRefs& refs);
	// A Delete job finished (Increment 12): the entries matched to that slug are gone. `remainingDir` ("" = none): the app folder the job
	// left on the device (user files were kept, or the no-manifest scope): that folder stays as a hand install (no manifest, version
	// unknown until a rescan reads its meta.xml) and is matched again against `refs`.
	void jobDeleted(const std::string& slug, const std::string& remainingDir, const CatalogRefs& refs);

	// ---- queries (O(1) unless noted) ----
	// The entry matched to catalog app `slug` (exact catalog spelling), or null.
	const InstalledApp* find(const std::string& slug) const;
	const std::vector<InstalledApp>& apps() const { return apps_; }
	int updateCount() const { return updates_; } // entries with `updatable`
	int matchedCount() const { return matched_; }
	size_t size() const { return apps_.size(); }
	// False when the scan hit a bound (manifest list truncated, too many folders) or failed: "no other app owns this" cannot be trusted
	// (Delete, Increment 12, must read this before it removes anything), and no update is offered (`updatable` is false everywhere).
	bool ownershipKnown() const { return ownershipKnown_; }

private:
	void rebuildLookup();

	State state_ = State::Idle;
	uint32_t epoch_ = 0;
	bool ownershipKnown_ = true;
	std::vector<InstalledApp> apps_;
	std::unordered_map<std::string, size_t> bySlug_; // matched slug -> apps_ index
	int updates_ = 0, matched_ = 0;
};

struct JobSnapshot; // Jobs.h

// The history -> index step, pure (App::indexTick calls it once per frame): every FINISHED (Done), non-internal Install / Update / Delete job of
// `snap.history` (newest first) with an id above `lastSeen` and for the apps device `appsDeviceId`, oldest first, is fed to jobInstalled() /
// jobDeleted() once. A job of the other device, a dev job (slug "devjob...") and failed / cancelled jobs change nothing. Returns the new
// `lastSeen` (the largest history id looked at, whatever its outcome). Delete passes no remaining folder yet (Increment 12 adds it).
JobId applyFinishedJobs(InstalledIndex& ix, const JobSnapshot& snap, JobId lastSeen, const std::string& appsDeviceId, const CatalogRefs& refs);

// The status of an installed version against the catalog's: Same or CatalogOlder -> Installed; CatalogNewer, Different -> UpdateAvailable.
AppStatus statusFor(const std::string& installed, const std::string& catalog);

} // namespace install
