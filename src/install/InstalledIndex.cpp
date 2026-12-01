// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/InstalledIndex.h"

#include <algorithm>
#include <unordered_set>

#include "core/Log.h"
#include "install/Jobs.h"
#include "install/Manifest.h"
#include "install/MetaXml.h"
#include "install/Rules.h"

namespace install {

namespace {
uint32_t now(const ScanOptions& o) { return o.nowMs ? o.nowMs() : 0; }
bool isCancelled(const ScanOptions& o) { return o.cancelled && o.cancelled(); }

// "apps/<dir>" -> "<dir>" ("" when the path has no such shape).
std::string dirOf(const std::string& p) {
	const size_t slash = p.find('/');
	if (slash == std::string::npos || slash + 1 >= p.size()) return {};
	return p.substr(slash + 1);
}

enum class MetaRead { Found, NotThere, Unreadable };

// One open of <apps>/<dir>/meta.xml. NotThere = ENOENT/ENOTDIR (no meta.xml, or the name is a file).
MetaRead readMeta(const std::string& appsDir, const std::string& dir, const FileOps& ops, MetaInfo& out) {
	std::string text;
	const std::string path = appsDir + "/" + dir + "/meta.xml";
	const ReadStatus st = ops.read ? ops.read(path.c_str(), text, kMaxMetaXmlBytes) : readFileCapped(path, text, kMaxMetaXmlBytes);
	if (st == ReadStatus::Missing) return MetaRead::NotThere;
	if (st != ReadStatus::Ok) return MetaRead::Unreadable; // too large or an I/O error: still a folder, just no name or version
	out = parseMetaXml(text);
	return MetaRead::Found;
}

bool skipFolder(const std::string& name) {
	if (name.empty() || name[0] == '.') return true;
	if (isOwnRoot("apps/" + name)) return true; // OpenShop's own folder (a case-insensitive "apps/OpenShop")
	if (isJunkRoot(name)) return true;          // __MACOSX
	return false;
}
} // namespace

ScanResult scanDevice(const std::string& root, const std::string& device, const ScanOptions& opt) {
	ScanResult r;
	r.device = device;
	const uint32_t t0 = now(opt);
	const std::string appsDir = root + "/apps";

	// ---- 1. one listing of apps/ ----
	std::vector<std::string> names;
	r.listed = listDir(appsDir, names, opt.ops);
	if (names.size() > opt.maxFolders) {
		r.foldersTruncated = true;
		names.resize(opt.maxFolders);
	}
	// Fold every name ONCE, then sort the pairs (a comparator that folded per comparison would do O(n log n) foldings).
	std::vector<std::pair<std::string, std::string>> keyed; // (folded, real)
	keyed.reserve(names.size());
	for (std::string& n : names) keyed.emplace_back(foldKeyUnicode(n), std::move(n));
	std::sort(keyed.begin(), keyed.end());
	names.clear();
	for (auto& k : keyed) names.push_back(k.second);
	r.folders = (int)names.size();
	std::unordered_map<std::string, const std::string*> real; // folded folder name -> the real one
	real.reserve(names.size() * 2);
	for (size_t i = 0; i < names.size(); i++) real.emplace(keyed[i].first, &names[i]);
	const uint32_t t1 = now(opt);
	r.listMs = t1 - t0;
	if (isCancelled(opt)) { r.cancelled = true; return r; }

	// ---- 2. the manifests of THIS device (a record for the other device comes back in corrupt[]: a copied card is foreign) ----
	ManifestList ml = listManifests(root, device, opt.ops);
	r.manifestsTruncated = ml.truncated;
	r.corrupt = (int)ml.corrupt.size();
	r.manifests = (int)ml.manifests.size();
	const uint32_t t2 = now(opt);
	r.manifestMs = t2 - t1;
	if (isCancelled(opt)) { r.cancelled = true; return r; }

	std::unordered_set<std::string> covered; // folded names of every folder a manifest lists, installed or not
	for (const Manifest& m : ml.manifests) {
		const std::string slugKey = foldKeyUnicode(m.slug);
		std::string primary;       // the real folder name of the app's own folder
		std::string fallbackName;  // when apps/ could not be listed, the first listed dir as the manifest spells it
		bool any = false;
		for (const ManifestDir& d : m.dirs) {
			if (!d.valid) continue;
			const std::string name = dirOf(d.path);
			if (name.empty()) continue;
			const std::string key = foldKeyUnicode(name);
			covered.insert(key);
			if (fallbackName.empty()) fallbackName = name;
			auto it = real.find(key);
			if (it == real.end()) continue;
			any = true;
			if (primary.empty() || key == slugKey) primary = *it->second; // the folder named like the slug wins, else the first one found
		}
		if (!r.listed && primary.empty()) { primary = fallbackName; any = !primary.empty(); } // cannot tell: trust the record
		if (!any || primary.empty()) {
			r.stale++;
			LOG("scan[%s]: manifest %s lists no folder that is still on the device (ignored)", device.c_str(), m.slug.c_str());
			continue;
		}
		if (r.apps.size() >= opt.maxApps) { r.foldersTruncated = true; continue; }
		ScanApp a;
		a.dir = primary;
		a.manifestSlug = m.slug;
		a.version = m.version;
		if (a.version.empty()) { // no version in the record: the meta.xml may have one (one open)
			MetaInfo mi;
			r.metaOpened++;
			const MetaRead mr = readMeta(appsDir, primary, opt.ops, mi);
			if (mr == MetaRead::Found) {
				a.hasMeta = true;
				if (mi.hasVersion) a.version = mi.version;
				if (mi.hasName) a.name = mi.name;
			} else if (mr == MetaRead::Unreadable) {
				a.metaUnreadable = true;
			}
		}
		r.apps.push_back(std::move(a));
	}

	// ---- 3. every other folder: hand installs ----
	const uint32_t t3 = now(opt);
	for (const std::string& n : names) {
		if (isCancelled(opt)) { r.cancelled = true; break; }
		if (skipFolder(n) || covered.count(foldKeyUnicode(n))) continue;
		if (r.apps.size() >= opt.maxApps) { r.foldersTruncated = true; break; }
		ScanApp a;
		a.dir = n;
		MetaInfo mi;
		r.metaOpened++;
		const MetaRead mr = readMeta(appsDir, n, opt.ops, mi);
		if (mr == MetaRead::Found) {
			a.hasMeta = true;
			if (mi.hasName) a.name = mi.name;
			if (mi.hasVersion) a.version = mi.version;
		} else if (mr == MetaRead::Unreadable) {
			a.metaUnreadable = true; // still a folder (the open found something), just no name or version: matched, but never "Update available"
		} else if (mr == MetaRead::NotThere) {
			// No meta.xml: a folder without one, or a plain file in apps/. Only a folder counts.
			FileStat st;
			r.statCalls++;
			if (presenceOf(appsDir + "/" + n, opt.ops, &st) != Presence::Present || !st.isDir) continue;
		}
		r.apps.push_back(std::move(a));
	}
	const uint32_t t4 = now(opt);
	r.metaMs = t4 - t3;
	r.totalMs = t4 - t0;
	if (r.cancelled) return r;
	LOG("scan[%s]: %zu app(s) (%d with a manifest, %d hand-installed) from %d folder(s); %d manifest(s), %d unusable, %d stale; %d meta.xml open(s), %d stat(s)%s%s%s; "
	    "%u ms total (list %u, manifests %u, folders %u)",
	    device.c_str(), r.apps.size(), (int)std::count_if(r.apps.begin(), r.apps.end(), [](const ScanApp& a) { return !a.manifestSlug.empty(); }),
	    (int)std::count_if(r.apps.begin(), r.apps.end(), [](const ScanApp& a) { return a.manifestSlug.empty(); }), r.folders, r.manifests, r.corrupt,
	    r.stale, r.metaOpened, r.statCalls, r.listed ? "" : "; apps/ could not be listed", r.foldersTruncated ? "; TOO MANY FOLDERS (truncated)" : "",
	    r.manifestsTruncated ? "; MANIFEST LIST TRUNCATED" : "", (unsigned)r.totalMs, (unsigned)r.listMs, (unsigned)r.manifestMs, (unsigned)r.metaMs);
	return r;
}

// ---- the index ------------------------------------------------------------------------------------------------------------------

AppStatus statusFor(const std::string& installed, const std::string& catalog) {
	switch (compareVersions(installed, catalog)) {
	case VersionRelation::Same:
	case VersionRelation::CatalogOlder: return AppStatus::Installed;
	case VersionRelation::CatalogNewer:
	case VersionRelation::Different: return AppStatus::UpdateAvailable;
	}
	return AppStatus::Installed;
}

void InstalledIndex::beginScan(uint32_t epoch) {
	apps_.clear();
	apps_.shrink_to_fit();
	rebuildLookup();
	ownershipKnown_ = true;
	epoch_ = epoch;
	state_ = State::Scanning;
}

void InstalledIndex::clear() {
	apps_.clear();
	apps_.shrink_to_fit();
	rebuildLookup();
	ownershipKnown_ = true;
	state_ = State::Idle;
}

bool InstalledIndex::applyScan(ScanResult&& r, uint32_t currentEpoch, const CatalogRefs& refs) {
	if (r.cancelled || r.epoch != currentEpoch || state_ != State::Scanning || r.epoch != epoch_) {
		LOG("scan[%s]: result dropped (%s)", r.device.c_str(), r.cancelled ? "cancelled" : r.epoch != currentEpoch ? "the apps device changed meanwhile" : "no scan is waiting for it");
		return false;
	}
	apps_.clear();
	apps_.reserve(r.apps.size());
	for (ScanApp& a : r.apps) {
		InstalledApp ia;
		static_cast<ScanApp&>(ia) = std::move(a);
		apps_.push_back(std::move(ia));
	}
	ownershipKnown_ = !r.foldersTruncated && !r.manifestsTruncated;
	state_ = State::Ready;
	rematch(refs);
	return true;
}

void InstalledIndex::scanFailed() {
	apps_.clear();
	rebuildLookup();
	state_ = State::Ready;
	ownershipKnown_ = false;
}

void InstalledIndex::rematch(const CatalogRefs& refs) {
	std::unordered_set<std::string> claimed; // catalog slugs (folded) that an entry already matched
	auto apply = [&](InstalledApp& a, const CatalogRef& c) {
		a.slug = c.slug;
		a.catalogVersion = c.version;
		// An unreadable meta.xml means an UNKNOWN version, which is not the same as a missing one: no false "Update available".
		a.status = a.metaUnreadable && a.version.empty() ? AppStatus::Installed : statusFor(a.version, c.version);
		a.updatable = a.status == AppStatus::UpdateAvailable && c.installable && ownershipKnown_;
	};
	auto reset = [](InstalledApp& a) {
		a.slug.clear();
		a.catalogVersion.clear();
		a.status = AppStatus::NotInCatalog;
		a.updatable = false;
	};
	// Pass 1: apps with a manifest, by the manifest's slug. A slug that is not in the catalog (the app left it) stays unmatched.
	for (InstalledApp& a : apps_) {
		reset(a);
		if (!a.hasManifest()) continue;
		const std::string key = foldKey(a.manifestSlug);
		auto it = refs.find(key);
		if (it == refs.end() || claimed.count(key)) continue;
		claimed.insert(key);
		apply(a, it->second);
	}
	// Pass 2: the rest by folder name == slug.
	for (InstalledApp& a : apps_) {
		if (a.hasManifest()) continue;
		const std::string key = foldKey(a.dir);
		auto it = refs.find(key);
		if (it == refs.end() || claimed.count(key)) continue;
		claimed.insert(key);
		apply(a, it->second);
	}
	rebuildLookup();
}

void InstalledIndex::rebuildLookup() {
	bySlug_.clear();
	updates_ = matched_ = 0;
	for (size_t i = 0; i < apps_.size(); i++) {
		const InstalledApp& a = apps_[i];
		if (a.slug.empty()) continue;
		bySlug_[a.slug] = i;
		matched_++;
		if (a.updatable) updates_++;
	}
}

const InstalledApp* InstalledIndex::find(const std::string& slug) const {
	auto it = bySlug_.find(slug);
	return it == bySlug_.end() ? nullptr : &apps_[it->second];
}

void InstalledIndex::jobInstalled(const std::string& slug, const std::string& dir, const std::string& version, const CatalogRefs& refs) {
	if (state_ == State::Idle) return; // no apps device: nothing is shown
	const std::string slugKey = foldKey(slug), dirKey = foldKeyUnicode(dir.empty() ? slug : dir);
	InstalledApp* at = nullptr;
	for (InstalledApp& a : apps_)
		if (a.hasManifest() && foldKey(a.manifestSlug) == slugKey) { at = &a; break; }
	if (!at)
		for (InstalledApp& a : apps_)
			if (!a.hasManifest() && foldKeyUnicode(a.dir) == dirKey) { at = &a; break; } // the hand install this update turned into an OpenShop one
	if (!at) {
		apps_.emplace_back();
		at = &apps_.back();
	}
	at->dir = dir.empty() ? slug : dir;
	at->manifestSlug = slug;
	at->version = version;
	at->metaUnreadable = false;
	// meta.xml facts of a hand install no longer matter (the manifest's version is the installed one); keep the name for "not in catalog".
	if (state_ == State::Scanning) return; // the scan that is out will see the new state itself (the job ran before it was queued)
	rematch(refs);
}

void InstalledIndex::jobDeleted(const std::string& slug, const std::string& remainingDir, const CatalogRefs& refs) {
	if (state_ == State::Idle) return;
	const std::string key = foldKey(slug), keep = remainingDir.empty() ? std::string() : foldKeyUnicode(remainingDir);
	for (auto it = apps_.begin(); it != apps_.end();) {
		InstalledApp& a = *it;
		if (!((a.hasManifest() && foldKey(a.manifestSlug) == key) || foldKey(a.slug) == key)) { ++it; continue; }
		if (!keep.empty() && foldKeyUnicode(a.dir) == keep) {
			// The folder is still on the device: it is a hand install now (its manifest is gone), and its version is unknown until a
			// rescan reads its meta.xml (which Delete may have removed too).
			a.manifestSlug.clear();
			a.version.clear();
			a.hasMeta = false;
			++it;
		} else {
			it = apps_.erase(it);
		}
	}
	if (state_ == State::Scanning) return; // the scan that is out sees the card as it is now
	rematch(refs);
}

JobId applyFinishedJobs(InstalledIndex& ix, const JobSnapshot& snap, JobId lastSeen, const std::string& appsDeviceId, const CatalogRefs& refs) {
	JobId newest = lastSeen;
	for (auto it = snap.history.rbegin(); it != snap.history.rend(); ++it) {
		const JobView& v = *it;
		if (v.id <= lastSeen) continue;
		newest = std::max(newest, v.id);
		if (v.state != JobState::Done || v.internal) continue;
		if (!v.device.empty() && v.device != appsDeviceId) continue; // a job of another device: not shown
		if (v.kind == JobKind::Install || v.kind == JobKind::Update) {
			if (v.slug.empty() || v.slug.rfind("devjob", 0) == 0) continue;
			ix.jobInstalled(v.slug, v.dir, v.version, refs);
			LOG("index: %s %s, now %s in apps/%s%s", v.slug.c_str(), v.kind == JobKind::Update ? "updated" : "installed", v.version.c_str(), v.dir.c_str(),
			    ix.find(v.slug) ? "" : " (not matched to the catalog)");
		} else if (v.kind == JobKind::Delete) {
			// Increment 12: Delete reports the app folder it left behind (user files kept), which stays as a hand install; "" until then.
			ix.jobDeleted(v.slug, std::string(), refs);
		}
	}
	return newest;
}

} // namespace install
