// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/UninstallPlan.h"

#include <algorithm>
#include <set>

#include "core/Log.h"
#include "install/Rules.h"

namespace install {
namespace {
std::string lastSegment(const std::string& p) {
	const size_t s = p.rfind('/');
	return s == std::string::npos ? p : p.substr(s + 1);
}
size_t depthOf(const std::string& p) { return (size_t)std::count(p.begin(), p.end(), '/'); }

// Both ask the over-claiming index (claimKey) and BOTH of its lists: a path another record lists, or an app folder another record names, claims it
// whether it is asked about as a file or as a folder.
bool referencedByOthers(const Ownership& own, const std::string& path) {
	return own.others && !manifestsClaiming(*own.others, path, own.exceptSlug).empty();
}
bool dirClaimedByOthers(const Ownership& own, const std::string& dirPath) {
	return own.others && !manifestsClaiming(*own.others, dirPath, own.exceptSlug).empty();
}

// Deepest first; ties by the folded name, so the order is the same on every run.
void deepestFirst(std::vector<std::string>& v) {
	std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) {
		const size_t da = depthOf(a), db = depthOf(b);
		return da != db ? da > db : foldKeyUnicode(a) < foldKeyUnicode(b);
	});
}

bool dirEligible(const ManifestDir& d, const std::string& slug, const Ownership& own, const FsView& fs) {
	if (!own.known || !d.valid || !isAppDirPath(d.path)) return false;
	const std::string name = lastSegment(d.path);
	const bool ownName = foldKey(name) == foldKey(slug);
	if (!(d.created || d.adopted)) return false;
	if (d.adopted && !d.created && !ownName) return false; // "adopted" is the app's OWN folder; a record that says otherwise is not trusted
	if (dirClaimedByOthers(own, d.path)) return false;
	if (ownName) return true;
	for (const ManifestPath& f : d.files)
		if (f.valid && (!fs || fs(f.path) == PathKind::File)) return true; // the install itself staged a file here (and, when asked, it is still there)
	return false;
}

bool ioKind(PathKind k) { return k == PathKind::Error; }
} // namespace

namespace {
std::vector<std::string> eligibleOf(const Manifest& m, const Ownership& own, const FsView& fs) {
	std::vector<std::string> out;
	std::set<std::string> seen;
	for (const ManifestDir& d : m.dirs)
		if (dirEligible(d, m.slug, own, fs) && seen.insert(foldKeyUnicode(d.path)).second) out.push_back(d.path);
	return out;
}
} // namespace

std::vector<std::string> everythingEligible(const Manifest& m0, const Ownership& own, const FsView& fs) {
	Manifest m = m0;
	validateManifest(m);
	return eligibleOf(m, own, fs);
}

DeletePlan planDelete(const Manifest& m0, const Ownership& own, const FsView& fs, DeleteScope scope, const std::vector<std::string>* everythingShown) {
	DeletePlan plan;
	if (!own.known) {
		plan.refused = true;
		plan.refusal = "ownership of files on the device is not known (truncated or unreadable records)";
		return plan;
	}
	Manifest m = m0;
	validateManifest(m);
	std::set<std::string> seen; // folded paths already planned (a path listed twice, or in two lists, is planned once)
	auto skip = [&](const std::string& path, const std::string& why, bool io = false) {
		plan.skipped.push_back({path, why, io});
		LOG("delete %s: keeping %s (%s)", m.slug.c_str(), path.c_str(), why.c_str());
	};
	auto add = [&](DeleteOpKind k, const std::string& path) {
		if (!seen.insert(foldKeyUnicode(path)).second) return false;
		plan.ops.push_back({k, path});
		return true;
	};
	auto appDirKind = [&](const std::string& path, bool wantDir) -> PathKind {
		(void)wantDir;
		return fs ? fs(path) : PathKind::Dir;
	};

	// ---- 1. outside apps/: files, then the folders this install created ----
	for (const ManifestFile& f : m.files) {
		if (!f.valid) { skip(f.path, "not a valid path"); continue; }
		if (f.preexisting) { skip(f.path, "was there before OpenShop wrote it"); continue; }
		if (referencedByOthers(own, f.path)) { skip(f.path, "another app's record lists it"); continue; }
		if (add(DeleteOpKind::File, f.path)) plan.outsideFiles++;
	}
	{
		std::vector<std::string> dirs;
		for (const ManifestPath& p : m.createdDirs) {
			if (!p.valid) { skip(p.path, "not a valid path"); continue; }
			if (referencedByOthers(own, p.path)) { skip(p.path, "another app's record lists it"); continue; }
			dirs.push_back(p.path);
		}
		deepestFirst(dirs);
		for (const std::string& d : dirs) add(DeleteOpKind::EmptyDir, d);
	}

	// ---- 2. each app dir ----
	std::set<std::string> dirSeen;
	for (const ManifestDir& d : m.dirs) {
		if (!d.valid) { skip(d.path, "not a valid app folder"); continue; }
		if (!dirSeen.insert(foldKeyUnicode(d.path)).second) continue;
		bool shownOk = true; // review M3: only the folders the dialog offered
		if (everythingShown) {
			shownOk = false;
			for (const std::string& n : *everythingShown)
				if (foldKeyUnicode(n) == foldKeyUnicode(lastSegment(d.path))) shownOk = true;
		}
		const bool eligible = shownOk && dirEligible(d, m.slug, own, fs);
		if (scope == DeleteScope::Everything && eligible) {
			const PathKind k = appDirKind(d.path, true);
			if (k == PathKind::Absent) continue;
			if (k != PathKind::Dir) { skip(d.path, k == PathKind::Link ? "is a link, not a folder" : k == PathKind::File ? "is a file, not a folder" : "could not be read", ioKind(k)); continue; }
			if (add(DeleteOpKind::Tree, d.path)) plan.treeDirs.push_back(d.path);
			continue;
		}
		if (scope == DeleteScope::Everything) {
			plan.downgraded.push_back(d.path);
			LOG("delete %s: %s does not qualify for \"Everything\" (created %d, adopted %d, offered %d); only what OpenShop installed is removed there", m.slug.c_str(), d.path.c_str(),
			    (int)d.created, (int)d.adopted, (int)shownOk);
		}
		for (const ManifestPath& f : d.files) {
			if (!f.valid) { skip(f.path, "not a valid path"); continue; }
			if (referencedByOthers(own, f.path)) { skip(f.path, "another app's record lists it"); continue; }
			add(DeleteOpKind::File, f.path);
		}
		std::vector<std::string> subs;
		for (const ManifestPath& s : d.createdSubdirs) {
			if (!s.valid) { skip(s.path, "not a valid path"); continue; }
			if (referencedByOthers(own, s.path)) { skip(s.path, "another app's record lists it"); continue; }
			subs.push_back(s.path);
		}
		deepestFirst(subs);
		for (const std::string& s : subs) add(DeleteOpKind::EmptyDir, s);
		if (d.created && !dirClaimedByOthers(own, d.path)) {
			const PathKind k = appDirKind(d.path, true);
			if (k == PathKind::Dir) add(DeleteOpKind::EmptyDir, d.path);
			else if (k != PathKind::Absent) skip(d.path, k == PathKind::Link ? "is a link, not a folder" : k == PathKind::File ? "is a file, not a folder" : "could not be read", ioKind(k));
		} else if (!d.created) {
			skip(d.path, "was there before OpenShop installed the app");
		} else {
			skip(d.path, "another app's record names this folder");
		}
	}
	return plan;
}

DeletePlan planDeleteNoManifest(const std::string& dirName, const std::string& slug, const Ownership& own, const FsView& fs) {
	DeletePlan plan;
	auto refuse = [&](const std::string& why) {
		plan.refused = true;
		plan.refusal = why;
		LOG("delete (no record) apps/%s: refused: %s", dirName.c_str(), why.c_str());
		return plan;
	};
	if (!own.known) return refuse("ownership of files on the device is not known (truncated or unreadable records)");
	const std::string path = "apps/" + dirName;
	// "apps/<one segment>" in normal form, never OpenShop's own folder or __MACOSX; the same test the manifest loader applies to dirs[].
	if (dirName.empty() || dirName.find('/') != std::string::npos || !isAppDirPath(path)) return refuse("not an app folder name");
	if (!slug.empty() && foldKey(dirName) != foldKey(slug)) return refuse("the folder's name is not the app's");
	if (dirClaimedByOthers(own, path)) return refuse("another app's record names this folder");
	const PathKind k = fs ? fs(path) : PathKind::Dir;
	if (k == PathKind::Absent) return plan; // nothing to do
	if (k != PathKind::Dir) {
		plan.skipped.push_back({path, k == PathKind::Link ? "is a link, not a folder" : k == PathKind::File ? "is a file, not a folder" : "could not be read", ioKind(k)});
		return plan;
	}
	plan.ops.push_back({DeleteOpKind::Tree, path});
	plan.treeDirs.push_back(path);
	return plan;
}

DeleteFacts deleteFacts(const Manifest& m, const Ownership& own, const FsView& fs) {
	DeleteFacts f;
	for (const ManifestDir& d : m.dirs)
		if (d.valid && foldKey(lastSegment(d.path)) != foldKey(m.slug)) f.leavesElsewhere = true;
	for (const ManifestFile& x : m.files)
		if (x.valid && !x.preexisting) f.leavesElsewhere = true;
	if (!own.known) return f; // unknown ownership: the dialogs offer nothing (and `known` stays false)
	f.known = true;
	std::set<std::string> seen;
	for (const ManifestDir& d : m.dirs)
		if (d.valid && seen.insert(foldKeyUnicode(d.path)).second) f.dirs.push_back(lastSegment(d.path));
	for (const std::string& p : eligibleOf(m, own, fs)) f.everythingDirs.push_back(lastSegment(p));
	std::set<std::string> files;
	for (const ManifestFile& x : m.files)
		if (x.valid && !x.preexisting && !referencedByOthers(own, x.path) && files.insert(foldKeyUnicode(x.path)).second) f.outsideFiles++;
	return f;
}

} // namespace install
