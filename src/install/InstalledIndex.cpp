// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/InstalledIndex.h"

#include <algorithm>
#include <set>
#include <unordered_set>

#include "core/Log.h"
#include "core/PathRoot.h"
#include "install/Jobs.h"
#include "install/Journal.h"
#include "install/RecordIo.h"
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

// The ownership lookup the Delete facts need, WITHOUT the per-file index of every manifest (that would cost tens of MB on the Wii for a few
// numbers): the app dirs of every manifest, and only the paths OUTSIDE apps/ (files and created dirs), which are few.
ManifestIndex liteIndex(const std::vector<Manifest>& all) {
	ManifestIndex ix;
	for (const Manifest& m : all) {
		for (const ManifestDir& d : m.dirs) indexAddClaim(ix, d.path, m.slug, true); // every path claims, valid or not (see buildManifestIndex)
		for (const ManifestPath& p : m.createdDirs) indexAddClaim(ix, p.path, m.slug, false);
		for (const ManifestFile& f : m.files) indexAddClaim(ix, f.path, m.slug, false);
	}
	return ix;
}

constexpr size_t kLeftoverLookMax = 256; // entries of a folder's top level looked at before the leftover check gives up ("unknown")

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
	if (!ml.listed) { // not listed is "no apps recorded" only when installed/ is really absent
		const Presence ip = presenceOf(rec::installedDir(root), opt.ops);
		r.recordsListFailed = ip != Presence::Absent;
	}
	r.journalUnreadable = journalState(root, device, opt.ops) == JournalState::Unreadable;
	r.corrupt = (int)ml.corrupt.size();
	for (const std::string& c : ml.corrupt)
		if (r.corruptRecords.size() < 8) r.corruptRecords.push_back(manifestRelPath(c));
	r.manifests = (int)ml.manifests.size();
	const uint32_t t2 = now(opt);
	r.manifestMs = t2 - t1;
	if (isCancelled(opt)) { r.cancelled = true; return r; }

	std::unordered_set<std::string> covered; // folded names of every folder a manifest lists, installed or not
	const ManifestIndex lite = liteIndex(ml.manifests);
	Ownership own;
	own.known = !ml.truncated && ml.corrupt.empty() && !r.recordsListFailed; // an unreadable record could own anything: Delete's dialogs then offer nothing
	own.others = &lite;
	// Delete's L3 check (a folder not named like the app qualifies for "Everything" only while one of its listed files is still there): a stat or two.
	const FsView fsView = [&](const std::string& rel) {
		FileStat st;
		switch (presenceOf(root + "/" + rel, opt.ops, &st)) {
		case Presence::Absent: return PathKind::Absent;
		case Presence::Error: return PathKind::Error;
		case Presence::Present: break;
		}
		return st.isLink ? PathKind::Link : st.isDir ? PathKind::Dir : PathKind::File;
	};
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
		own.exceptSlug = m.slug;
		a.facts = deleteFacts(m, own, fsView);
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
			// A folder without a meta.xml: is it what a partial Delete leaves (the user's own files, nothing that runs)? A bounded look at its top level: it
			// stops at the first boot file (not a leftover) and after kLeftoverLookMax entries (unknown, so NOT a leftover: only evidence marks one).
			r.folderListings++;
			bool boot = false;
			size_t seen = 0;
			const bool opened = forEachEntry(appsDir + "/" + n, [&](const std::string& e) {
				const std::string k = foldKey(e);
				if (k == "boot.dol" || k == "boot.elf") { boot = true; return false; }
				return ++seen < kLeftoverLookMax;
			}, opt.ops);
			a.leftoverCandidate = opened && !boot && seen < kLeftoverLookMax;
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
	revision_++;
	apps_.clear();
	apps_.shrink_to_fit();
	rebuildLookup();
	ownershipKnown_ = true;
	recordsReadable_ = true;
	recordsTruncated_ = false;
	recordsListFailed_ = journalUnreadable_ = false;
	corruptRecords_.clear();
	epoch_ = epoch;
	state_ = State::Scanning;
}

void InstalledIndex::clear() {
	revision_++;
	apps_.clear();
	apps_.shrink_to_fit();
	rebuildLookup();
	ownershipKnown_ = true;
	recordsReadable_ = true;
	recordsTruncated_ = false;
	recordsListFailed_ = journalUnreadable_ = false;
	corruptRecords_.clear();
	state_ = State::Idle;
}

bool InstalledIndex::applyScan(ScanResult&& r, uint32_t currentEpoch, const CatalogRefs& refs) {
	revision_++;
	if (r.refresh) {
		// A quiet re-scan: it replaces the list in place, but only into a Ready index of the same device epoch. During a full scan it is dropped
		// (that scan reads the card as it is now), and after a switch it is stale.
		if (r.cancelled || r.epoch != currentEpoch || state_ != State::Ready || r.epoch != epoch_) {
			LOG("scan[%s]: refresh dropped (%s)", r.device.c_str(), r.cancelled ? "cancelled" : r.epoch != currentEpoch ? "the apps device changed meanwhile" : "no index to refresh");
			return false;
		}
	} else if (r.cancelled || r.epoch != currentEpoch || state_ != State::Scanning || r.epoch != epoch_) {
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
	recordsReadable_ = !r.manifestsTruncated && r.corrupt == 0 && !r.recordsListFailed && !r.journalUnreadable;
	recordsTruncated_ = r.manifestsTruncated;
	recordsListFailed_ = r.recordsListFailed;
	journalUnreadable_ = r.journalUnreadable;
	corruptRecords_ = std::move(r.corruptRecords);
	state_ = State::Ready;
	rematch(refs);
	return true;
}

void InstalledIndex::scanFailed() {
	revision_++;
	apps_.clear();
	rebuildLookup();
	state_ = State::Ready;
	ownershipKnown_ = false;
	recordsReadable_ = false;
	recordsTruncated_ = true; // nothing is known (the list is empty, so no app can be asked about anyway)
	recordsListFailed_ = journalUnreadable_ = false;
	corruptRecords_.clear();
}

void InstalledIndex::rematch(const CatalogRefs& refs) {
	revision_++;
	std::unordered_set<std::string> claimed; // catalog slugs (folded) that an entry already matched
	auto apply = [&](InstalledApp& a, const CatalogRef& c) {
		a.slug = c.slug;
		a.catalogVersion = c.version;
		// A leftover (a folder named like the app with nothing of the app in it) is not an installed app (D2): never an update.
		if (a.leftoverCandidate && !a.hasManifest()) {
			a.leftover = true;
			a.status = AppStatus::Installed;
			a.updatable = false;
			return;
		}
		// An unreadable meta.xml means an UNKNOWN version, which is not the same as a missing one: no false "Update available".
		a.status = a.metaUnreadable && a.version.empty() ? AppStatus::Installed : statusFor(a.version, c.version);
		a.updatable = a.status == AppStatus::UpdateAvailable && c.installable && ownershipKnown_;
	};
	auto reset = [](InstalledApp& a) {
		a.slug.clear();
		a.catalogVersion.clear();
		a.status = AppStatus::NotInCatalog;
		a.updatable = false;
		a.leftover = false;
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

const InstalledApp* InstalledIndex::findByDir(const std::string& dir) const {
	const std::string key = foldKeyUnicode(dir);
	for (const InstalledApp& a : apps_)
		if (foldKeyUnicode(a.dir) == key) return &a;
	return nullptr;
}

void InstalledIndex::jobInstalled(const std::string& slug, const std::string& dir, const std::string& version, const CatalogRefs& refs) {
	revision_++;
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
	at->leftoverCandidate = false;
	at->facts = DeleteFacts(); // unknown until the quiet re-scan after this job has read the new record
	// meta.xml facts of a hand install no longer matter (the manifest's version is the installed one); keep the name for "not in catalog".
	if (state_ == State::Scanning) return; // the scan that is out will see the new state itself (the job ran before it was queued)
	rematch(refs);
}

void InstalledIndex::jobDeleted(const std::string& slug, const std::string& remainingDir, const std::string& deletedDir, const CatalogRefs& refs) {
	revision_++;
	if (state_ == State::Idle) return;
	const std::string key = foldKey(slug), keep = remainingDir.empty() ? std::string() : foldKeyUnicode(remainingDir);
	const std::string dirKey = deletedDir.empty() ? std::string() : foldKeyUnicode(deletedDir);
	for (auto it = apps_.begin(); it != apps_.end();) {
		InstalledApp& a = *it;
		// An entry belongs to the job by its slug. A job with NO slug (a "Not in catalog" folder, Increment 12 review M2) belongs to the entry of the folder it
		// was asked about and to no other: never "every entry without a slug".
		bool mine = false;
		if (!slug.empty()) mine = (a.hasManifest() && foldKey(a.manifestSlug) == key) || (!a.slug.empty() && foldKey(a.slug) == key);
		else mine = !dirKey.empty() && !a.hasManifest() && foldKeyUnicode(a.dir) == dirKey;
		if (!mine) { ++it; continue; }
		if (!keep.empty() && foldKeyUnicode(a.dir) == keep) {
			// The folder is still on the device: it is a hand install now (its manifest is gone), and its version is unknown until a
			// rescan reads its meta.xml (which Delete may have removed too). Until then it is NOT marked a leftover (D2) without evidence: the folder may hold a boot.dol
			// of the user's own, and "Reinstall" must never show for one. Its version is unknown (Installed, never "Update to...") until the quiet re-scan has looked.
			a.manifestSlug.clear();
			a.version.clear();
			a.hasMeta = false;
			a.leftoverCandidate = false; // no evidence yet (the folder may hold a boot.dol of the user's own): the quiet re-scan decides; never "Reinstall" before it has looked
			a.metaUnreadable = true;     // version unknown, so no "Update to..." either (statusFor is not asked: Installed until the re-scan)
			a.facts = DeleteFacts();
			++it;
		} else {
			it = apps_.erase(it);
		}
	}
	if (state_ == State::Scanning) return; // the scan that is out sees the card as it is now
	rematch(refs);
}

std::vector<std::string> replaceWantedDirs(const std::vector<std::string>& subdirectories, const std::string& slug) {
	std::vector<std::string> out;
	std::set<std::string> seen;
	auto add = [&](const std::string& n) {
		if (!n.empty() && seen.insert(claimKey(n)).second) out.push_back(n);
	};
	for (const std::string& h : subdirectories) {
		size_t b = 0;
		while (b < h.size() && (h[b] == '/' || h[b] == '\\')) b++;
		const std::string rest = h.substr(b);
		if (rest.size() < 5 || !pathroot::equalsNoCase(rest.substr(0, 4), "apps") || (rest[4] != '/' && rest[4] != '\\')) continue;
		const size_t e = rest.find_first_of("/\\", 5);
		const std::string name = rest.substr(5, e == std::string::npos ? e : e - 5);
		if (isAppDirPath("apps/" + name)) add(name);
	}
	if (!slug.empty()) add(slug);
	return out;
}

std::vector<ReplaceOwner> replaceOwnersOf(const InstalledIndex& ix, const std::string& newSlug, const std::vector<std::string>& wanted,
                                          const std::function<std::string(const InstalledApp&)>& nameOf) {
	std::vector<ReplaceOwner> out;
	if (!ix.ready() || wanted.empty()) return out;
	std::set<std::string> want;
	for (const std::string& w : wanted) want.insert(claimKey("apps/" + w));
	for (const InstalledApp& a : ix.apps()) {
		if (!a.hasManifest() || !a.facts.known || foldKey(a.manifestSlug) == foldKey(newSlug)) continue;
		ReplaceOwner o;
		o.slug = a.manifestSlug;
		for (const std::string& d : a.facts.dirs) (want.count(claimKey("apps/" + d)) ? o.shared : o.others).push_back(d);
		if (o.shared.empty()) continue;
		o.name = nameOf ? nameOf(a) : std::string();
		if (o.name.empty()) o.name = !a.name.empty() ? a.name : !a.dir.empty() ? a.dir : a.manifestSlug;
		out.push_back(std::move(o));
	}
	std::sort(out.begin(), out.end(), [](const ReplaceOwner& x, const ReplaceOwner& y) { return foldKey(x.name) < foldKey(y.name) || (foldKey(x.name) == foldKey(y.name) && x.slug < y.slug); });
	return out;
}

std::vector<ReplaceOwner> replaceFileOnlyOf(const InstalledIndex& ix, const std::string& newSlug, const std::vector<std::string>& wanted,
                                            const std::function<std::string(const InstalledApp&)>& nameOf) {
	std::vector<ReplaceOwner> out;
	if (!ix.ready() || wanted.empty()) return out;
	for (const InstalledApp& a : ix.apps()) {
		if (!a.hasManifest() || !a.facts.known || foldKey(a.manifestSlug) == foldKey(newSlug)) continue;
		ReplaceOwner o;
		for (const std::string& w : wanted) {
			bool owns = false;
			for (const std::string& d : a.facts.dirs) owns = owns || claimKey("apps/" + d) == claimKey("apps/" + w);
			if (owns) continue; // an owner: replaceOwnersOf's
			bool keeps = false;
			for (const std::string& d : a.facts.dirs) keeps = keeps || claimedNameMatches(d, w); // a short alias of the folder
			for (const std::string& d : a.facts.claimedFolders) keeps = keeps || claimedNameMatches(d, w);
			if (keeps) o.shared.push_back(w);
		}
		if (o.shared.empty()) continue;
		o.slug = a.manifestSlug;
		o.name = nameOf ? nameOf(a) : std::string();
		if (o.name.empty()) o.name = !a.name.empty() ? a.name : !a.dir.empty() ? a.dir : a.manifestSlug;
		out.push_back(std::move(o));
	}
	std::sort(out.begin(), out.end(), [](const ReplaceOwner& x, const ReplaceOwner& y) { return foldKey(x.name) < foldKey(y.name) || (foldKey(x.name) == foldKey(y.name) && x.slug < y.slug); });
	return out;
}

JobId applyFinishedJobs(InstalledIndex& ix, const JobSnapshot& snap, JobId lastSeen, const std::string& appsDeviceId, const CatalogRefs& refs, int* applied) {
	JobId newest = lastSeen;
	for (auto it = snap.history.rbegin(); it != snap.history.rend(); ++it) {
		const JobView& v = *it;
		if (v.id <= lastSeen) continue;
		newest = std::max(newest, v.id);
		if (v.state != JobState::Done || v.internal) continue;
		if (!v.device.empty() && v.device != appsDeviceId) continue; // a job of another device: not shown
		if (v.kind == JobKind::Install || v.kind == JobKind::Update) {
			if (v.slug.empty() || v.slug.rfind("devjob", 0) == 0) continue;
			// Apps this job removed to use their folders (Increment 19) are gone first, then the new one appears (it may sit in the same folder).
			for (const ReplaceTarget& rt : v.replaced) {
				ix.jobDeleted(rt.slug, std::string(), std::string(), refs);
				if (applied) (*applied)++;
				LOG("index: %s was replaced by %s", rt.slug.c_str(), v.slug.c_str());
			}
			ix.jobInstalled(v.slug, v.dir, v.version, refs);
			if (applied) (*applied)++;
			LOG("index: %s %s, now %s in apps/%s%s", v.slug.c_str(), v.kind == JobKind::Update ? "updated" : "installed", v.version.c_str(), v.dir.c_str(),
			    ix.find(v.slug) ? "" : " (not matched to the catalog)");
		} else if (v.kind == JobKind::Delete) {
			// A Delete reports the app folder it left behind (user files kept) in `dir`; that folder stays as a hand install, "" = nothing left.
			ix.jobDeleted(v.slug, v.dir, v.deleteDir, refs);
			if (applied) (*applied)++;
			LOG("index: %s deleted%s%s", v.slug.c_str(), v.dir.empty() ? "" : ", the folder apps/", v.dir.empty() ? "" : (v.dir + " is still on the device").c_str());
		}
	}
	return newest;
}

} // namespace install
