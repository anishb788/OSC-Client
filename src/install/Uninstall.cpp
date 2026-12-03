// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/Uninstall.h"

#include <algorithm>

#include "core/Log.h"
#include "core/NameRules.h"
#include "install/Manifest.h"
#include "install/Journal.h"
#include "install/RecordIo.h"
#include "install/Rules.h"
#include "install/UninstallPlan.h"

namespace install {

namespace {
PathKind kindOf(const std::string& abs, const FileOps& ops) {
	FileStat st;
	switch (presenceOf(abs, ops, &st)) {
	case Presence::Absent: return PathKind::Absent;
	case Presence::Error: return PathKind::Error;
	case Presence::Present: break;
	}
	return st.isLink ? PathKind::Link : st.isDir ? PathKind::Dir : PathKind::File;
}

DeleteOutcome fail(DeleteError e, bool changed = false) {
	DeleteOutcome o;
	o.state = DeleteOutcome::State::Failed;
	o.error = e;
	o.cardMaybeChanged = changed;
	return o;
}
} // namespace

std::string deleteGuardFor(const std::string& root, const std::string& rel, DeleteOpKind kind) {
	if (root.empty()) return {};
	const EntryName e = validateEntryName(rel);
	if (!e.ok || e.isDir || e.relPath != rel) return {}; // normal form only
	const std::vector<std::string>& seg = e.segments;
	if (isOwnRoot(rel)) return {};                       // apps/OpenShop and everything below it
	const bool inApps = isAppsRoot(seg[0]);
	switch (kind) {
	case DeleteOpKind::Tree:
		return isAppDirPath(rel) ? root + "/apps" : std::string();
	case DeleteOpKind::File:
		if (inApps) return isTargetFilePath(rel) ? root + "/apps/" + seg[1] : std::string();
		return isOutsideFilePath(rel) ? root + "/" + seg[0] : std::string();
	case DeleteOpKind::EmptyDir:
		if (inApps) {
			if (isAppDirPath(rel)) return root + "/apps"; // the app folder itself
			return isTargetPath(rel) ? root + "/apps/" + seg[1] : std::string();
		}
		if (!isOutsidePath(rel)) return {};
		return seg.size() >= 2 ? root + "/" + seg[0] : root; // "<root>/Snes9xRX": EmptyDir may name the root itself
	}
	return {};
}

DeleteOutcome runDelete(const DeleteRequest& req, const DeleteEnv& env) {
	const std::string& root = env.root;
	if (root.empty() || (env.device != "sd" && env.device != "usb")) return fail(DeleteError::Unavailable);
	if (!req.slug.empty() && !isValidSlug(req.slug)) return fail(DeleteError::NoRecord);
	if (req.slug.empty() && !req.deleteWhole) return fail(DeleteError::NoRecord);

	// ---- an install journal: a readable one is an interrupted install that the next start recovers (nothing is deleted under it) ----
	const JournalState js = journalState(root, env.device, env.ops);
	if (js == JournalState::Readable) {
		LOG("delete %s: an interrupted install is waiting for recovery; nothing is deleted", req.slug.c_str());
		return fail(DeleteError::JournalPending);
	}

	// ---- who owns what on this device: one fresh listing ----
	ManifestList all = listManifests(root, env.device, env.ops);
	// DAMAGE (user decisions 2026-12-02, D1 and the second one): anything that makes "what do other apps own?" unanswerable or that leaves an unfinished
	// install unreadable. The ONLY delete still allowed then is the confirmed WHOLE-FOLDER delete of the app's own folder apps/<dir>, <dir> equal to the slug.
	DeleteDamage dmg;
	dmg.tooMany = all.truncated;
	if (all.truncated) LOG("delete %s: the app records on %s are too many to read completely; ownership is unknown", req.slug.c_str(), root.c_str());
	if (!all.listed) {
		// Not listed is "no apps recorded" only when installed/ is really absent.
		const Presence ip = presenceOf(rec::installedDir(root), env.ops);
		if (ip != Presence::Absent) {
			dmg.listing = true;
			LOG("delete %s: installed/ is %s but cannot be listed; ownership is unknown", req.slug.c_str(), ip == Presence::Present ? "there" : "not readable");
		}
	}
	// Records that cannot be read (junk, cut short, another device's): they could name ANY folder.
	for (const std::string& c : all.corrupt) {
		if (dmg.records.size() >= 8) break;
		dmg.records.push_back(manifestRelPath(c));
	}
	dmg.journal = js == JournalState::Unreadable;
	const bool damaged = dmg.any();
	auto failU = [&](DeleteError e, bool changed = false) { // the damage is named in every refusal it caused or accompanies
		DeleteOutcome o = fail(e, changed);
		o.damage = dmg;
		o.unreadable = dmg.records;
		return o;
	};
	if (damaged) {
		LOG("delete %s: damaged state (%zu unreadable record(s)%s%s%s%s%s)", req.slug.c_str(), all.corrupt.size(), dmg.records.empty() ? "" : ", first ",
		    dmg.records.empty() ? "" : dmg.records[0].c_str(), dmg.listing ? ", records folder not listable" : "", dmg.tooMany ? ", too many records" : "",
		    dmg.journal ? ", install journal unreadable" : "");
		const bool wholeOk = req.deleteWhole && !req.slug.empty() && !req.dir.empty() && foldKey(req.dir) == foldKey(req.slug);
		if (!wholeOk) {
			LOG("delete %s: nothing is deleted (only the confirmed whole-folder delete of apps/<name of the app> is possible in this state)", req.slug.c_str());
			return failU(DeleteError::RecordsUnreadable);
		}
		// An unreadable journal may be the one of this very app's install: with its text readable and naming the app or the folder, nothing is deleted.
		if (dmg.journal && journalTextNames(root, req.slug, req.dir, env.ops)) {
			LOG("delete %s: the install journal cannot be read and names this app or its folder; nothing is deleted", req.slug.c_str());
			return failU(DeleteError::JournalNamesApp);
		}
	}

	const Manifest* own = nullptr;
	std::vector<Manifest> others;
	for (const Manifest& m : all.manifests) {
		if (!req.slug.empty() && foldKey(m.slug) == foldKey(req.slug) && !own) own = &m;
		else others.push_back(m);
	}
	const ManifestIndex idx = buildManifestIndex(others);
	if (damaged && own) { // L1: the whole-folder delete leaves what the app's own, readable record lists elsewhere
		Manifest o = *own;
		validateManifest(o);
		for (const ManifestDir& d : o.dirs)
			if (d.valid && foldKey(d.path.substr(d.path.rfind('/') + 1)) != foldKey(req.slug)) LOG("delete %s: the record also lists %s; it stays on the device", req.slug.c_str(), d.path.c_str());
		for (const ManifestFile& f : o.files)
			if (f.valid && !f.preexisting) LOG("delete %s: the record also lists %s; it stays on the device", req.slug.c_str(), f.path.c_str());
	}
	Ownership ownership;
	ownership.known = true;
	ownership.others = &idx;
	const FsView fsView = [&](const std::string& rel) { return kindOf(root + "/" + rel, env.ops); };

	DeletePlan plan;
	Manifest manifest; // a validated copy of the app's record
	bool recordPlan = false; // the plan comes from the record (else: the whole folder)
	if (own) {
		manifest = *own;
		validateManifest(manifest);
	}
	if (own && !damaged) {
		recordPlan = true;
		if (!req.dir.empty()) {
			bool listed = false;
			for (const ManifestDir& d : manifest.dirs)
				if (d.valid && foldKeyUnicode(d.path.substr(d.path.rfind('/') + 1)) == foldKeyUnicode(req.dir)) listed = true;
			if (!listed) {
				LOG("delete %s: the record no longer lists the folder %s the user was asked about; nothing is deleted", req.slug.c_str(), req.dir.c_str());
				return failU(DeleteError::RecordChanged);
			}
		}
		// "Everything" only for the folders the dialog offered it for (review M3) and that still qualify (the planner checks); never more than the spec asked.
		DeleteScope scope = req.scope;
		if (scope == DeleteScope::Everything && req.everythingDirs.empty()) {
			LOG("delete %s: \"Everything\" was asked for but the dialog offered it for no folder; removing only what OpenShop installed", req.slug.c_str());
			scope = DeleteScope::OnlyInstalled;
		}
		plan = planDelete(manifest, ownership, fsView, scope, &req.everythingDirs);
	} else {
		if (!req.deleteWhole) {
			LOG("delete %s: no record on %s and no whole-folder confirmation; nothing is deleted", req.slug.c_str(), env.device.c_str());
			return failU(DeleteError::NoRecord);
		}
		std::string dirName = req.dir;
		// The folder's real on-disk spelling (FAT is case-insensitive; an exact spelling is what the listing returns).
		if (auto real = findCaseInsensitive(root + "/apps", dirName, env.ops)) dirName = *real;
		plan = planDeleteNoManifest(dirName, req.slug, ownership, fsView);
		if (plan.refused) {
			// The reason is one of: not an app folder name (the UI can never ask for that), the name is not the app's, or another record names it.
			const bool owned = plan.refusal.find("another app's record") != std::string::npos;
			return failU(owned ? DeleteError::FolderOwned : DeleteError::NoRecord);
		}
	}
	if (plan.refused) return failU(DeleteError::RecordsUnreadable);
	if (damaged && plan.ops.empty() && plan.skipped.empty()) LOG("delete %s: the folder is already gone; only its record is left to remove", req.slug.c_str());
	// A delete with no record that found a link or a file where the folder should be has nothing it may remove: say so instead of "deleted".
	if (!recordPlan && plan.ops.empty() && !plan.skipped.empty()) return failU(DeleteError::Incomplete);

	// Plan-time problems that are about reading the card (not about a decision to keep something) stop the job before anything is removed.
	for (const DeleteSkip& s : plan.skipped)
		if (s.io) {
			LOG("delete %s: %s could not be read; nothing is deleted", req.slug.c_str(), s.path.c_str());
			return failU(DeleteError::Incomplete);
		}

	// ---- the commit phase ----
	if (env.enterCommit && !env.enterCommit()) {
		DeleteOutcome o;
		o.state = DeleteOutcome::State::Cancelled;
		return o;
	}
	DeleteOutcome out;
	out.skipped = plan.skipped.size();
	const size_t total = plan.ops.size() + 1;
	size_t step = 0;
	auto stoppedOutcome = [&](DeleteOutcome o) {
		LOG("delete %s: stopped (the app is closing); the record is kept, so Delete can be run again", req.slug.c_str());
		o.state = DeleteOutcome::State::Failed;
		o.error = DeleteError::Stopped;
		o.cardMaybeChanged = o.steps > 0;
		o.stopped = true;
		o.damage = dmg;
		o.unreadable = dmg.records;
		return o;
	};
	for (const DeleteOp& op : plan.ops) {
		if (env.stop && env.stop()) return stoppedOutcome(out);
		const std::string guard = deleteGuardFor(root, op.path, op.kind);
		if (guard.empty()) { // the plan and the executor disagree: never remove it
			LOG("delete %s: refused %s (not a path a delete may touch)", req.slug.c_str(), op.path.c_str());
			out.kept++;
			out.skipped++;
			continue;
		}
		const RemoveKind rk = op.kind == DeleteOpKind::File ? RemoveKind::File : op.kind == DeleteOpKind::EmptyDir ? RemoveKind::EmptyDir : RemoveKind::Tree;
		const RemoveResult r = removeTree(root + "/" + op.path, guard, env.removeRoots, env.ops, env.stop, rk);
		out.steps++;
		const char* what = "removed";
		if (r.stopped) { // the walk ended part-way (the app is closing): what is left is an ordinary smaller tree, and the record is still there
			out.files += r.files;
			out.dirs += r.dirs;
			return stoppedOutcome(out);
		}
		if (r.refused) { out.kept++; what = "kept (refused)"; LOG("delete %s: kept %s: %s", req.slug.c_str(), op.path.c_str(), r.error.c_str()); }
		else if (r.notEmpty) { out.kept++; what = "kept (not empty)"; }
		else if (!r.ok) { out.errors++; what = "FAILED"; LOG("delete %s: could not remove %s: %s", req.slug.c_str(), op.path.c_str(), r.error.c_str()); }
		else {
			out.files += r.files;
			out.dirs += r.dirs;
			if (op.kind == DeleteOpKind::Tree) out.trees++;
			if (!r.existed) what = "already gone";
		}
		if (env.progress) env.progress(++step, total);
		if (env.afterStep && env.afterStep(out.steps - 1, op.path + " " + what)) {
			out.stoppedByHook = true;
			out.state = DeleteOutcome::State::Failed;
			out.cardMaybeChanged = true;
			return out;
		}
	}
	if (out.errors) {
		LOG("delete %s: %zu removal(s) failed; the record is kept so Delete can be run again", req.slug.c_str(), out.errors);
		out.state = DeleteOutcome::State::Failed;
		out.error = DeleteError::Incomplete;
		out.cardMaybeChanged = true;
		return out;
	}
	// ---- the record, last ----
	if (own) { // (also after a whole-folder delete while other records are unreadable: this app's own, readable record goes with its folder)
		bool gone = removeManifest(root, manifest.slug, env.ops);
		if (!gone || presenceOf(manifestPath(root, manifest.slug), env.ops) != Presence::Absent) {
			// Another spelling of the slug may have been the file's name (a case-sensitive card).
			if (!req.slug.empty() && req.slug != manifest.slug) gone = removeManifest(root, req.slug, env.ops);
		}
		out.manifestRemoved = gone;
		if (!gone) {
			LOG("delete %s: the app's record could not be removed", req.slug.c_str());
			out.state = DeleteOutcome::State::Failed;
			out.error = DeleteError::Incomplete;
			out.cardMaybeChanged = true;
			return out;
		}
	}
	// The app's own record that could not be READ (installed/<slug>.json, case-insensitive): in the damaged state it is provably this app's own, so it goes with
	// the folder, only once the folder itself is gone. removeManifest -> rec::removeRecord is a plain remove of installed/<slug>.json (+ .bak, .tmp), safe because
	// the path is built from a slug that passed isValidSlug; it is not removeTree and has no deleteGuardFor.
	if (damaged && !recordPlan) {
		const bool folderGone = presenceOf(root + "/apps/" + (plan.treeDirs.empty() ? req.dir : plan.treeDirs[0].substr(5)), env.ops) == Presence::Absent;
		for (const std::string& c : all.corrupt) {
			if (!folderGone || req.slug.empty() || foldKey(c) != foldKey(req.slug)) continue;
			if (!removeManifest(root, c, env.ops)) {
				LOG("delete %s: the app's unreadable record %s could not be removed", req.slug.c_str(), c.c_str());
				out.state = DeleteOutcome::State::Failed;
				out.error = DeleteError::Incomplete;
				out.cardMaybeChanged = true;
				out.damage = dmg;
				out.unreadable = dmg.records;
				return out;
			}
			LOG("delete %s: removed the app's own unreadable record %s", req.slug.c_str(), c.c_str());
		}
		// Records that could not be listed at all (or too many to read): the slug-named record is still this app's own, found by name, not by the listing.
		if (folderGone && !req.slug.empty() && (dmg.listing || dmg.tooMany) && !own) {
			// Say "removed" only when the record was there (removeManifest also succeeds when it is absent, e.g. installed/ is not a folder).
			const bool wasThere = presenceOf(manifestPath(root, req.slug), env.ops) == Presence::Present;
			if (removeManifest(root, req.slug, env.ops) && wasThere)
				LOG("delete %s: removed installed/%s.json by name", req.slug.c_str(), req.slug.c_str());
			else if (!wasThere)
				LOG("delete %s: no installed/%s.json to remove by name", req.slug.c_str(), req.slug.c_str());
		}
	}
	if (env.progress) env.progress(total, total);
	// An app folder still on the device (user files were kept) stays as a hand install in the index.
	{
		std::vector<std::string> names;
		if (recordPlan) {
			for (const ManifestDir& d : manifest.dirs)
				if (d.valid) names.push_back(d.path.substr(d.path.rfind('/') + 1));
		} else {
			for (const DeleteOp& op : plan.ops) names.push_back(op.path.substr(op.path.rfind('/') + 1));
			if (names.empty() && !req.dir.empty()) names.push_back(req.dir);
		}
		for (const std::string& n : names)
			if (presenceOf(root + "/apps/" + n, env.ops) == Presence::Present) { out.remainingDir = n; break; }
	}
	LOG("delete %s: done: %zu file(s), %zu folder(s), %zu whole tree(s) removed, %zu kept, %zu not touched%s%s", req.slug.c_str(), out.files, out.dirs, out.trees, out.kept,
	    out.skipped, out.remainingDir.empty() ? "" : "; the folder apps/", out.remainingDir.empty() ? "" : (out.remainingDir + " is still there").c_str());
	return out;
}

} // namespace install
