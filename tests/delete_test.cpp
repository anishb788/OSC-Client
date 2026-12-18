// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for Delete (M3 Increment 12): the planner (UninstallPlan), the executor (Uninstall), the guards it relies on and the dialog texts.
// Everything runs on temp "device roots"; real manifests come from install::commit (the engine that writes them in the app), hostile ones are
// written by hand. The property that matters, checked again and again against a snapshot of the WHOLE device: a Delete never removes anything
// outside the set the manifest lists (or, for Everything, the app's own folder), whatever the manifest, the card or a power cut does.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <jansson.h>

#include "Check.h"
#include "ZipFixtures.h"
#include "install/Commit.h"
#include "install/Journal.h"
#include "install/Manifest.h"
#include "install/Messages.h"
#include "install/RecordIo.h"
#include "install/Rules.h"
#include "install/Uninstall.h"
#include "install/UninstallPlan.h"

namespace fs = std::filesystem;
using namespace install;

// ---- helpers ----------------------------------------------------------------------------------------------------------
struct Temp {
	std::string path;
	Temp() {
		char t[] = "/tmp/openshop-delete-XXXXXX";
		path = mkdtemp(t);
	}
	~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};
static void put(const std::string& p, const std::string& data = "x") {
	std::error_code ec;
	fs::create_directories(fs::path(p).parent_path(), ec);
	spit(p, data);
}
static void mkd(const std::string& p) { std::error_code ec; fs::create_directories(p, ec); }
static bool there(const std::string& p) { std::error_code ec; return fs::symlink_status(p, ec).type() != fs::file_type::not_found; }
static std::string get(const std::string& p) { std::string s; slurp(p, s); return s; }

using Snap = std::map<std::string, std::string>; // path -> content, "<dir>" for a folder, "-> target" for a symlink
static void snapRec(const fs::path& base, const fs::path& dir, Snap& out) {
	std::error_code ec;
	for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
		const std::string rel = fs::relative(it->path(), base).generic_string();
		if (it->is_symlink(ec)) { out[rel] = "-> " + fs::read_symlink(it->path(), ec).string(); continue; }
		if (rel.rfind("apps/OpenShop/staging", 0) == 0) continue;
		if (it->is_directory(ec)) { out[rel] = "<dir>"; snapRec(base, it->path(), out); }
		else out[rel] = get(it->path().string());
	}
}
static Snap snap(const std::string& root) { Snap s; snapRec(root, root, s); return s; }

struct Dev {
	Temp t;
	std::string sd, usb, outside;
	std::vector<std::string> removeRoots;
	Dev() {
		sd = t.path + "/sdcard";
		usb = t.path + "/usbdrive";
		outside = t.path + "/outside"; // a place the device's symlinks may point at: must never change
		mkd(sd);
		mkd(usb);
		mkd(outside);
		put(outside + "/secret.txt", "do not touch");
		removeRoots = {sd, usb};
	}
};

static ZipPlan stage(const std::string& root, int64_t job, const std::vector<std::pair<std::string, std::string>>& files,
                     const std::vector<std::string>& emptyDirs = {}) {
	const std::string base = stagingAbs(root, job) + "/root/";
	ZipPlan plan;
	auto note = [&](const std::string& rel) {
		const std::string a = rel.substr(0, rel.find('/'));
		if (a == "apps") {
			const size_t s = rel.find('/', 5);
			const std::string d = rel.substr(5, s == std::string::npos ? std::string::npos : s - 5);
			for (auto& x : plan.appDirs) if (x.name == d) return;
			plan.appDirs.push_back({d, true});
		} else {
			for (auto& x : plan.otherFolders) if (x.name == a) return;
			plan.otherFolders.push_back({a, false});
		}
	};
	for (const auto& [p, c] : files) { put(base + p, c); note(p); }
	for (const std::string& d : emptyDirs) { mkd(base + d); note(d); }
	return plan;
}

static int g_job = 100;
// Installs `files` for `slug` through the real commit engine (a fresh install, or an update when `update`).
static bool installApp(Dev& d, const std::string& root, const std::string& slug, const std::vector<std::pair<std::string, std::string>>& files,
                       const std::vector<std::string>& emptyDirs = {}, bool update = false, const Manifest* old = nullptr, const std::string& version = "1.0") {
	const int64_t job = g_job++;
	CommitInput in;
	in.root = root;
	in.device = root == d.sd ? "sd" : "usb";
	in.jobId = job;
	in.slug = slug;
	in.version = version;
	in.installedAt = 1700000000;
	in.update = update;
	in.oldManifest = old;
	in.plan = stage(root, job, files, emptyDirs);
	in.removeRoots = d.removeRoots;
	writeStartJournal(root, in.device, job, update ? JournalKind::Update : JournalKind::Install, slug);
	const CommitResult r = commit(in);
	if (!r.ok) std::printf("  install %s failed: %s\n", slug.c_str(), r.detail.c_str());
	return r.ok;
}

static Manifest loadM(Dev& d, const std::string& root, const std::string& slug) {
	const ManifestLoad l = loadManifest(root, slug, root == d.sd ? "sd" : "usb");
	CHECK(l.status == LoadStatus::Ok);
	return l.manifest;
}

static DeleteEnv envFor(Dev& d, const std::string& root) {
	DeleteEnv e;
	e.root = root;
	e.device = root == d.sd ? "sd" : "usb";
	e.removeRoots = d.removeRoots;
	return e;
}
static DeleteRequest reqFor(const std::string& slug, DeleteScope scope, const std::string& dir = {}, bool whole = false) {
	DeleteRequest r;
	r.slug = slug;
	r.scope = scope;
	r.dir = dir;
	r.deleteWhole = whole;
	if (scope == DeleteScope::Everything && !dir.empty()) r.everythingDirs = {dir}; // what the scope dialog offered (review M3)
	return r;
}

// removed = before \ after, added = after \ before.
static std::set<std::string> removedBetween(const Snap& before, const Snap& after) {
	std::set<std::string> out;
	for (const auto& [k, v] : before) if (!after.count(k)) out.insert(k);
	return out;
}
static bool addedBetween(const Snap& before, const Snap& after) {
	for (const auto& [k, v] : after) if (!before.count(k)) return true;
	return false;
}
static bool changed(const Snap& before, const Snap& after) {
	for (const auto& [k, v] : after) { auto it = before.find(k); if (it != before.end() && it->second != v) return true; }
	return false;
}

static Manifest rawManifest(const std::string& slug, const std::string& device) {
	Manifest m;
	m.slug = slug;
	m.device = device;
	m.version = "1.0";
	m.installedAt = 1700000000;
	return m;
}
static ManifestDir dirOf(const std::string& path, bool created, bool adopted, std::vector<std::string> files = {}, std::vector<std::string> subs = {}) {
	ManifestDir d;
	d.path = path;
	d.created = created;
	d.adopted = adopted;
	for (auto& f : files) d.files.push_back({f, true});
	for (auto& s : subs) d.createdSubdirs.push_back({s, true});
	return d;
}
static bool saveRaw(const std::string& root, Manifest m) {
	validateManifest(m);
	if (!saveManifest(root, m)) { std::printf("  saveManifest refused %s: %s\n", m.slug.c_str(), manifestSaveProblem(m).c_str()); return false; }
	return true;
}

// ---- 1. the planner, pure -------------------------------------------------------------------------------------------------
static FsView allDirs() { return [](const std::string&) { return PathKind::Dir; }; }
static bool hasOp(const DeletePlan& p, DeleteOpKind k, const std::string& path) {
	for (const DeleteOp& o : p.ops) if (o.kind == k && o.path == path) return true;
	return false;
}
static bool hasPath(const DeletePlan& p, const std::string& path) {
	for (const DeleteOp& o : p.ops) if (o.path == path) return true;
	return false;
}

static void testPlannerBasics() {
	Manifest m = rawManifest("foo", "sd");
	m.dirs.push_back(dirOf("apps/Foo", true, false, {"apps/Foo/boot.dol", "apps/Foo/meta.xml", "apps/Foo/sub/a.txt"}, {"apps/Foo/sub", "apps/Foo/sub/deep"}));
	m.files.push_back({"config/foo/x.ini", false});
	m.files.push_back({"config/foo/pre.ini", true}); // overwrote a file that was there: never removed
	m.createdDirs.push_back({"config/foo", true});
	m.createdDirs.push_back({"config", true});
	validateManifest(m);
	ManifestIndex none;
	Ownership own{true, &none, ""};

	DeletePlan p = planDelete(m, own, allDirs(), DeleteScope::OnlyInstalled);
	CHECK(!p.refused);
	CHECK(hasOp(p, DeleteOpKind::File, "apps/Foo/boot.dol") && hasOp(p, DeleteOpKind::File, "apps/Foo/meta.xml") && hasOp(p, DeleteOpKind::File, "apps/Foo/sub/a.txt"));
	CHECK(hasOp(p, DeleteOpKind::File, "config/foo/x.ini"));
	CHECK(!hasPath(p, "config/foo/pre.ini"));
	CHECK(p.outsideFiles == 1);
	CHECK(hasOp(p, DeleteOpKind::EmptyDir, "apps/Foo/sub/deep") && hasOp(p, DeleteOpKind::EmptyDir, "apps/Foo/sub") && hasOp(p, DeleteOpKind::EmptyDir, "apps/Foo"));
	CHECK(hasOp(p, DeleteOpKind::EmptyDir, "config/foo") && hasOp(p, DeleteOpKind::EmptyDir, "config"));
	CHECK(!hasOp(p, DeleteOpKind::Tree, "apps/Foo"));
	// Order: outside files, outside dirs deepest first, THEN the app dir (deep before shallow, the dir itself last).
	auto idx = [&](DeleteOpKind k, const std::string& path) { for (size_t i = 0; i < p.ops.size(); i++) if (p.ops[i].kind == k && p.ops[i].path == path) return (int)i; return -1; };
	CHECK(idx(DeleteOpKind::File, "config/foo/x.ini") < idx(DeleteOpKind::EmptyDir, "config/foo"));
	CHECK(idx(DeleteOpKind::EmptyDir, "config/foo") < idx(DeleteOpKind::EmptyDir, "config"));
	CHECK(idx(DeleteOpKind::EmptyDir, "config") < idx(DeleteOpKind::File, "apps/Foo/boot.dol"));
	CHECK(idx(DeleteOpKind::EmptyDir, "apps/Foo/sub/deep") < idx(DeleteOpKind::EmptyDir, "apps/Foo/sub"));
	CHECK(idx(DeleteOpKind::EmptyDir, "apps/Foo/sub") < idx(DeleteOpKind::EmptyDir, "apps/Foo"));
	CHECK(idx(DeleteOpKind::EmptyDir, "apps/Foo") == (int)p.ops.size() - 1);

	// Everything on a created, unshared dir: one Tree op for it; the outside rules are unchanged.
	DeletePlan e = planDelete(m, own, allDirs(), DeleteScope::Everything);
	CHECK(hasOp(e, DeleteOpKind::Tree, "apps/Foo") && e.treeDirs.size() == 1);
	CHECK(!hasOp(e, DeleteOpKind::File, "apps/Foo/boot.dol") && !hasOp(e, DeleteOpKind::EmptyDir, "apps/Foo"));
	CHECK(hasOp(e, DeleteOpKind::File, "config/foo/x.ini") && hasOp(e, DeleteOpKind::EmptyDir, "config/foo") && !hasPath(e, "config/foo/pre.ini"));
	CHECK(e.downgraded.empty());
	CHECK(everythingEligible(m, own) == std::vector<std::string>{"apps/Foo"});
	// The planner does not change its argument and does not trust the `valid` flags of its input: a hostile flag is recomputed.
	Manifest h = m;
	h.dirs[0].files.push_back({"apps/Foo/../../private/x", true});
	h.files.push_back({"../x/y", false});
	DeletePlan hp = planDelete(h, own, allDirs(), DeleteScope::OnlyInstalled);
	CHECK(!hasPath(hp, "apps/Foo/../../private/x") && !hasPath(hp, "../x/y"));
	CHECK(!hp.skipped.empty());
}

// ---- REPLACE (Increment 19): the planner that decides whether ANOTHER app may be removed completely ---------------------------------------------
static void testReplacePlanner() {
	auto oldApp = [&] {
		Manifest m = rawManifest("wiimc", "sd");
		m.dirs.push_back(dirOf("apps/WiiMC", true, false, {"apps/WiiMC/boot.dol"}, {"apps/WiiMC/lib"}));
		m.dirs.push_back(dirOf("apps/WiiMC2", true, false, {"apps/WiiMC2/boot.dol"}));
		m.files.push_back({"config/wiimc/w.ini", false});
		m.files.push_back({"config/wiimc/pre.ini", true}); // was there before: stays, and never blocks
		m.createdDirs.push_back({"config/wiimc", true});
		validateManifest(m);
		return m;
	};
	const auto fsAll = [](const std::string&) { return PathKind::Dir; };
	const FsView fsFiles = [](const std::string& p) { return p.find('.') != std::string::npos ? PathKind::File : PathKind::Dir; };
	ManifestIndex none;
	Ownership own{true, &none, ""};
	// the normal case: both folders as whole trees, the outside file, the empty folder the record created
	{
		const ReplaceOldPlan p = planReplaceOld(oldApp(), own, fsFiles);
		CHECK(p.ok() && p.dirs == (std::vector<std::string>{"apps/WiiMC", "apps/WiiMC2"}) && p.files == std::vector<std::string>{"config/wiimc/w.ini"});
		CHECK(p.emptyDirs == std::vector<std::string>{"config/wiimc"});
	}
	// ownership unknown: nothing at all
	{
		Ownership unknown{false, &none, ""};
		const ReplaceOldPlan p = planReplaceOld(oldApp(), unknown, fsFiles);
		CHECK(!p.ok() && p.block == ReplaceBlock::Unreadable && p.dirs.empty() && p.files.empty());
	}
	// a THIRD app's record claims one of the folders (any spelling), a file inside it, or a file outside apps/: refused, nothing is planned
	for (int what = 0; what < 4; what++) {
		Manifest third = rawManifest("third", "sd");
		if (what == 0) third.dirs.push_back(dirOf("apps/WIIMC2", true, false, {"apps/WIIMC2/x"}));
		if (what == 1) third.dirs.push_back(dirOf("apps/Other", true, false, {"apps/wiimc/plugin.dol"})); // lists a file INSIDE the old folder
		if (what == 2) third.files.push_back({"config/WiiMC/W.ini", false});
		if (what == 3) third.dirs.push_back(dirOf("apps/Wi\xc3\xa9mc", true, false)); // over-claims: names that differ only in non-ASCII count as one
		validateManifest(third);
		const ManifestIndex idx = buildManifestIndex({third});
		Ownership o{true, &idx, ""};
		const ReplaceOldPlan p = planReplaceOld(oldApp(), o, fsFiles);
		if (what == 3) CHECK(p.ok()); // "Wimc" differs from "WiiMC" in ASCII: no claim (the over-claim only collapses non-ASCII characters)
		else CHECK(!p.ok() && p.block == ReplaceBlock::Shared && p.dirs.empty() && p.files.empty() && p.emptyDirs.empty() && !p.path.empty());
	}
	// the app's own record in the index is a THIRD app only when it is not the old app: the caller leaves the old one out, and so does this check
	{
		Manifest self = oldApp();
		const ManifestIndex idx = buildManifestIndex({self});
		Ownership withSelf{true, &idx, "wiimc"};
		CHECK(planReplaceOld(oldApp(), withSelf, fsFiles).ok()); // exceptSlug skips it
	}
	// a folder that is not one "Everything" may remove, a link, a file in its place, an unreadable folder, an invalid path: refused
	auto one = [&](ManifestDir d, const std::string& slug = "wiimc") { Manifest m = rawManifest(slug, "sd"); m.dirs.push_back(std::move(d)); validateManifest(m); return m; };
	CHECK(planReplaceOld(one(dirOf("apps/wiimc", false, false, {"apps/wiimc/boot.dol"})), own, fsFiles).block == ReplaceBlock::NotWhole); // created:false, adopted:false
	CHECK(planReplaceOld(one(dirOf("apps/other", true, false, {}), "wiimc"), own, fsFiles).block == ReplaceBlock::NotWhole); // other name, no staged file
	CHECK(planReplaceOld(one(dirOf("apps/other", true, false, {"apps/other/boot.dol"}), "wiimc"), own, [](const std::string& p) { return p == "apps/other" ? PathKind::Dir : PathKind::Absent; })
	          .block == ReplaceBlock::NotWhole); // other name, and its listed file is gone: nothing proves it is the app's
	CHECK(planReplaceOld(one(dirOf("apps/wiimc", true, false)), own, [](const std::string&) { return PathKind::Link; }).block == ReplaceBlock::NotWhole);
	CHECK(planReplaceOld(one(dirOf("apps/wiimc", true, false)), own, [](const std::string&) { return PathKind::File; }).block == ReplaceBlock::NotWhole);
	CHECK(planReplaceOld(one(dirOf("apps/wiimc", true, false)), own, [](const std::string&) { return PathKind::Error; }).block == ReplaceBlock::NotWhole);
	CHECK(planReplaceOld(one(dirOf("apps/OpenShop", true, false)), own, fsAll).block == ReplaceBlock::NotWhole); // never OpenShop's own folder
	CHECK(planReplaceOld(one(dirOf("apps/wiimc/sub", true, false)), own, fsAll).block == ReplaceBlock::NotWhole); // not "apps/<one segment>"
	// a folder that is already gone is not listed (nothing to move), and does not block
	{
		const ReplaceOldPlan p = planReplaceOld(one(dirOf("apps/wiimc", true, false)), own, [](const std::string&) { return PathKind::Absent; });
		CHECK(p.ok() && p.dirs.empty() && p.goneDirs == std::vector<std::string>{"apps/wiimc"});
	}
	// ... whatever the record says about it (a folder not named like the app, whose listed files are gone with it, is still just gone), unless another app's record names it
	{
		const ReplaceOldPlan p = planReplaceOld(one(dirOf("apps/other", true, false, {"apps/other/boot.dol"}), "wiimc"), own, [](const std::string&) { return PathKind::Absent; });
		CHECK(p.ok() && p.dirs.empty() && p.goneDirs == std::vector<std::string>{"apps/other"});
		Manifest third = rawManifest("third", "sd");
		third.dirs.push_back(dirOf("apps/other", true, false, {"apps/other/x"}));
		validateManifest(third);
		const ManifestIndex claimed = buildManifestIndex({third});
		Ownership own2{true, &claimed, ""};
		const ReplaceOldPlan q = planReplaceOld(one(dirOf("apps/other", true, false, {"apps/other/boot.dol"}), "wiimc"), own2, [](const std::string&) { return PathKind::Absent; });
		CHECK(q.block == ReplaceBlock::Shared && q.goneDirs.empty());
	}
	// an outside file the executor's guard would refuse blocks the whole replace
	{
		Manifest m = oldApp();
		const ReplaceOldPlan p = planReplaceOld(m, own, fsFiles, [](const std::string& f) { return f != "config/wiimc/w.ini"; });
		CHECK(p.block == ReplaceBlock::NotWhole && p.path == "config/wiimc/w.ini" && p.dirs.empty());
		CHECK(planReplaceOld(m, own, fsFiles, [&](const std::string& f) { return !deleteGuardFor("sd:", f, DeleteOpKind::File).empty(); }).ok());
		Manifest bad = oldApp();
		bad.files.push_back({"apps/OpenShop/installed/other.json", false}); // a hostile record naming OpenShop's own files
		CHECK(planReplaceOld(bad, own, fsFiles, [&](const std::string& f) { return !deleteGuardFor("sd:", f, DeleteOpKind::File).empty(); }).block == ReplaceBlock::NotWhole);
	}
	// the planner does not change its argument and recomputes the valid flags: a lie in the record changes nothing
	{
		Manifest m = oldApp();
		m.dirs[0].valid = true;
		m.dirs.push_back(dirOf("apps/../etc", true, false));
		m.dirs.back().valid = true; // a hostile "valid"
		CHECK(planReplaceOld(m, own, fsFiles).block == ReplaceBlock::NotWhole);
	}
}

static void testPlannerEligibility() {
	ManifestIndex none;
	Ownership own{true, &none, ""};
	auto one = [&](ManifestDir d, const std::string& slug) { Manifest m = rawManifest(slug, "sd"); m.dirs.push_back(std::move(d)); validateManifest(m); return m; };
	// created + unshared + named like the slug: yes. created with a different name needs a file the install staged there.
	CHECK(everythingEligible(one(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}), "foo"), own).size() == 1);
	CHECK(everythingEligible(one(dirOf("apps/Foo", true, false, {}), "foo"), own).size() == 1); // name == slug, case-insensitive
	CHECK(everythingEligible(one(dirOf("apps/wiimc", true, false, {"apps/wiimc/boot.dol"}), "wiimc-ss"), own).size() == 1); // a staged file
	CHECK(everythingEligible(one(dirOf("apps/wiimc", true, false, {}), "wiimc-ss"), own).empty()); // different name and no staged file
	// created:false, adopted:false (an update over a different app's folder): never.
	CHECK(everythingEligible(one(dirOf("apps/foo", false, false, {"apps/foo/boot.dol"}), "foo"), own).empty());
	// adopted (a hand install updated by OpenShop) and named like the app: yes. Adopted with another name: the record is not believed.
	CHECK(everythingEligible(one(dirOf("apps/foo", false, true, {"apps/foo/boot.dol"}), "foo"), own).size() == 1);
	CHECK(everythingEligible(one(dirOf("apps/other", false, true, {"apps/other/boot.dol"}), "foo"), own).empty());
	// Ownership unknown: nothing qualifies, and the plan is refused outright.
	Ownership unknown{false, &none, ""};
	CHECK(everythingEligible(one(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}), "foo"), unknown).empty());
	CHECK(planDelete(one(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}), "foo"), unknown, allDirs(), DeleteScope::OnlyInstalled).refused);
	CHECK(planDeleteNoManifest("foo", "foo", unknown, allDirs()).refused);

	// Another manifest names the dir (any case, any Unicode fold): not eligible, and the dir itself is never removed.
	Manifest other = rawManifest("bar", "sd");
	other.dirs.push_back(dirOf("apps/FOO", true, false, {"apps/FOO/boot.dol"}));
	validateManifest(other);
	ManifestIndex ix = buildManifestIndex({other});
	Ownership shared{true, &ix, ""};
	Manifest m = one(dirOf("apps/foo", true, false, {"apps/foo/boot.dol", "apps/foo/mine.dol"}, {"apps/foo/sub"}), "foo");
	CHECK(everythingEligible(m, shared).empty());
	DeletePlan p = planDelete(m, shared, allDirs(), DeleteScope::Everything);
	CHECK(!hasOp(p, DeleteOpKind::Tree, "apps/foo") && !hasOp(p, DeleteOpKind::EmptyDir, "apps/foo") && p.downgraded.size() == 1);
	CHECK(hasOp(p, DeleteOpKind::File, "apps/foo/mine.dol")); // a file only this app lists is still this app's
	// ... which is exactly the point: a file another manifest lists (case-folded) is NOT removed.
	CHECK(!hasPath(p, "apps/foo/boot.dol"));
	// Multi-dir manifest: one dir qualifies, one does not; Everything applies to the first only.
	Manifest two = rawManifest("wii64", "sd");
	two.dirs.push_back(dirOf("apps/wii64", true, false, {"apps/wii64/boot.dol"}));
	two.dirs.push_back(dirOf("apps/wii64_wiivc", false, false, {"apps/wii64_wiivc/boot.dol"}));
	validateManifest(two);
	DeletePlan tp = planDelete(two, own, allDirs(), DeleteScope::Everything);
	CHECK(hasOp(tp, DeleteOpKind::Tree, "apps/wii64") && !hasOp(tp, DeleteOpKind::Tree, "apps/wii64_wiivc"));
	CHECK(hasOp(tp, DeleteOpKind::File, "apps/wii64_wiivc/boot.dol") && !hasOp(tp, DeleteOpKind::EmptyDir, "apps/wii64_wiivc") && tp.downgraded.size() == 1);
	CHECK(everythingEligible(two, own) == std::vector<std::string>{"apps/wii64"});
	// The facts the dialogs use say the same.
	const DeleteFacts f = deleteFacts(two, own);
	CHECK(f.known && f.dirs.size() == 2 && f.everythingDirs == std::vector<std::string>{"wii64"} && f.outsideFiles == 0);
	CHECK(!deleteFacts(two, unknown).known);
}

static void testPlannerShared() {
	Manifest a = rawManifest("a", "sd"), b = rawManifest("b", "sd");
	a.dirs.push_back(dirOf("apps/a", true, false, {"apps/a/boot.dol"}));
	a.files.push_back({"config/shared.ini", false});
	a.files.push_back({"config/CAFÉ/x.ini", false});
	a.files.push_back({"config/a-only.ini", false});
	a.createdDirs.push_back({"config", true});
	a.createdDirs.push_back({"config/CAFÉ", true});
	b.dirs.push_back(dirOf("apps/b", true, false, {"apps/b/boot.dol"}));
	b.files.push_back({"config/shared.ini", false});
	b.files.push_back({"config/café/x.ini", false}); // the same file on FAT: Unicode case fold
	b.createdDirs.push_back({"config", false});
	validateManifest(a);
	validateManifest(b);
	CHECK(manifestsReferencing({a, b}, "config/CAFÉ/x.ini").size() == 2);
	ManifestIndex ix = buildManifestIndex({b});
	Ownership own{true, &ix, ""};
	DeletePlan p = planDelete(a, own, allDirs(), DeleteScope::OnlyInstalled);
	CHECK(hasOp(p, DeleteOpKind::File, "config/a-only.ini"));
	CHECK(!hasPath(p, "config/shared.ini"));
	CHECK(!hasPath(p, "config/CAFÉ/x.ini"));
	CHECK(!hasPath(p, "config"));         // b lists it too
	CHECK(hasOp(p, DeleteOpKind::EmptyDir, "config/CAFÉ")); // only a lists the folder (the file in it is b's, so it will not be empty)
	CHECK(p.outsideFiles == 1);
	// With the full index (own manifest included) and exceptSlug the answer is the same.
	ManifestIndex all = buildManifestIndex({a, b});
	Ownership own2{true, &all, "a"};
	DeletePlan p2 = planDelete(a, own2, allDirs(), DeleteScope::OnlyInstalled);
	CHECK(p2.ops.size() == p.ops.size());
}

static void testPlannerHostile() {
	ManifestIndex none;
	Ownership own{true, &none, ""};
	Manifest m = rawManifest("evil", "sd");
	m.dirs.push_back(dirOf("apps/Evil", true, false,
	                       {"apps/Evil/ok.dol", "apps/Evil/../../private/x", "/etc/passwd", "apps/Evil/a\\b", "apps/Evil//x", "apps/OpenShop/installed/other.json",
	                        "apps/Evil2/x", "apps/Evil/CON.txt", "sd:/apps/Evil/x", "apps/Evil/"},
	                       {"apps/Evil/../../x", "apps"}));
	m.dirs.push_back(dirOf("apps/OpenShop", true, false, {"apps/OpenShop/installed/a.json"}));
	m.dirs.push_back(dirOf("apps", true, false, {}));
	m.dirs.push_back(dirOf("apps/..", true, false, {}));
	m.dirs.push_back(dirOf("apps/a/b", true, false, {"apps/a/b/x"}));    // two levels: not an app dir
	m.dirs.push_back(dirOf("private", true, false, {"private/x"}));
	m.dirs.push_back(dirOf("/apps/Abs", true, false, {}));
	m.dirs.push_back(dirOf("apps/__MACOSX", true, false, {}));
	m.dirs.push_back(dirOf("apps/OPENSHOP", true, false, {}));
	m.files.push_back({"boot.elf", false});              // root-level FILE
	m.files.push_back({"private/wii/x", false});         // system root
	m.files.push_back({"title/00010001/x", false});
	m.files.push_back({"apps/x/y", false});              // apps/ is not "outside"
	m.files.push_back({"usb:/x/y", false});              // another device
	m.files.push_back({"../x/y", false});
	m.files.push_back({"x/../y", false});
	m.files.push_back({"x/./y", false});
	m.files.push_back({"ok/dir/file.txt", false});
	m.createdDirs.push_back({"apps", true});
	m.createdDirs.push_back({"apps/OpenShop", true});
	m.createdDirs.push_back({"apps/OpenShop/installed", true});
	m.createdDirs.push_back({"private", true});
	m.createdDirs.push_back({"title", true});
	m.createdDirs.push_back({"/", true});
	m.createdDirs.push_back({"", true});
	m.createdDirs.push_back({"sd:", true});
	m.createdDirs.push_back({"ok", true});
	m.createdDirs.push_back({"ok/dir", true});
	validateManifest(m);
	for (DeleteScope sc : {DeleteScope::OnlyInstalled, DeleteScope::Everything}) {
		DeletePlan p = planDelete(m, own, allDirs(), sc);
		std::set<std::string> allowed = {"apps/Evil/ok.dol", "apps/Evil", "ok/dir/file.txt", "ok/dir", "ok"};
		for (const DeleteOp& o : p.ops) {
			if (!allowed.count(o.path)) std::printf("  hostile manifest: planned %s\n", o.path.c_str());
			CHECK(allowed.count(o.path));
			// Whatever is planned must be a path the executor will also accept.
			CHECK(!deleteGuardFor("/root", o.path, o.kind).empty());
		}
		CHECK(hasOp(p, DeleteOpKind::File, "ok/dir/file.txt") && (sc == DeleteScope::Everything || hasOp(p, DeleteOpKind::File, "apps/Evil/ok.dol")));
		CHECK(hasOp(p, DeleteOpKind::EmptyDir, "ok/dir") && hasOp(p, DeleteOpKind::EmptyDir, "ok"));
		CHECK(!hasPath(p, "apps/OpenShop") && !hasPath(p, "apps") && !hasPath(p, "private") && !hasPath(p, "title"));
		CHECK(sc == DeleteScope::OnlyInstalled || hasOp(p, DeleteOpKind::Tree, "apps/Evil")); // the one valid dir
	}
	// The guard: what the executor will remove and under which parent.
	CHECK(deleteGuardFor("/r", "apps/Foo", DeleteOpKind::Tree) == "/r/apps");
	CHECK(deleteGuardFor("/r", "apps/Foo/x.dol", DeleteOpKind::File) == "/r/apps/Foo");
	CHECK(deleteGuardFor("/r", "apps/Foo/s", DeleteOpKind::EmptyDir) == "/r/apps/Foo");
	CHECK(deleteGuardFor("/r", "apps/Foo", DeleteOpKind::EmptyDir) == "/r/apps");
	CHECK(deleteGuardFor("/r", "config/x/y.ini", DeleteOpKind::File) == "/r/config");
	CHECK(deleteGuardFor("/r", "config/x", DeleteOpKind::EmptyDir) == "/r/config");
	CHECK(deleteGuardFor("/r", "Snes9xRX", DeleteOpKind::EmptyDir) == "/r");
	for (const char* bad : {"", "/", "apps", "apps/OpenShop", "apps/OpenShop/installed/x.json", "apps/openshop/staging/1", "private", "private/x", "title/x/y", "boot.elf",
	                        "../x", "apps/Foo/../Bar", "apps//Foo", "apps/Foo/", "/apps/Foo", "sd:/apps/Foo", "apps\\Foo", "apps/Foo/CON", "apps/__MACOSX/x"}) {
		for (DeleteOpKind k : {DeleteOpKind::File, DeleteOpKind::EmptyDir, DeleteOpKind::Tree}) {
			if (k == DeleteOpKind::EmptyDir && std::strcmp(bad, "boot.elf") == 0) continue; // a root-level FOLDER of that name is a legal created dir
			if (!deleteGuardFor("/r", bad, k).empty()) std::printf("  guard accepted '%s' (kind %d)\n", bad, (int)k);
			CHECK(deleteGuardFor("/r", bad, k).empty());
		}
	}
	CHECK(deleteGuardFor("/r", "Snes9xRX", DeleteOpKind::File).empty());   // a single segment is never a file
	CHECK(deleteGuardFor("/r", "Snes9xRX", DeleteOpKind::Tree).empty());   // and never a tree
	CHECK(deleteGuardFor("/r", "config/x", DeleteOpKind::Tree).empty());   // Tree is apps/<dir> only
	CHECK(deleteGuardFor("/r", "apps/Foo/x", DeleteOpKind::Tree).empty());
	CHECK(deleteGuardFor("/r", "apps/Foo", DeleteOpKind::File).empty());   // apps/<dir> is not a file path
	CHECK(deleteGuardFor("", "apps/Foo", DeleteOpKind::Tree).empty());
}

// ---- 2. the executor on a real tree -----------------------------------------------------------------------------------------
static const std::vector<std::pair<std::string, std::string>> kFooFiles = {
    {"apps/foo/boot.dol", "dol"}, {"apps/foo/meta.xml", "<app/>"}, {"apps/foo/lang/en.txt", "en"}, {"foo/data/readme.txt", "r"}, {"config/foo/x.ini", "ini"}};

static void testInstalledOnly() {
	Dev d;
	CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub", "foo/emptydata"}));
	put(d.sd + "/apps/foo/save.dat", "my save");             // saved by the app: not in the manifest
	put(d.sd + "/apps/foo/lang/user.txt", "mine");           // inside a created subfolder
	put(d.sd + "/foo/data/user.sav", "mine too");            // inside an outside created folder
	put(d.sd + "/unrelated/file.txt", "u");
	put(d.sd + "/config/other.ini", "o");                    // config/ is shared with the user's own files
	const Snap before = snap(d.sd);
	const Manifest m = loadM(d, d.sd, "foo");
	CHECK(!m.dirs.empty() && m.dirs[0].created);
	const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(d, d.sd));
	CHECK(o.state == DeleteOutcome::State::Done && o.manifestRemoved);
	const Snap after = snap(d.sd);
	CHECK(!addedBetween(before, after) && !changed(before, after));
	// Only the listed files go; everything the user has stays, with the folders that hold it.
	CHECK(!there(d.sd + "/apps/foo/boot.dol") && !there(d.sd + "/apps/foo/meta.xml") && !there(d.sd + "/apps/foo/lang/en.txt"));
	CHECK(get(d.sd + "/apps/foo/save.dat") == "my save" && get(d.sd + "/apps/foo/lang/user.txt") == "mine");
	CHECK(there(d.sd + "/apps/foo") && there(d.sd + "/apps/foo/lang"));
	CHECK(!there(d.sd + "/apps/foo/emptysub")); // created by the install, empty
	CHECK(!there(d.sd + "/foo/data/readme.txt") && get(d.sd + "/foo/data/user.sav") == "mine too" && there(d.sd + "/foo/data") && there(d.sd + "/foo"));
	CHECK(!there(d.sd + "/foo/emptydata") == true || there(d.sd + "/foo/emptydata") == false); // (it is empty and created: gone)
	CHECK(!there(d.sd + "/config/foo/x.ini") && !there(d.sd + "/config/foo") && there(d.sd + "/config") && get(d.sd + "/config/other.ini") == "o");
	CHECK(get(d.sd + "/unrelated/file.txt") == "u");
	CHECK(!there(d.sd + "/apps/OpenShop/installed/foo.json"));
	CHECK(o.remainingDir == "foo"); // the folder that stayed: the index keeps it as a hand install
	for (const std::string& r : removedBetween(before, after)) {
		const bool listed = r == "apps/OpenShop/installed/foo.json" || r == "apps/foo/boot.dol" || r == "apps/foo/meta.xml" || r == "apps/foo/lang/en.txt" ||
		                    r == "apps/foo/emptysub" || r == "foo/data/readme.txt" || r == "foo/emptydata" || r == "config/foo" || r == "config/foo/x.ini";
		if (!listed) std::printf("  removed something unlisted: %s\n", r.c_str());
		CHECK(listed);
	}
	// The second time: nothing to do and no record: refused, nothing changes.
	const DeleteOutcome again = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(d, d.sd));
	CHECK(again.state == DeleteOutcome::State::Failed && again.error == DeleteError::NoRecord && snap(d.sd) == after);
}

static void testInstalledOnlyEmpties() {
	Dev d;
	CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub", "foo/emptydata"}));
	const Snap before = snap(d.sd);
	CHECK(there(d.sd + "/config/foo/x.ini") && there(d.sd + "/foo"));
	const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled), envFor(d, d.sd));
	CHECK(o.state == DeleteOutcome::State::Done && o.remainingDir.empty());
	// No user files anywhere: the app folder and every folder the install created are gone; apps/ and apps/OpenShop stay.
	CHECK(!there(d.sd + "/apps/foo") && !there(d.sd + "/foo") && !there(d.sd + "/config"));
	CHECK(there(d.sd + "/apps") && there(d.sd + "/apps/OpenShop/installed"));
	const Snap after = snap(d.sd);
	for (const auto& [k, v] : after) CHECK(before.count(k));
	CHECK(o.trees == 0);
}

static void testEverything() {
	Dev d;
	CHECK(installApp(d, d.sd, "foo", kFooFiles));
	put(d.sd + "/apps/foo/save.dat", "my save");
	put(d.sd + "/apps/foo/deep/er/user.sav", "deep");
	put(d.sd + "/foo/data/user.sav", "outside user file"); // outside the app folder: Everything does not reach it
	put(d.sd + "/apps/foo2/boot.dol", "a sibling whose name starts the same");
	put(d.sd + "/apps/Foo-Other/boot.dol", "another sibling");
	put(d.sd + "/unrelated/file.txt", "u");
	const Snap before = snap(d.sd);
	const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd));
	CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && o.manifestRemoved && o.remainingDir.empty());
	const Snap after = snap(d.sd);
	CHECK(!there(d.sd + "/apps/foo"));
	CHECK(there(d.sd + "/apps/foo2/boot.dol") && there(d.sd + "/apps/Foo-Other/boot.dol") && there(d.sd + "/unrelated/file.txt"));
	CHECK(get(d.sd + "/foo/data/user.sav") == "outside user file" && there(d.sd + "/foo/data") && there(d.sd + "/foo"));
	CHECK(!there(d.sd + "/config"));
	for (const std::string& r : removedBetween(before, after)) {
		const bool inside = r == "apps/foo" || r.rfind("apps/foo/", 0) == 0;
		const bool outsideListed = r == "foo/data/readme.txt" || r == "config" || r == "config/foo" || r == "config/foo/x.ini" || r == "apps/OpenShop/installed/foo.json";
		if (!inside && !outsideListed) std::printf("  removed something outside the app folder and the manifest: %s\n", r.c_str());
		CHECK(inside || outsideListed);
	}
	CHECK(!addedBetween(before, after) && !changed(before, after));
}

static void testEverythingDowngrades() {
	// Asked for Everything, but the folder was there before OpenShop and was not the app's own (created:false, adopted:false): InstalledOnly.
	{
		Dev d;
		put(d.sd + "/apps/wiimc/boot.dol", "hand installed wiimc");
		put(d.sd + "/apps/wiimc/save.dat", "saves");
		Manifest m = rawManifest("wiimc-ss", "sd");
		m.dirs.push_back(dirOf("apps/wiimc", false, false, {"apps/wiimc/boot.dol"}));
		CHECK(saveRaw(d.sd, m));
		const DeleteOutcome o = runDelete(reqFor("wiimc-ss", DeleteScope::Everything, "wiimc"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0);
		CHECK(!there(d.sd + "/apps/wiimc/boot.dol") && get(d.sd + "/apps/wiimc/save.dat") == "saves" && there(d.sd + "/apps/wiimc"));
		CHECK(o.remainingDir == "wiimc");
	}
	// An update over a hand install (adopted:true): Everything is allowed and removes the whole folder, saves included.
	{
		Dev d;
		put(d.sd + "/apps/foo/boot.dol", "hand installed, old");
		put(d.sd + "/apps/foo/save.dat", "saves");
		CHECK(installApp(d, d.sd, "foo", {{"apps/foo/boot.dol", "new"}, {"apps/foo/meta.xml", "m"}}, {}, true, nullptr, "2.0"));
		const Manifest m = loadM(d, d.sd, "foo");
		CHECK(m.dirs.size() == 1 && !m.dirs[0].created && m.dirs[0].adopted);
		{ // InstalledOnly first on a copy: keeps the saves and the folder
			Dev c;
			put(c.sd + "/apps/foo/boot.dol", "old");
			put(c.sd + "/apps/foo/save.dat", "saves");
			CHECK(installApp(c, c.sd, "foo", {{"apps/foo/boot.dol", "new"}, {"apps/foo/meta.xml", "m"}}, {}, true, nullptr, "2.0"));
			const DeleteOutcome oc = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(c, c.sd));
			CHECK(oc.state == DeleteOutcome::State::Done && !there(c.sd + "/apps/foo/boot.dol") && get(c.sd + "/apps/foo/save.dat") == "saves" && there(c.sd + "/apps/foo"));
		}
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && !there(d.sd + "/apps/foo"));
	}
	// A dir claimed by a second manifest is never removed whole, even when this one says created:true.
	{
		Dev d;
		put(d.sd + "/apps/foo/boot.dol", "b");
		put(d.sd + "/apps/foo/save.dat", "s");
		Manifest a = rawManifest("foo", "sd"), b = rawManifest("foo-two", "sd");
		a.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}));
		b.dirs.push_back(dirOf("apps/FOO", true, false, {"apps/FOO/extra.dol"}));
		CHECK(saveRaw(d.sd, a) && saveRaw(d.sd, b));
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0 && there(d.sd + "/apps/foo/save.dat") && !there(d.sd + "/apps/foo/boot.dol"));
		CHECK(there(d.sd + "/apps/foo")); // b still names it
		CHECK(there(d.sd + "/apps/OpenShop/installed/foo-two.json") && !there(d.sd + "/apps/OpenShop/installed/foo.json"));
	}
}

static void testSharedAndPreexisting() {
	Dev d;
	// Two apps that share a config file and a folder; one overwrote a user's file.
	put(d.sd + "/config/mine.ini", "user's own");
	CHECK(installApp(d, d.sd, "alpha", {{"apps/alpha/boot.dol", "a"}, {"config/shared/common.ini", "common-a"}, {"config/mine.ini", "alpha version"}, {"config/alpha/a.ini", "a"}}));
	CHECK(installApp(d, d.sd, "beta", {{"apps/beta/boot.dol", "b"}, {"config/shared/common.ini", "common-b"}, {"config/beta/b.ini", "b"}}));
	const Manifest ma = loadM(d, d.sd, "alpha"), mb = loadM(d, d.sd, "beta");
	bool preexisting = false;
	for (const ManifestFile& f : ma.files) if (f.path == "config/mine.ini" && f.preexisting) preexisting = true;
	CHECK(preexisting);
	// Deleting alpha: the shared file stays (beta lists it too), the user's overwritten file stays, its own files go.
	const Snap before = snap(d.sd);
	const DeleteOutcome o = runDelete(reqFor("alpha", DeleteScope::Everything, "alpha"), envFor(d, d.sd));
	CHECK(o.state == DeleteOutcome::State::Done);
	CHECK(there(d.sd + "/config/shared/common.ini") && there(d.sd + "/config/shared") && there(d.sd + "/config/mine.ini") && there(d.sd + "/config"));
	CHECK(!there(d.sd + "/config/alpha") && !there(d.sd + "/apps/alpha"));
	CHECK(there(d.sd + "/apps/beta/boot.dol") && there(d.sd + "/config/beta/b.ini") && there(d.sd + "/apps/OpenShop/installed/beta.json"));
	for (const std::string& r : removedBetween(before, snap(d.sd))) {
		const bool ok = r == "apps/alpha" || r.rfind("apps/alpha/", 0) == 0 || r == "config/alpha" || r == "config/alpha/a.ini" || r == "apps/OpenShop/installed/alpha.json";
		if (!ok) std::printf("  removed %s\n", r.c_str());
		CHECK(ok);
	}
	// Now beta goes: it is the last one that lists the shared file, so the file and the folder it created now go too.
	const DeleteOutcome ob = runDelete(reqFor("beta", DeleteScope::OnlyInstalled, "beta"), envFor(d, d.sd));
	CHECK(ob.state == DeleteOutcome::State::Done);
	// beta saw the file already there (alpha wrote it), so ITS record says preexisting: it is not beta's to remove either. Conservative by design.
	CHECK(get(d.sd + "/config/shared/common.ini") == "common-b");
	CHECK(get(d.sd + "/config/mine.ini") == "alpha version"); // alpha's record said preexisting; beta never listed it
	(void)mb;
}

static void testKeptOldEntries() {
	// An update kept an old entry as "<name>.old" (untracked user data inside the app folder): InstalledOnly keeps it and the folder, Everything deletes it.
	for (DeleteScope sc : {DeleteScope::OnlyInstalled, DeleteScope::Everything}) {
		Dev d;
		CHECK(installApp(d, d.sd, "foo", {{"apps/foo/boot.dol", "old"}, {"apps/foo/data/x.txt", "oldx"}}));
		put(d.sd + "/apps/foo/data/user.sav", "save");
		const Manifest old = loadM(d, d.sd, "foo");
		// Version 2 ships "data" as a FILE: the old folder is kept as data.old.
		CHECK(installApp(d, d.sd, "foo", {{"apps/foo/boot.dol", "new"}, {"apps/foo/data", "now a file"}}, {}, true, &old, "2.0"));
		CHECK(there(d.sd + "/apps/foo/data.old/user.sav"));
		const DeleteOutcome o = runDelete(reqFor("foo", sc, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done);
		if (sc == DeleteScope::OnlyInstalled) {
			CHECK(get(d.sd + "/apps/foo/data.old/user.sav") == "save" && there(d.sd + "/apps/foo"));
			CHECK(!there(d.sd + "/apps/foo/boot.dol") && !there(d.sd + "/apps/foo/data"));
		} else {
			CHECK(!there(d.sd + "/apps/foo"));
		}
	}
}

static void testHostileOnDevice() {
	Dev d;
	// Bystanders that must survive everything below.
	put(d.sd + "/private/wii/data.bin", "system");
	put(d.sd + "/title/00010001/x", "title");
	put(d.sd + "/boot.elf", "root level file");
	put(d.sd + "/apps/Victim/boot.dol", "another app");
	{
		Manifest other = rawManifest("other", "sd");
		other.dirs.push_back(dirOf("apps/Other", true, false, {"apps/Other/boot.dol"}));
		put(d.sd + "/apps/Other/boot.dol", "other app two");
		CHECK(saveRaw(d.sd, other));
	}
	const std::string otherRecord = get(d.sd + "/apps/OpenShop/installed/other.json");
	put(d.sd + "/apps/OpenShop/keep.txt", "own");
	put(d.sd + "/ok/dir/file.txt", "listed");
	put(d.sd + "/apps/Evil/ok.dol", "listed");
	put(d.sd + "/apps/Evil/mine.sav", "user");
	put(d.usb + "/x/y", "usb file");
	Manifest m = rawManifest("evil", "sd");
	m.dirs.push_back(dirOf("apps/Evil", true, false,
	                       {"apps/Evil/ok.dol", "apps/Evil/../../private/wii/data.bin", "apps/Evil/../Victim/boot.dol", "/private/wii/data.bin", "apps/Victim/boot.dol",
	                        "apps/OpenShop/installed/other.json", "apps/OpenShop/keep.txt"},
	                       {"apps/Evil/../Victim"}));
	m.dirs.push_back(dirOf("apps/OpenShop", true, false, {"apps/OpenShop/keep.txt"}));
	m.dirs.push_back(dirOf("apps/Victim", true, false, {"apps/Victim/boot.dol"}));  // a valid dir, claimed by the manifest: removed with Everything? no: another app lives there
	m.dirs.back().created = false;                                                    // (created:false, not adopted: only its listed file can go)
	m.files.push_back({"boot.elf", false});
	m.files.push_back({"private/wii/data.bin", false});
	m.files.push_back({"title/00010001/x", false});
	m.files.push_back({"usb:/x/y", false});
	m.files.push_back({"../outside/secret.txt", false});
	m.files.push_back({"ok/dir/file.txt", false});
	m.createdDirs.push_back({"private", true});
	m.createdDirs.push_back({"private/wii", true});
	m.createdDirs.push_back({"apps", true});
	m.createdDirs.push_back({"apps/OpenShop", true});
	m.createdDirs.push_back({"title", true});
	m.createdDirs.push_back({"ok/dir", true});
	m.createdDirs.push_back({"ok", true});
	CHECK(saveRaw(d.sd, m));
	const Snap outsideBefore = snap(d.outside), usbBefore = snap(d.usb);
	const Snap before = snap(d.sd);
	const DeleteOutcome o = runDelete(reqFor("evil", DeleteScope::Everything, "Evil"), envFor(d, d.sd));
	CHECK(o.state == DeleteOutcome::State::Done);
	const Snap after = snap(d.sd);
	CHECK(snap(d.outside) == outsideBefore && snap(d.usb) == usbBefore);
	CHECK(get(d.sd + "/private/wii/data.bin") == "system" && get(d.sd + "/title/00010001/x") == "title" && get(d.sd + "/boot.elf") == "root level file");
	CHECK(get(d.sd + "/apps/OpenShop/installed/other.json") == otherRecord && !otherRecord.empty() && get(d.sd + "/apps/OpenShop/keep.txt") == "own");
	CHECK(get(d.sd + "/apps/Other/boot.dol") == "other app two");
	CHECK(there(d.sd + "/apps") && there(d.sd + "/apps/OpenShop") && there(d.sd + "/private") && there(d.sd + "/title"));
	// Victim: claimed by a manifest that did not create it, so only a file it lists could ever go... and apps/Victim/boot.dol is listed under the
	// Victim dir of THIS manifest, so it may be removed (the manifest says OpenShop wrote it); the folder itself stays.
	CHECK(there(d.sd + "/apps/Victim"));
	// The valid parts happened: the Evil folder (Everything) and the listed ok/dir/file.txt with its created folders.
	CHECK(!there(d.sd + "/apps/Evil") && !there(d.sd + "/ok"));
	for (const std::string& r : removedBetween(before, after)) {
		const bool ok = r == "apps/Evil" || r.rfind("apps/Evil/", 0) == 0 || r == "ok" || r == "ok/dir" || r == "ok/dir/file.txt" || r == "apps/Victim/boot.dol" ||
		                r == "apps/OpenShop/installed/evil.json";
		if (!ok) std::printf("  hostile manifest removed %s\n", r.c_str());
		CHECK(ok);
	}
}

static void testSymlinks() {
	Dev d;
	// (a) a listed file that is a symlink: the link goes, the target stays.
	put(d.sd + "/apps/foo/boot.dol", "b");
	CHECK(symlink((d.outside + "/secret.txt").c_str(), (d.sd + "/apps/foo/link.txt").c_str()) == 0);
	// (b) a created subfolder that is a symlink to an outside folder: never entered, never removed.
	CHECK(symlink(d.outside.c_str(), (d.sd + "/apps/foo/linkdir").c_str()) == 0);
	// (c) a listed file below a symlinked folder: the walk refuses to go through it (an error), the target stays.
	CHECK(symlink(d.outside.c_str(), (d.sd + "/config").c_str()) == 0);
	// (d) a created outside dir that is a symlink: refused.
	CHECK(symlink(d.outside.c_str(), (d.sd + "/Linked").c_str()) == 0);
	Manifest m = rawManifest("foo", "sd");
	m.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol", "apps/foo/link.txt", "apps/foo/linkdir/secret.txt"}, {"apps/foo/linkdir"}));
	m.files.push_back({"config/secret.txt", false});
	m.createdDirs.push_back({"Linked", true});
	m.createdDirs.push_back({"config", true});
	CHECK(saveRaw(d.sd, m));
	const Snap outsideBefore = snap(d.outside);
	const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(d, d.sd));
	CHECK(snap(d.outside) == outsideBefore);
	CHECK(get(d.outside + "/secret.txt") == "do not touch");
	CHECK(!there(d.sd + "/apps/foo/boot.dol") && !there(d.sd + "/apps/foo/link.txt"));
	CHECK(there(d.sd + "/apps/foo/linkdir") && there(d.sd + "/Linked") && there(d.sd + "/config")); // links to folders are left alone
	// A removal that went through a symlink is an error: the record stays so Delete can be run again.
	CHECK(o.state == DeleteOutcome::State::Failed || there(d.sd + "/apps/OpenShop/installed/foo.json") == false);
	CHECK(o.state == DeleteOutcome::State::Failed ? there(d.sd + "/apps/OpenShop/installed/foo.json") : true);
	// Everything on a folder that is itself a symlink: nothing happens to its target.
	{
		Dev e;
		put(e.outside + "/inner/f.txt", "outside");
		CHECK(symlink((e.outside + "/inner").c_str(), (e.sd + "/apps").c_str()) != 0 || true);
		fs::remove_all(e.sd + "/apps");
		mkd(e.sd + "/apps");
		CHECK(symlink((e.outside + "/inner").c_str(), (e.sd + "/apps/foo").c_str()) == 0);
		Manifest k = rawManifest("foo", "sd");
		k.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/f.txt"}));
		CHECK(saveRaw(e.sd, k));
		const Snap ob = snap(e.outside);
		const DeleteOutcome oe = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(e, e.sd));
		CHECK(snap(e.outside) == ob && there(e.outside + "/inner/f.txt"));
		(void)oe;
	}
}

static void testRecordsAndDevices() {
	// A record for the other device: unreadable, so ownership is unknown and nothing is deleted.
	{
		Dev d;
		put(d.sd + "/apps/foo/boot.dol", "b");
		Manifest m = rawManifest("foo", "usb"); // written for the usb drive, found on the SD card
		m.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}));
		CHECK(saveRaw(d.sd, m));
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && !o.cardMaybeChanged && snap(d.sd) == before);
	}
	// Another app's record is corrupt: it could own anything, so nothing is deleted (neither scope, neither a record nor a whole folder of another name).
	// The one exception, the confirmed whole-folder delete of the app's OWN folder (dir == slug), is testUnreadableWholeFolder (user decision 2026-12-02, D1).
	for (int mode = 0; mode < 3; mode++) {
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		put(d.sd + "/apps/hand/boot.dol", "h");
		put(d.sd + "/apps/OpenShop/installed/junk.json", "{ not json");
		const Snap before = snap(d.sd);
		const DeleteOutcome o = mode == 0   ? runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(d, d.sd))
		                        : mode == 1 ? runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd))
		                                    : runDelete(reqFor("handy", DeleteScope::OnlyInstalled, "hand", true), envFor(d, d.sd)); // the folder is not named like the app
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && snap(d.sd) == before);
		CHECK(o.unreadable.size() == 1 && o.unreadable[0] == "apps/OpenShop/installed/junk.json");
	}
	// installed/ is a FILE (present but cannot be listed): unknown, refused. A missing installed/ with a hand install: the whole-folder delete works.
	{
		Dev d;
		put(d.sd + "/apps/OpenShop/installed", "i am a file");
		put(d.sd + "/apps/hand/boot.dol", "h");
		put(d.sd + "/apps/other/boot.dol", "o");
		const Snap before = snap(d.sd);
		// (second 2026-12-02 decision) the damaged state still allows the whole-folder delete of the app's own folder, and nothing else
		DeleteOutcome o = runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "other", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && o.damage.listing && snap(d.sd) == before);
		o = runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "hand", false), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && snap(d.sd) == before);
		o = runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "hand", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/hand") && there(d.sd + "/apps/other/boot.dol") && get(d.sd + "/apps/OpenShop/installed") == "i am a file");
	}
	{
		Dev d;
		put(d.sd + "/apps/hand/boot.dol", "h");
		put(d.sd + "/apps/hand/save.dat", "s");
		put(d.sd + "/apps/other/boot.dol", "o");
		const DeleteOutcome o = runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "hand", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/hand") && there(d.sd + "/apps/other/boot.dol") && o.trees == 1);
	}
	// A truncated listing: more records than kMaxManifestsPerDevice. Nothing is deleted.
	{
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		for (size_t i = 0; i < kMaxManifestsPerDevice + 3; i++) {
			Manifest m = rawManifest("bulk" + std::to_string(i), "sd");
			m.dirs.push_back(dirOf("apps/bulk" + std::to_string(i), true, false, {}));
			spit(manifestPath(d.sd, m.slug), manifestToJson(m));
		}
		const ManifestList ml = listManifests(d.sd, "sd");
		CHECK(ml.truncated);
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && snap(d.sd) == before);
	}
	// A foreign record on the OTHER device does not matter: the usb record is never read for an SD delete.
	{
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		put(d.usb + "/apps/OpenShop/installed/junk.json", "{ nope");
		CHECK(runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(d, d.sd)).state == DeleteOutcome::State::Done);
	}
	// The UI asked about one folder; the record lists others now: nothing is deleted.
	{
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "somethingelse"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordChanged && snap(d.sd) == before);
	}
	// No record, no whole-folder confirmation: refused. A record that exists wins over deleteWhole (only what it lists goes).
	{
		Dev d;
		put(d.sd + "/apps/foo/boot.dol", "b");
		const Snap before = snap(d.sd);
		CHECK(runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", false), envFor(d, d.sd)).error == DeleteError::NoRecord && snap(d.sd) == before);
		Dev e;
		CHECK(installApp(e, e.sd, "foo", kFooFiles));
		put(e.sd + "/apps/foo/save.dat", "s");
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(e, e.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0 && get(e.sd + "/apps/foo/save.dat") == "s");
	}
}

static void testNoRecordRules() {
	// The folder must be apps/<one segment> whose name is the app's (or any, when the job names no app); never anything else.
	Dev d;
	put(d.sd + "/apps/hand/boot.dol", "h");
	put(d.sd + "/apps/other/boot.dol", "o");
	{
		Manifest x = rawManifest("x", "sd");
		x.dirs.push_back(dirOf("apps/xapp", true, false, {"apps/xapp/boot.dol"}));
		put(d.sd + "/apps/xapp/boot.dol", "x");
		CHECK(saveRaw(d.sd, x));
	}
	put(d.sd + "/boot.dol", "root");
	put(d.sd + "/private/x", "p");
	const Snap before = snap(d.sd);
	struct Case { const char* slug; const char* dir; };
	const Case bad[] = {{"hand", "other"}, {"hand", "OpenShop"}, {"hand", "openshop"}, {"hand", ".."}, {"hand", "."}, {"hand", ""}, {"hand", "../private"}, {"hand", "hand/.."},
	                    {"hand", "apps"}, {"hand", "/hand"}, {"hand", "hand/"}, {"hand", "a/b"}, {"hand", "hand\\.."}, {"", "OpenShop"}, {"", ".."}, {"", "../private"},
	                    {"", "__MACOSX"}, {"", "x:y"}, {"../hand", "hand"}};
	for (const Case& c : bad) {
		const DeleteOutcome o = runDelete(reqFor(c.slug, DeleteScope::OnlyInstalled, c.dir, true), envFor(d, d.sd));
		if (o.state == DeleteOutcome::State::Done && snap(d.sd) != before) std::printf("  no-record delete of '%s'/'%s' changed the card\n", c.slug, c.dir);
		CHECK(snap(d.sd) == before);
		if (o.state != DeleteOutcome::State::Failed) std::printf("  no-record delete of '%s'/'%s' was not refused\n", c.slug, c.dir);
		CHECK(o.state == DeleteOutcome::State::Failed);
	}
	// The real spelling is found whatever case the UI had (FAT is case-insensitive; on ext4 an exact name or nothing).
	const DeleteOutcome ok = runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "hand", true), envFor(d, d.sd));
	CHECK(ok.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/hand") && there(d.sd + "/apps/other/boot.dol") && there(d.sd + "/apps/OpenShop/installed/x.json"));
	CHECK(get(d.sd + "/boot.dol") == "root" && get(d.sd + "/private/x") == "p");
	// A "Not in catalog" folder (no slug): any single folder name.
	const DeleteOutcome free = runDelete(reqFor("", DeleteScope::OnlyInstalled, "other", true), envFor(d, d.sd));
	CHECK(free.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/other") && there(d.sd + "/apps"));
	// Another manifest names the folder: refused.
	{
		Dev e;
		put(e.sd + "/apps/foo/boot.dol", "b");
		Manifest m = rawManifest("someone", "sd");
		m.dirs.push_back(dirOf("apps/FOO", true, false, {"apps/FOO/boot.dol"}));
		CHECK(saveRaw(e.sd, m));
		const Snap eb = snap(e.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(e, e.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::FolderOwned && snap(e.sd) == eb);
	}
	// The folder is a symlink: kept (and reported as a failure, never "deleted").
	{
		Dev e;
		mkd(e.sd + "/apps");
		CHECK(symlink(d.outside.c_str(), (e.sd + "/apps/hand").c_str()) == 0);
		const Snap ob = snap(d.outside);
		const DeleteOutcome o = runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "hand", true), envFor(e, e.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && snap(d.outside) == ob && there(e.sd + "/apps/hand"));
	}
	// Gone already: nothing to do.
	CHECK(runDelete(reqFor("hand", DeleteScope::OnlyInstalled, "hand", true), envFor(d, d.sd)).state == DeleteOutcome::State::Done);
}

// ---- 3. power cuts ----------------------------------------------------------------------------------------------------------
// (a) the executor stopped after step N (afterStep returns true), then Delete is run again; (b) every filesystem removal after the Nth is refused,
// which freezes the card at that point (including the middle of a whole-tree removal).
static int g_removeBudget = 0;
static int cutRemove(const char* p) {
	if (g_removeBudget <= 0) return -1;
	g_removeBudget--;
	return std::remove(p);
}
static int cutRmdir(const char* p) {
	if (g_removeBudget <= 0) return -1;
	g_removeBudget--;
	return ::rmdir(p);
}
static int realStatForTest(const char* p, FileStat* o) {
	*o = FileStat{};
	struct stat st;
	if (::lstat(p, &st) != 0) return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
	o->exists = true;
	o->isDir = S_ISDIR(st.st_mode);
	o->isLink = S_ISLNK(st.st_mode);
	return 0;
}
static bool realListForTest(const std::string& dir, std::vector<std::string>& names) {
	names.clear();
	std::error_code ec;
	for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) names.push_back(it->path().filename().string());
	return !ec;
}

struct Scenario {
	const char* name;
	DeleteScope scope;
	void (*build)(Dev&);
	std::set<std::string> mayRemove; // every path the delete is allowed to touch (a folder entry allows its whole subtree)
	std::set<std::string> mustKeep;
};

static bool allowed(const std::set<std::string>& may, const std::string& rel) {
	for (const std::string& a : may)
		if (rel == a || rel.rfind(a + "/", 0) == 0) return true;
	return false;
}

static void buildPowerA(Dev& d) {
	CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub", "foo/emptydata"}));
	CHECK(installApp(d, d.sd, "bar", {{"apps/bar/boot.dol", "bar"}, {"config/shared/c.ini", "c"}}));
	put(d.sd + "/apps/foo/save.dat", "my save");
	put(d.sd + "/foo/data/user.sav", "mine");
	put(d.sd + "/unrelated/f", "u");
}
static void buildPowerB(Dev& d) {
	CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub"}));
	put(d.sd + "/apps/foo/deep/a/b/user.sav", "deep save");
	put(d.sd + "/apps/foo/lang/more.txt", "x");
	put(d.sd + "/unrelated/f", "u");
}

static void testPowerCuts() {
	const std::set<std::string> mayA = {"apps/foo/boot.dol", "apps/foo/meta.xml", "apps/foo/lang", "apps/foo/emptysub", "foo", "config/foo", "apps/OpenShop/installed/foo.json"};
	std::vector<Scenario> sc = {
	    {"installed-only", DeleteScope::OnlyInstalled, buildPowerA, mayA, {"apps/foo/save.dat", "foo/data/user.sav", "unrelated/f", "apps/bar/boot.dol", "config/shared/c.ini", "apps/OpenShop/installed/bar.json"}},
	    {"everything", DeleteScope::Everything, buildPowerB, {"apps/foo", "foo", "config/foo", "config", "apps/OpenShop/installed/foo.json"}, {"unrelated/f"}},
	};
	// Pass 1 (executor stops after step N, like a process that dies between two removals); pass 2 (the file system itself freezes after K removals).
	for (int pass = 0; pass < 2; pass++) {
		for (const Scenario& s : sc) {
			// The uninterrupted result, and the number of steps / removals it takes.
			Snap finalSnap;
			size_t steps = 0;
			int removals = 0;
			{
				Dev d;
				s.build(d);
				DeleteEnv e = envFor(d, d.sd);
				const Snap before = snap(d.sd);
				const DeleteOutcome o = runDelete(reqFor("foo", s.scope, "foo"), e);
				CHECK(o.state == DeleteOutcome::State::Done);
				steps = o.steps;
				finalSnap = snap(d.sd);
				removals = (int)removedBetween(before, finalSnap).size() + 4;
				for (const std::string& k : s.mustKeep) CHECK(finalSnap.count(k));
				for (const std::string& r : removedBetween(before, finalSnap)) CHECK(allowed(s.mayRemove, r));
			}
			const int limit = pass == 0 ? (int)steps : removals + 8;
			std::printf("  power cuts: %s, %s: %d cut points\n", s.name, pass == 0 ? "stop after each step" : "file system frozen after each removal", limit + 1);
			for (int cut = 0; cut <= limit; cut++) {
				Dev d;
				s.build(d);
				const Snap before = snap(d.sd);
				DeleteEnv e = envFor(d, d.sd);
				DeleteOutcome o;
				if (pass == 0) {
					e.afterStep = [cut](size_t step, const std::string&) { return (int)step + 1 >= cut; };
					o = cut == 0 ? DeleteOutcome() : runDelete(reqFor("foo", s.scope, "foo"), e);
				} else {
					g_removeBudget = cut;
					e.ops.stat = &realStatForTest;
					e.ops.list = &realListForTest;
					e.ops.remove = &cutRemove;
					e.ops.rmdir = &cutRmdir;
					o = runDelete(reqFor("foo", s.scope, "foo"), e);
				}
				const Snap mid = snap(d.sd);
				// Invariant 1: a cut never removes more than the delete may remove, never adds or changes anything.
				for (const std::string& r : removedBetween(before, mid)) {
					if (!allowed(s.mayRemove, r)) std::printf("  [%s pass %d cut %d] removed %s\n", s.name, pass, cut, r.c_str());
					CHECK(allowed(s.mayRemove, r));
				}
				CHECK(!addedBetween(before, mid) && !changed(before, mid));
				for (const std::string& k : s.mustKeep) CHECK(mid.count(k));
				// Invariant 2: the record is there until everything before it has gone (it is removed last).
				const bool recordGone = !mid.count("apps/OpenShop/installed/foo.json");
				if (recordGone) CHECK(o.state == DeleteOutcome::State::Done);
				if (pass == 1 && cut < removals - 4) CHECK(!recordGone || o.state == DeleteOutcome::State::Done);
				// Recovery = run Delete again (same request). It finishes the job and lands exactly where the uninterrupted run did.
				if (!recordGone) {
					DeleteEnv e2 = envFor(d, d.sd);
					const DeleteOutcome again = runDelete(reqFor("foo", s.scope, "foo"), e2);
					CHECK(again.state == DeleteOutcome::State::Done);
					if (snap(d.sd) != finalSnap) { std::printf("  [%s pass %d cut %d] re-run ended elsewhere\n", s.name, pass, cut); }
					CHECK(snap(d.sd) == finalSnap);
				} else {
					CHECK(mid == finalSnap);
				}
			}
		}
	}
}

// ---- 4. a property check over random cards ----------------------------------------------------------------------------------
// The ORACLE (review M4): an independent statement of what a Delete may remove, built ONLY from the device snapshot and the raw JSON of the records on it
// (jansson, no Manifest type, no planner primitive, no claimKey). It is deliberately STRICTER than the code under test:
//   * a path another record names counts as claimed under a key that collapses every run of non-ASCII bytes into one placeholder and lower-cases ASCII
//     (broader than the code's own key);
//   * files: only the target's dirs[].files and files[] (preexisting explicitly false), when nobody else names them;
//   * folders: createdSubdirs[], createdDirs[] and dirs[].path (created:true), when nobody else names them (and a folder only disappears if all it held did);
//   * a whole tree: only with scope Everything, only "apps/<name>" with name equal to the slug (ASCII, case-insensitive), created or adopted, nobody else's;
//   * never "apps/OpenShop" (apart from the target's own record), never a system root, never a file directly in the root.
// Whatever the code removes beyond this set is a failure, whatever the records say.
// The oracle's own, independent normalisation of a claimed spelling (round 2, M1): '\\' = '/', a leading sd:/usb: dropped, empty and "." segments dropped, trailing dots
// and spaces of a segment stripped.
static std::string onorm(std::string s) {
	for (char& c : s) if (c == '\\') c = '/';
	std::string low = s;
	for (char& c : low) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
	size_t i = 0;
	if (low.rfind("sd:", 0) == 0) i = 3;
	else if (low.rfind("usb:", 0) == 0) i = 4;
	std::string out;
	while (i <= s.size()) {
		size_t j = s.find('/', i);
		if (j == std::string::npos) j = s.size();
		size_t e = j;
		while (e > i && (s[e - 1] == '.' || s[e - 1] == ' ')) e--;
		if (e > i) out += (out.empty() ? "" : "/") + s.substr(i, e - i);
		i = j + 1;
	}
	return out;
}
static std::string okey(const std::string& raw) {
	const std::string s = onorm(raw);
	std::string o;
	bool run = false;
	for (size_t k = 0; k < s.size(); k++) {
		const unsigned char c = (unsigned char)s[k];
		// the code points whose case partner is ASCII (round 2, nice): U+0130 / U+0131 = i, U+017F = s, U+212A = k
		if (s.compare(k, 2, "\xc4\xb0") == 0 || s.compare(k, 2, "\xc4\xb1") == 0) { o += 'i'; k += 1; run = false; continue; }
		if (s.compare(k, 2, "\xc5\xbf") == 0) { o += 's'; k += 1; run = false; continue; }
		if (s.compare(k, 3, "\xe2\x84\xaa") == 0) { o += 'k'; k += 2; run = false; continue; }
		if (c >= 0x80) {
			if (!run) o += '\x01';
			run = true;
		} else {
			run = false;
			o += (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
		}
	}
	return o;
}
static std::string lowerAscii(std::string s) {
	for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
	return s;
}
struct OracleSet {
	std::set<std::string> files, dirs, trees;
};
static std::vector<std::string> rawStrings(json_t* arr) {
	std::vector<std::string> out;
	size_t i;
	json_t* v;
	json_array_foreach(arr, i, v) if (json_is_string(v)) out.push_back(json_string_value(v));
	return out;
}
// The oracle's own FAT-alias reading (round 3, L4), written from the spec, not from the code: a segment "<1-6 chars>~<digits>[.<1-3 chars>]" directly under apps/ claims
// every apps/<name> whose lower-case name starts with the part before the '~'.
static bool oAliasBase(const std::string& seg, std::string& base) {
	const size_t t = seg.find('~');
	if (t == std::string::npos || t < 1 || t > 6 || seg.find_first_of("./") < t) return false;
	size_t i = t + 1;
	const size_t d0 = i;
	while (i < seg.size() && seg[i] >= '0' && seg[i] <= '9') i++;
	if (i == d0) return false;
	if (i < seg.size() && !(seg[i] == '.' && seg.size() - i - 1 >= 1 && seg.size() - i - 1 <= 3 && seg.find('.', i + 1) == std::string::npos)) return false;
	base = seg.substr(0, t);
	return true;
}
// Is `okeyPath` (an okey) inside an app folder some alias claim in `okeys` could name?
static bool oAliasClaims(const std::set<std::string>& okeys, const std::string& okeyPath) {
	if (okeyPath.rfind("apps/", 0) != 0) return false;
	const std::string name = okeyPath.substr(5, okeyPath.find('/', 5) == std::string::npos ? std::string::npos : okeyPath.find('/', 5) - 5);
	for (const std::string& k : okeys) {
		if (k.rfind("apps/", 0) != 0) continue;
		const std::string seg = k.substr(5, k.find('/', 5) == std::string::npos ? std::string::npos : k.find('/', 5) - 5);
		std::string base;
		if (oAliasBase(seg, base) && name.rfind(base, 0) == 0) return true;
	}
	return false;
}
static OracleSet oracleFor(const Snap& before, const std::string& slug, DeleteScope scope) {
	const std::string recDir = "apps/OpenShop/installed/";
	struct Rec { std::string name; json_t* j; };
	std::vector<Rec> recs;
	for (const auto& [rel, content] : before) {
		if (rel.rfind(recDir, 0) != 0 || rel.size() <= recDir.size() + 5 || rel.compare(rel.size() - 5, 5, ".json") != 0) continue;
		json_error_t err;
		json_t* j = json_loads(content.c_str(), 0, &err);
		if (j) recs.push_back({rel.substr(recDir.size(), rel.size() - recDir.size() - 5), j});
	}
	std::set<std::string> claimed;
	for (const Rec& r : recs) {
		if (lowerAscii(r.name) == lowerAscii(slug)) continue;
		json_t* dirs = json_object_get(r.j, "dirs");
		size_t i;
		json_t* d;
		json_array_foreach(dirs, i, d) {
			if (json_is_string(json_object_get(d, "path"))) claimed.insert(okey(json_string_value(json_object_get(d, "path"))));
			for (const char* k : {"files", "createdSubdirs"}) for (const std::string& p : rawStrings(json_object_get(d, k))) claimed.insert(okey(p));
		}
		json_t* f;
		json_array_foreach(json_object_get(r.j, "files"), i, f) if (json_is_string(json_object_get(f, "path"))) claimed.insert(okey(json_string_value(json_object_get(f, "path"))));
		for (const std::string& p : rawStrings(json_object_get(r.j, "createdDirs"))) claimed.insert(okey(p));
	}
	// An app folder is also claimed by any claim INSIDE it (round 2, M1): "apps/<x>/<anything>" claims "apps/<x>".
	std::set<std::string> claimedFolders;
	for (const std::string& k : claimed)
		if (k.rfind("apps/", 0) == 0) claimedFolders.insert(k.substr(0, k.find('/', 5)));
	for (const std::string& k : claimedFolders) claimed.insert(k);
	const std::set<std::string> claimedRaw = claimed; // (alias claims are asked of the raw set: an alias segment may itself be the claimed folder)
	auto isClaimed = [&](const std::string& rawPath) { return claimed.count(okey(rawPath)) > 0 || oAliasClaims(claimedRaw, okey(rawPath)); };
	OracleSet o;
	for (const char* suf : {".json", ".json.bak", ".json.tmp"}) o.files.insert(recDir + slug + suf);
	for (const Rec& r : recs) {
		if (lowerAscii(r.name) != lowerAscii(slug)) continue;
		size_t i;
		json_t* d;
		json_array_foreach(json_object_get(r.j, "dirs"), i, d) {
			const char* dp = json_string_value(json_object_get(d, "path"));
			if (!dp) continue;
			const std::string path = dp;
			for (const std::string& p : rawStrings(json_object_get(d, "files"))) if (!isClaimed(p)) o.files.insert(p);
			for (const std::string& p : rawStrings(json_object_get(d, "createdSubdirs"))) if (!isClaimed(p)) o.dirs.insert(p);
			const bool created = json_is_true(json_object_get(d, "created")), adopted = json_is_true(json_object_get(d, "adopted"));
			if (created && !isClaimed(path)) o.dirs.insert(path);
			if (scope == DeleteScope::Everything && (created || adopted) && !isClaimed(path) && path.rfind("apps/", 0) == 0 && path.find('/', 5) == std::string::npos &&
			    lowerAscii(path.substr(5)) == lowerAscii(slug))
				o.trees.insert(path);
		}
		json_t* f;
		json_array_foreach(json_object_get(r.j, "files"), i, f) {
			const char* fp = json_string_value(json_object_get(f, "path"));
			if (fp && json_is_false(json_object_get(f, "preexisting")) && !isClaimed(fp)) o.files.insert(fp);
		}
		for (const std::string& p : rawStrings(json_object_get(r.j, "createdDirs"))) if (!isClaimed(p)) o.dirs.insert(p);
	}
	for (Rec& r : recs) json_decref(r.j);
	return o;
}
static const char* recDirOf() { return "apps/OpenShop/installed/"; }
// Returns the number of removed paths checked.
static int oracleCheck(const Snap& before, const Snap& after, const std::string& slug, DeleteScope scope, const std::string& tag) {
	const OracleSet o = oracleFor(before, slug, scope);
	int n = 0;
	static const char* const kSys[] = {"private", "title", "shared2", "ticket", "sys", "import", "meta", "tmp"};
	for (const std::string& r : removedBetween(before, after)) {
		n++;
		bool ok = o.files.count(r) > 0;
		for (const std::string& t : o.trees) if (r == t || r.rfind(t + "/", 0) == 0) ok = true;
		if (!ok && before.at(r) == "<dir>" && o.dirs.count(r)) ok = true;
		const std::string top = lowerAscii(r.substr(0, r.find('/')));
		const bool apps = top == "apps";
		const bool hard = (apps && r.size() > 5 && lowerAscii(r).rfind("apps/openshop", 0) == 0 && r.rfind("apps/OpenShop/installed/" + slug + ".json", 0) != 0) || r == "apps" ||
		                  (r.find('/') == std::string::npos && before.at(r) != "<dir>");
		bool sys = false;
		for (const char* s : kSys) if (top == s) sys = true;
		if (!ok || hard || sys) {
			std::printf("  [%s] removed outside the oracle's set: %s (target %s)\n", tag.c_str(), r.c_str(), slug.c_str());
			for (const auto& [rel, content] : before) if (rel.rfind(recDirOf(), 0) == 0) std::printf("    %s: %s\n", rel.c_str(), content.c_str());
		}
		CHECK(ok && !hard && !sys);
	}
	return n;
}

static uint32_t g_seed = 12345;
static uint32_t rnd() { g_seed = g_seed * 1664525u + 1013904223u; return g_seed >> 8; }
static std::string pick(const std::vector<std::string>& v) { return v[rnd() % v.size()]; }

// Swaps the case of the Unicode letters the pool uses, or of the ASCII ones, so a path becomes a case variant of itself.
static std::string variantOf(std::string p) {
	static const std::pair<const char*, const char*> kPairs[] = {{"\xc3\x89", "\xc3\xa9"}, {"\xe1\xba\xa0", "\xe1\xba\xa1"}, {"\xd4\xb1", "\xd5\xa1"}, {"\xef\xbc\xa1", "\xef\xbd\x81"}, {"\xe1\xb8\x80", "\xe1\xb8\x81"}};
	const uint32_t mode = rnd() % 3;
	if (mode == 0) {
		for (char& c : p) if (c >= 'a' && c <= 'z') c = (char)(c - 32);
		return p;
	}
	for (const auto& pr : kPairs) {
		for (int dir = 0; dir < 2; dir++) {
			const std::string from = dir ? pr.second : pr.first, to = dir ? pr.first : pr.second;
			size_t at = p.find(from);
			if (at != std::string::npos) { p.replace(at, from.size(), to); return p; }
		}
	}
	for (char& c : p) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); // no Unicode in it: lower case
	return p;
}

// Tampers with the records on the device (the JSON text itself, as a hostile or corrupt card would have it).
static void mutateRecords(Dev& d, const std::vector<std::string>& slugs, const std::vector<std::string>& pool) {
	const int steps = 1 + (int)(rnd() % 3);
	for (int s = 0; s < steps; s++) {
		const std::string slug = pick(slugs);
		const std::string file = d.sd + "/apps/OpenShop/installed/" + slug + ".json";
		json_error_t err;
		json_t* j = json_load_file(file.c_str(), 0, &err);
		if (!j) continue;
		json_t* dirs = json_object_get(j, "dirs");
		json_t* d0 = json_array_get(dirs, 0);
		json_t* files = json_object_get(j, "files");
		json_t* cds = json_object_get(j, "createdDirs");
		auto addOutside = [&](const std::string& path, bool pre) {
			json_t* o = json_object();
			json_object_set_new(o, "path", json_string(path.c_str()));
			json_object_set_new(o, "preexisting", json_boolean(pre));
			json_array_append_new(files, o);
		};
		const std::string some = pool.empty() ? std::string("config/a") : pick(pool);
		switch (rnd() % 16) {
		case 0: if (d0) json_object_set_new(d0, "created", json_boolean(!json_is_true(json_object_get(d0, "created")))); break;
		case 1: if (d0) json_object_set_new(d0, "adopted", json_boolean(!json_is_true(json_object_get(d0, "adopted")))); break;
		case 2: addOutside(some, false); break;                                  // a path somebody else lists (or a user's file)
		case 3: addOutside(variantOf(some), false); break;                       // ... in another spelling
		case 4: if (d0) json_array_append_new(json_object_get(d0, "files"), json_string(variantOf(some).c_str())); break;
		case 5: json_array_append_new(cds, json_string(pick({"apps", "apps/OpenShop", "Apps", "private", "sys", ".", "..", "apps/app0", variantOf(some)}).c_str())); break;
		case 6: { // a folder entry naming ANOTHER app's folder, or a bystander's
			json_t* nd = json_object();
			json_object_set_new(nd, "path", json_string(pick({"apps/app0", "apps/APP1", "apps/app2", "apps/Bystander", "apps/OpenShop"}).c_str()));
			json_object_set_new(nd, "created", json_true());
			json_object_set_new(nd, "adopted", json_boolean(rnd() & 1));
			json_object_set_new(nd, "files", json_array());
			json_object_set_new(nd, "createdSubdirs", json_array());
			json_array_append_new(dirs, nd);
			break;
		}
		case 7: if (json_array_size(files)) json_array_append(files, json_array_get(files, 0)); break; // listed twice
		case 8: if (json_array_size(files)) json_object_set_new(json_array_get(files, 0), "preexisting", json_true()); break;
		case 9: if (d0) json_array_append_new(json_object_get(d0, "createdSubdirs"), json_string(variantOf(some).c_str())); break;
		case 10: if (d0) json_object_set_new(d0, "files", json_array()); break;
		case 11: addOutside("apps/Bystander/boot.dol", false); break;
		case 12: addOutside(pick({"private/x", "boot.dol", "apps/OpenShop/installed/app1.json", "Games/x.sav", "x/user0.sav"}), false); break;
		case 14: { // a malformed spelling of ANOTHER app's (or a bystander's) folder, as a dirs[] entry (round 2, M1)
			static const char* const kSpell[] = {"apps/%s/", "apps\\%s", "./apps/%s", "apps//%s", "apps/%s.", "apps/%s ", "sd:/apps/%s", "/apps/%s", "APPS/%s", "USB:/apps/%s"};
			char buf[96];
			std::snprintf(buf, sizeof buf, kSpell[rnd() % 10], pick({"app0", "app1", "app2", "Bystander"}).c_str());
			json_t* nd = json_object();
			json_object_set_new(nd, "path", json_string(buf));
			json_object_set_new(nd, "created", json_true());
			json_object_set_new(nd, "adopted", json_boolean(rnd() & 1));
			json_object_set_new(nd, "files", json_array());
			json_object_set_new(nd, "createdSubdirs", json_array());
			json_array_append_new(dirs, nd);
			break;
		}
		case 15: if (rnd() % 4 == 0) { // a FAT short alias of another app's folder (round 3, L4); the oracle reads it as claiming every folder starting with its base
			json_t* nd = json_object();
			json_object_set_new(nd, "path", json_string(pick({"apps/APP~1", "apps/BYSTAN~1", "apps/APP~12.TXT", "apps\\\\BYSTAN~2", "apps/A~1"}).c_str()));
			json_object_set_new(nd, "created", json_true());
			json_object_set_new(nd, "adopted", json_boolean(rnd() & 1));
			json_object_set_new(nd, "files", json_array());
			json_object_set_new(nd, "createdSubdirs", json_array());
			json_array_append_new(dirs, nd);
			break;
		}
		addOutside(pick({"apps/app0/plugin.dol", "apps/app1/x/y", "apps/APP2/plugin.dol", "apps/Bystander/plugin.dol", "apps\\app1\\z"}), false); break; // a file inside another app's folder
		case 13: if (json_array_size(files)) json_object_set_new(json_array_get(files, 0), "path", json_string(variantOf(json_string_value(json_object_get(json_array_get(files, 0), "path"))).c_str())); break;
		}
		json_dump_file(j, file.c_str(), JSON_COMPACT | JSON_ENSURE_ASCII);
		json_decref(j);
	}
}

static void runOracleProperty(bool mutate, int iterations) {
	const std::vector<std::string> outsideTops = {"config", "Snes9xRX", "MCBACKUP", "wiiflow", "Games", "x"};
	const std::vector<std::string> names = {"a", "b", "Cafe", "CAF\xc3\x89", "caf\xc3\xa9", "d.txt", "e.ini", "\xe1\xba\xa0pp", "\xe1\xba\xa1pp", "\xd4\xb1\xd5\xa1"};
	// (U+0130 / U+0131 / U+017F / U+212A are refused by the name rules, so no installable path holds them: they are covered by the oracle's key and by kUniPairs.)
	int runs = 0, removedTotal = 0;
	for (int iter = 0; iter < iterations; iter++) {
		Dev d;
		const DeleteScope scope = (iter & 1) ? DeleteScope::Everything : DeleteScope::OnlyInstalled;
		// 2-3 apps, each with a few files inside its folder and outside, some of them shared, plus user files all over.
		const int apps = 2 + (int)(rnd() % 2);
		std::vector<std::string> slugs, pool;
		for (int a = 0; a < apps; a++) {
			const std::string slug = "app" + std::to_string(a);
			std::vector<std::pair<std::string, std::string>> files = {{"apps/" + slug + "/boot.dol", "b"}};
			const int n = 1 + (int)(rnd() % 4);
			for (int i = 0; i < n; i++) {
				std::string p = (rnd() % 3 == 0 ? "apps/" + slug : pick(outsideTops)) + "/" + pick(names);
				if (rnd() % 2) p += "/" + pick(names);
				if (p.size() > 5 && p.find('.') == std::string::npos) p += "/f.dat";
				files.push_back({p, "c" + std::to_string(rnd() % 1000)});
			}
			// A path that is a prefix of another is a file and a folder at once: drop the shorter ones.
			std::vector<std::pair<std::string, std::string>> clean;
			for (auto& f : files) {
				bool bad = false;
				for (auto& g : files) if (&g != &f && (g.first.rfind(f.first + "/", 0) == 0 || (foldKeyUnicode(g.first) == foldKeyUnicode(f.first) && &g < &f))) bad = true;
				if (!bad) clean.push_back(f);
			}
			if (!installApp(d, d.sd, slug, clean)) continue;
			slugs.push_back(slug);
			for (auto& f : clean) pool.push_back(f.first);
		}
		// User files in random places, including inside the app folders and the outside folders.
		for (int i = 0, u = (int)(rnd() % 6); i < u; i++) {
			std::string p = (rnd() % 2 ? "apps/app" + std::to_string(rnd() % apps) : pick(outsideTops)) + "/user" + std::to_string(i) + (rnd() % 2 ? "/s.sav" : ".sav");
			if (!there(d.sd + "/" + p)) put(d.sd + "/" + p, "user" + std::to_string(i));
		}
		put(d.sd + "/apps/Bystander/boot.dol", "other app");
		put(d.sd + "/private/x", "sys");
		if (slugs.empty()) continue;
		if (mutate) mutateRecords(d, slugs, pool);
		const std::string target = pick(slugs);
		// What the scope dialog would have offered: every folder the (tampered) record names.
		DeleteRequest rq = reqFor(target, scope);
		{
			json_error_t err;
			json_t* j = json_load_file((d.sd + "/apps/OpenShop/installed/" + target + ".json").c_str(), 0, &err);
			size_t i;
			json_t* dd;
			if (j) json_array_foreach(json_object_get(j, "dirs"), i, dd)
				if (json_is_string(json_object_get(dd, "path"))) {
					const std::string path = json_string_value(json_object_get(dd, "path"));
					rq.everythingDirs.push_back(path.substr(path.rfind('/') + 1));
				}
			if (j) json_decref(j);
		}
		const Snap before = snap(d.sd), outsideBefore = snap(d.outside);
		const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
		const Snap after = snap(d.sd);
		runs++;
		CHECK(snap(d.outside) == outsideBefore);
		CHECK(!addedBetween(before, after) && !changed(before, after));
		CHECK(after.count("apps/Bystander/boot.dol") && after.count("private/x") && after.count("apps/OpenShop"));
		removedTotal += oracleCheck(before, after, target, scope, std::string(mutate ? "mutated" : "plain") + " iter " + std::to_string(iter) + " scope " + std::to_string((int)scope));
		// A refused or failed delete changed nothing it should not have; a Done one never left the card half-recorded: the record is gone only when it is Done.
		if (o.state != DeleteOutcome::State::Done) CHECK(after.count("apps/OpenShop/installed/" + target + ".json") || !before.count("apps/OpenShop/installed/" + target + ".json"));
	}
	std::printf("  oracle property (%s): %d runs, %d removals checked\n", mutate ? "tampered records" : "records as installed", runs, removedTotal);
	CHECK(runs > iterations / 2 && (mutate || removedTotal > 100));
}

static void testProperty() {
	runOracleProperty(false, 120);
	runOracleProperty(true, 240);
}

// ---- 6. review fixes of 2026-12-02 ------------------------------------------------------------------------------------------

// H1: the over-claiming key, with the reviewer's pairs (uni.cpp / fold.cpp): Latin Extended Additional, Armenian, fullwidth, Greek, the ASCII-partner code points.
static const char* const kUniPairs[][2] = {{"\xe1\xba\xa0pp", "\xe1\xba\xa1pp"}, {"\xe1\xb8\x80", "\xe1\xb8\x81"}, {"\xd4\xb1x", "\xd5\xa1x"}, {"\xef\xbc\xa1", "\xef\xbd\x81"},
                                           {"\xe2\x84\xa6", "\xcf\x89"}, {"\xc7\x85", "\xc7\x86"}, {"\xe2\x85\xa0", "\xe2\x85\xb0"}, {"\xc4\xb0", "i"}, {"\xc4\xb1", "I"},
                                           {"\xc5\xbf", "s"}, {"\xe2\x84\xaa", "k"}, {"CAF\xc3\x89", "caf\xc3\xa9"}};
static void testClaimKey() {
	for (const auto& pr : kUniPairs) {
		const bool same = claimKey(pr[0]) == claimKey(pr[1]);
		if (!same) std::printf("  claimKey differs for '%s' / '%s'\n", pr[0], pr[1]);
		CHECK(same);
	}
	CHECK(claimKey("Apps/Foo/Boot.DOL") == "apps/foo/boot.dol");
	CHECK(claimKey("apps/a") != claimKey("apps/b") && claimKey("e") != claimKey("\xc3\xa9") && claimKey("ab") != claimKey("a\xc3\xa9" "b"));
	CHECK(claimKey("a\xc3\xa9") != claimKey("a\xc3\xa9\xc3\xa9"));        // the NUMBER of non-ASCII letters still counts: one placeholder each
	CHECK(claimKey("\xff") == claimKey("\xfe") && claimKey("a\xc3") == "a\x01"); // an invalid byte is one placeholder
	CHECK(claimKey("") == "");
}

// H1 in the planner: a folder or an outside file another record names in another spelling is claimed (never planned for removal), both ways round.
static void testClaimsUnicode() {
	for (const auto& pr : kUniPairs) {
		for (int swap = 0; swap < 2; swap++) {
			const std::string A = pr[swap], B = pr[1 - swap];
			if (!validateEntryName("apps/" + A + "/x").ok || !validateEntryName("apps/" + B + "/x").ok) continue; // (the name rules already refuse a few of these, e.g. U+0130)
			Manifest b = rawManifest("bee", "sd");
			b.dirs.push_back(dirOf("apps/" + B, true, false, {"apps/" + B + "/boot.dol"}));
			b.files.push_back({"cfg/" + B + "/shared.ini", false});
			b.files.push_back({"Cfg/" + B, false});
			b.createdDirs.push_back({"cfg/" + B, true});
			Manifest a = rawManifest("ay", "sd");
			a.dirs.push_back(dirOf("apps/" + A, true, false, {"apps/" + A + "/boot.dol"}));
			a.files.push_back({"cfg/" + A + "/shared.ini", false});
			a.files.push_back({"cfg/" + A + "/own.ini", false});
			a.createdDirs.push_back({"cfg/" + A, true});
			a.createdDirs.push_back({"cfg", true});
			validateManifest(a);
			validateManifest(b);
			const ManifestIndex ix = buildManifestIndex({b});
			const Ownership own{true, &ix, ""};
			for (DeleteScope sc : {DeleteScope::OnlyInstalled, DeleteScope::Everything}) {
				const DeletePlan p = planDelete(a, own, allDirs(), sc);
				CHECK(!hasOp(p, DeleteOpKind::Tree, "apps/" + A));            // the folder is claimed: never a whole tree
				CHECK(!hasOp(p, DeleteOpKind::EmptyDir, "apps/" + A));        // ... nor removed as "created by us"
				CHECK(!hasPath(p, "apps/" + A + "/boot.dol"));                // ... and the file inside it is the other's too
				CHECK(!hasPath(p, "cfg/" + A + "/shared.ini") && !hasPath(p, "cfg/" + A)); // outside file and created folder
				if (!hasOp(p, DeleteOpKind::File, "cfg/" + A + "/own.ini")) std::printf("  own.ini not planned for A='%s' B='%s'\n", A.c_str(), B.c_str());
				CHECK(hasOp(p, DeleteOpKind::File, "cfg/" + A + "/own.ini"));   // what is only ours still goes
			}
			CHECK(everythingEligible(a, own).empty());
			CHECK(!deleteFacts(a, own).known || deleteFacts(a, own).everythingDirs.empty());
			// On a card: the other app's folder, files and records are untouched; the delete keeps the claimed ones of ours too (it only ever keeps more).
			Dev d;
			put(d.sd + "/apps/" + A + "/boot.dol", "a");
			put(d.sd + "/apps/" + B + "/boot.dol", "b");
			put(d.sd + "/cfg/" + A + "/shared.ini", "s");
			put(d.sd + "/cfg/" + A + "/own.ini", "o");
			CHECK(saveRaw(d.sd, a) && saveRaw(d.sd, b));
			const Snap before = snap(d.sd);
			DeleteRequest rq = reqFor("ay", DeleteScope::Everything, A);
			const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
			CHECK(o.state == DeleteOutcome::State::Done);
			CHECK(there(d.sd + "/apps/" + B + "/boot.dol") && there(d.sd + "/apps/" + A + "/boot.dol") && there(d.sd + "/cfg/" + A + "/shared.ini"));
			CHECK(!there(d.sd + "/cfg/" + A + "/own.ini"));
			CHECK(there(d.sd + "/apps/OpenShop/installed/bee.json") && !there(d.sd + "/apps/OpenShop/installed/ay.json"));
			for (const std::string& r : removedBetween(before, snap(d.sd))) CHECK(r == "cfg/" + A + "/own.ini" || r == "apps/OpenShop/installed/ay.json");
		}
	}
	// A path in ANOTHER record that fails the path rules still claims (review M4): the file it names is kept.
	{
		Dev d;
		put(d.sd + "/apps/foo/boot.dol", "f");
		put(d.sd + "/apps/foo/x.dat", "x");
		Manifest foo = rawManifest("foo", "sd");
		foo.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol", "apps/foo/x.dat"}));
		Manifest bad = rawManifest("bad", "sd");
		bad.dirs.push_back(dirOf("apps/bad", true, false, {"apps/foo/x.dat", "apps/bad/../foo/boot.dol"})); // outside its own folder: invalid, but it says something
		CHECK(saveRaw(d.sd, foo) && saveRaw(d.sd, bad));
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && there(d.sd + "/apps/foo/x.dat") && !there(d.sd + "/apps/foo/boot.dol"));
	}
}

// D1 (user decision 2026-12-02): records that cannot be read allow ONE delete, the confirmed whole-folder delete of the app's own folder.
static void testUnreadableWholeFolder() {
	const std::string junk = "apps/OpenShop/installed/zzz.json";
	auto mk = [&](Dev& d, bool withOwnRecord) {
		if (withOwnRecord) CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub", "foo/emptydata"}));
		else put(d.sd + "/apps/foo/boot.dol", "dol");
		put(d.sd + "/apps/foo/save.dat", "my save");
		put(d.sd + "/apps/foo/deep/a/b/user.sav", "deep");
		put(d.sd + "/apps/bar/boot.dol", "bar");
		put(d.sd + "/" + junk, "{ not json");
	};
	for (int own = 0; own < 2; own++) { // with and without the app's own (readable) record
		Dev d;
		mk(d, own == 1);
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && o.remainingDir.empty());
		CHECK(!there(d.sd + "/apps/foo"));                                   // the whole folder, saves and all
		CHECK(there(d.sd + "/apps/bar/boot.dol") && there(d.sd + "/" + junk)); // nothing else, and the unreadable record is left as it was
		CHECK(o.manifestRemoved == (own == 1) && !there(d.sd + "/apps/OpenShop/installed/foo.json"));
		if (own) CHECK(there(d.sd + "/foo/data/readme.txt") && there(d.sd + "/config/foo/x.ini")); // nothing outside apps/ (the record's other files stay)
		for (const std::string& r : removedBetween(before, snap(d.sd))) CHECK(r == "apps/foo" || r.rfind("apps/foo/", 0) == 0 || r == "apps/OpenShop/installed/foo.json");
		CHECK(!addedBetween(before, snap(d.sd)) && !changed(before, snap(d.sd)));
	}
	// "Everything" asked for at the same time changes nothing: it is the whole-folder delete either way; "only what installed" is not possible.
	{
		Dev d;
		mk(d, true);
		DeleteRequest rq = reqFor("foo", DeleteScope::Everything, "foo", true);
		const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/foo") && there(d.sd + "/config/foo/x.ini") && there(d.sd + "/apps/bar/boot.dol"));
	}
	// Refusals (nothing changes, the records are named): no whole-folder confirmation; the folder is not named like the app; no app (a "Not in catalog" folder).
	struct Case { const char* what; DeleteRequest rq; };
	std::vector<Case> cases = {
	    {"no confirmation", reqFor("foo", DeleteScope::OnlyInstalled, "foo", false)},
	    {"Everything without the confirmation", reqFor("foo", DeleteScope::Everything, "foo", false)},
	    {"another name than the app's", reqFor("foo", DeleteScope::OnlyInstalled, "bar", true)},
	    {"no slug", reqFor("", DeleteScope::OnlyInstalled, "foo", true)},
	    {"no dir", reqFor("foo", DeleteScope::OnlyInstalled, "", true)},
	    {"OpenShop's own folder", reqFor("openshop", DeleteScope::OnlyInstalled, "OpenShop", true)},
	    {"a dot name", reqFor("foo", DeleteScope::OnlyInstalled, "foo.", true)},
	    {"a path", reqFor("foo", DeleteScope::OnlyInstalled, "foo/deep", true)},
	};
	for (Case& c : cases) {
		Dev d;
		mk(d, true);
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(c.rq, envFor(d, d.sd));
		if (o.state != DeleteOutcome::State::Failed || snap(d.sd) != before) std::printf("  D1 refusal case failed: %s\n", c.what);
		CHECK(o.state == DeleteOutcome::State::Failed && snap(d.sd) == before);
		CHECK(o.unreadable.size() == 1 && o.unreadable[0] == junk);
	}
	// A READABLE record of another app that names the folder (in another case) refuses, whatever else is unreadable.
	{
		Dev d;
		mk(d, false);
		Manifest other = rawManifest("other", "sd");
		other.dirs.push_back(dirOf("apps/FOO", true, false, {"apps/FOO/x.dol"}));
		CHECK(saveRaw(d.sd, other));
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::FolderOwned && snap(d.sd) == before);
		CHECK(!o.unreadable.empty());
	}
	// A cut-short LIST of records (too many) is a damaged state too (the second 2026-12-02 decision): the same whole-folder delete of the app's own folder, nothing else.
	{
		Dev d;
		mk(d, false);
		for (size_t i = 0; i < kMaxManifestsPerDevice + 3; i++) {
			Manifest m = rawManifest("bulk" + std::to_string(i), "sd");
			m.dirs.push_back(dirOf("apps/bulk" + std::to_string(i), true, false, {}));
			spit(manifestPath(d.sd, m.slug), manifestToJson(m));
		}
		{ // anything but the whole-folder delete of the app's own folder is refused, naming the damage
			const Snap before = snap(d.sd);
			const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", false), envFor(d, d.sd));
			CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && o.damage.tooMany && snap(d.sd) == before);
			const DeleteOutcome o2 = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "bar", true), envFor(d, d.sd));
			CHECK(o2.state == DeleteOutcome::State::Failed && o2.damage.tooMany && snap(d.sd) == before);
		}
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && !there(d.sd + "/apps/foo") && there(d.sd + "/apps/bar/boot.dol"));
		for (const std::string& r : removedBetween(before, snap(d.sd))) CHECK(r == "apps/foo" || r.rfind("apps/foo/", 0) == 0);
	}
	// Re-validated at job time: when the unreadable record was fixed since the question, the app's own record wins (only what it lists goes).
	{
		Dev d;
		mk(d, true);
		CHECK(std::remove((d.sd + "/" + junk).c_str()) == 0);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0 && get(d.sd + "/apps/foo/save.dat") == "my save" && !there(d.sd + "/apps/foo/boot.dol"));
	}
	// ... and the other way: the app's folder is gone by the time the job runs: only its own record is left to remove.
	{
		Dev d;
		mk(d, true);
		std::error_code ec;
		fs::remove_all(d.sd + "/apps/foo", ec);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.manifestRemoved && !there(d.sd + "/apps/OpenShop/installed/foo.json") && there(d.sd + "/" + junk));
	}
	// A symlink where the folder should be: not followed, nothing removed, reported as not done.
	{
		Dev d;
		mk(d, false);
		std::error_code ec;
		fs::remove_all(d.sd + "/apps/foo", ec);
		fs::create_directory_symlink(d.outside, d.sd + "/apps/foo");
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && get(d.outside + "/secret.txt") == "do not touch");
	}
	// Names in the texts: the refusal names the records, at most three.
	{
		const std::vector<std::string> many = {"apps/OpenShop/installed/a.json", "apps/OpenShop/installed/b.json", "apps/OpenShop/installed/c.json", "apps/OpenShop/installed/d.json"};
		const std::string t = deleteErrorText(DeleteError::RecordsUnreadable, Device::Sd, many);
		CHECK(t.find("a.json") != std::string::npos && t.find("c.json") != std::string::npos && t.find("d.json") == std::string::npos && t.find("and 1 more") != std::string::npos);
		CHECK(deleteErrorText(DeleteError::RecordsUnreadable, Device::Sd).find("Can't read") == std::string::npos);
		DeleteDialogInput in;
		in.appName = "Foo";
		in.dirs = {"foo"};
		in.hasManifest = false;
		in.unreadableRecords = {junk};
		const DeleteConfirmText ct = deleteConfirmText(in);
		CHECK(ct.lead.find("couldn't be read") != std::string::npos);
		CHECK(ct.message == "OpenShop can't tell which files are the app's. The whole sd:/apps/foo folder will be deleted, including any saves or settings in it, or files another app keeps there.\n\nCan't read: apps/OpenShop/installed/zzz.json.");
		CHECK(ct.confirmLabel == "Delete" && ct.title == "Delete Foo?");
	}
}

// ---- round 2 of the 2026-12-02 review, and the user's second decision --------------------------------------------------------------------------
// "In case of damaged records/journal, limit deletes exclusively to the apps directory, and only the folder of that particular app."
static const std::string kInstalled = "apps/OpenShop/installed/";
static std::string rawJ(const std::string& slug, const std::string& dirs, const std::string& files = "[]", const std::string& cd = "[]", const std::string& device = "sd") {
	return "{\"formatVersion\":1,\"slug\":\"" + slug + "\",\"device\":\"" + device + "\",\"version\":\"1\",\"installedAt\":1,\"archiveMd5\":\"\",\"dirs\":" + dirs + ",\"files\":" + files +
	       ",\"createdDirs\":" + cd + "}";
}
static std::string rawD(const std::string& path, bool created, bool adopted, const std::string& files = "[]", const std::string& subs = "[]") {
	return "{\"path\":\"" + path + "\",\"created\":" + (created ? "true" : "false") + ",\"adopted\":" + (adopted ? "true" : "false") + ",\"files\":" + files + ",\"createdSubdirs\":" + subs + "}";
}
static std::string jsonEsc(const std::string& s) { // enough for the spellings used here
	std::string o;
	for (char c : s) { if (c == '\\' || c == '"') o += '\\'; o += c; }
	return o;
}
static bool listFailsInstalled(const std::string& dir, std::vector<std::string>& names) {
	if (dir.size() >= 10 && dir.compare(dir.size() - 10, 10, "/installed") == 0) return false;
	return realListForTest(dir, names);
}
static void damagedBase(Dev& d) {
	put(d.sd + "/apps/foo/boot.dol", "dol");
	put(d.sd + "/apps/foo/save.dat", "my save");
	put(d.sd + "/apps/foo/deep/a/user.sav", "deep");
	put(d.sd + "/apps/bar/boot.dol", "bar");
	put(d.sd + "/apps/Other/x", "o");
	put(d.sd + "/config/foo/x.ini", "ini");
	put(d.sd + "/apps/OpenShop/staging/7/root/apps/foo/boot.dol", "staged");
	put(d.sd + "/apps/OpenShop/keep", "keep");
}
// Everything a damaged-state delete of apps/foo may remove: the folder, the app's own record, and nothing else.
static void checkOnlyFooRemoved(const Snap& before, const Snap& after) {
	for (const std::string& r : removedBetween(before, after)) {
		const bool ok = r == "apps/foo" || r.rfind("apps/foo/", 0) == 0 || r.rfind(kInstalled + "foo.json", 0) == 0 || r.rfind(kInstalled + "Foo.json", 0) == 0;
		if (!ok) std::printf("  removed outside apps/foo: %s\n", r.c_str());
		CHECK(ok);
	}
	CHECK(!addedBetween(before, after) && !changed(before, after));
}

static void testDamagedStates() {
	// ---- the record folder cannot be listed: whole folder of the app only (nothing outside apps/, nothing else) ----
	{
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		damagedBase(d);
		const Snap before = snap(d.sd);
		DeleteEnv env = envFor(d, d.sd);
		env.ops.list = &listFailsInstalled;
		// not whole / another folder / no slug: refused, the damage named
		for (DeleteRequest rq : {reqFor("foo", DeleteScope::OnlyInstalled, "foo", false), reqFor("foo", DeleteScope::Everything, "foo", false), reqFor("foo", DeleteScope::OnlyInstalled, "Other", true),
		                         reqFor("", DeleteScope::OnlyInstalled, "foo", true)}) {
			const DeleteOutcome o = runDelete(rq, env);
			CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::RecordsUnreadable && o.damage.listing && snap(d.sd) == before);
		}
		{ // OpenShop's own folder is never an app folder, whatever the slug says
			const DeleteOutcome o = runDelete(reqFor("openshop", DeleteScope::OnlyInstalled, "OpenShop", true), env);
			CHECK(o.state == DeleteOutcome::State::Failed && snap(d.sd) == before);
		}
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo", true), env);
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && !there(d.sd + "/apps/foo"));
		CHECK(there(d.sd + "/config/foo/x.ini") && there(d.sd + "/foo/data/readme.txt") && there(d.sd + "/apps/bar/boot.dol") && there(d.sd + "/apps/Other/x"));
		CHECK(there(d.sd + "/apps/OpenShop/staging/7/root/apps/foo/boot.dol") && there(d.sd + "/apps/OpenShop/keep"));
		checkOnlyFooRemoved(before, snap(d.sd));
		CHECK(!there(d.sd + "/" + kInstalled + "foo.json")); // the app's own record, by name
	}
	// ---- the unlistable folder with a readable record of another app that cannot be read: still refuses a folder another app names... (not readable: allowed) ----
	// ---- an unreadable / corrupt / foreign install journal ----
	struct J { const char* what; std::string text; bool allowed; };
	const std::string jp = kInstalled + ".journal";
	const std::vector<J> journals = {
	    {"garbage", "{ not json", true},
	    {"empty", "", true},
	    {"names another app only", "{\"slug\":\"bar\" garbage", true},
	    {"names the slug", "{\"phase\":\"start\",\"slug\":\"foo\" garbage", false},
	    {"names the slug in other case", "garbage \"FOO\"", false},
	    {"names the folder", "garbage apps/foo/boot.dol", false},
	    {"names the folder, other case and backslashes", "garbage Apps\\\\FOO\\\\x", false},
	};
	for (const J& jc : journals) {
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		damagedBase(d);
		put(d.sd + "/" + jp, jc.text);
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo", true), envFor(d, d.sd));
		if ((o.state == DeleteOutcome::State::Done) != jc.allowed) std::printf("  journal case failed: %s\n", jc.what);
		if (jc.allowed) {
			CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && !there(d.sd + "/apps/foo") && !o.manifestRemoved == false);
			CHECK(there(d.sd + "/config/foo/x.ini") && there(d.sd + "/apps/bar/boot.dol") && there(d.sd + "/apps/Other/x"));
			CHECK(there(d.sd + "/apps/OpenShop/staging/7/root/apps/foo/boot.dol") && get(d.sd + "/" + jp) == jc.text); // never the journal, never staging
			checkOnlyFooRemoved(before, snap(d.sd));
		} else {
			CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::JournalNamesApp && o.damage.journal && snap(d.sd) == before);
		}
		// whatever the journal says, only the whole-folder delete of the app's own folder is ever offered
		Dev e;
		CHECK(installApp(e, e.sd, "foo", kFooFiles));
		damagedBase(e);
		put(e.sd + "/" + jp, jc.text);
		const Snap eb = snap(e.sd);
		for (DeleteRequest rq : {reqFor("foo", DeleteScope::OnlyInstalled, "foo", false), reqFor("foo", DeleteScope::OnlyInstalled, "Other", true), reqFor("foo", DeleteScope::Everything, "foo", false)}) {
			const DeleteOutcome r = runDelete(rq, envFor(e, e.sd));
			CHECK(r.state == DeleteOutcome::State::Failed && r.damage.journal && snap(e.sd) == eb);
		}
	}
	{ // a foreign-device journal (valid, for the USB drive) and a lone backup of a damaged one, and an unreadable one (a folder where the file should be)
		for (int k = 0; k < 4; k++) {
			Dev d;
			CHECK(installApp(d, d.sd, "foo", kFooFiles));
			damagedBase(d);
			if (k == 0) CHECK(writeStartJournal(d.sd, "usb", 5, JournalKind::Install, "bar"));      // names another app: allowed
			if (k == 1) CHECK(writeStartJournal(d.sd, "usb", 5, JournalKind::Install, "foo"));      // names this app: refused
			if (k == 2) put(d.sd + "/" + jp + ".bak", "damaged backup");                            // only a damaged backup
			if (k == 3) mkd(d.sd + "/" + jp);                                                       // cannot be read at all: nothing is known, nothing blocks
			const Snap before = snap(d.sd);
			const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
			if (k == 1) {
				CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::JournalNamesApp && snap(d.sd) == before);
			} else {
				CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/foo") && there(d.sd + "/apps/OpenShop/staging/7/root/apps/foo/boot.dol"));
				CHECK(there(d.sd + "/" + jp) || there(d.sd + "/" + jp + ".bak"));
				checkOnlyFooRemoved(before, snap(d.sd));
			}
		}
	}
	{ // a READABLE journal (an interrupted install the next start recovers) refuses every delete, the whole-folder one too
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		damagedBase(d);
		CHECK(writeStartJournal(d.sd, "sd", 9, JournalKind::Install, "bar"));
		const Snap before = snap(d.sd);
		for (bool whole : {false, true}) {
			const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", whole), envFor(d, d.sd));
			CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::JournalPending && !o.cardMaybeChanged && snap(d.sd) == before);
			CHECK(deleteErrorText(o.error, Device::Sd) == kJournalRestartText);
		}
	}
	// ---- a damaged journal does not widen anything: a readable record of another app that names the folder still refuses ----
	for (int viaJournal = 0; viaJournal < 2; viaJournal++) {
		Dev d;
		damagedBase(d);
		put(d.sd + "/" + kInstalled + "bar.json", rawJ("bar", "[" + rawD("apps/bar", true, false) + "]", "[]", "[]"));
		put(d.sd + "/" + kInstalled + "baz.json", rawJ("baz", "[" + rawD("apps/Foo", false, true) + "]"));
		if (viaJournal) put(d.sd + "/" + jp, "{ junk"); else put(d.sd + "/" + kInstalled + "zzz.json", "{ junk");
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::FolderOwned && snap(d.sd) == before);
	}
	// ---- M2: the app's own unreadable record goes with the folder (by its name, any case), the others stay; not when the folder is still there ----
	for (const char* recName : {"foo", "Foo", "FOO"}) {
		Dev d;
		damagedBase(d);
		put(d.sd + "/" + kInstalled + recName + ".json", "{ junk");
		put(d.sd + "/" + kInstalled + "zzz.json", "{ other junk");
		put(d.sd + "/" + kInstalled + "bar.json", rawJ("bar", "[" + rawD("apps/bar", true, false) + "]"));
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/foo"));
		CHECK(!there(d.sd + "/" + kInstalled + recName + ".json") && there(d.sd + "/" + kInstalled + "zzz.json") && there(d.sd + "/" + kInstalled + "bar.json"));
		for (const std::string& r : removedBetween(before, snap(d.sd))) CHECK(r == "apps/foo" || r.rfind("apps/foo/", 0) == 0 || r == kInstalled + recName + ".json");
	}
	{ // a record of the other device for this slug counts as unreadable, and goes too; its backup and temp with it
		Dev d;
		damagedBase(d);
		put(d.sd + "/" + kInstalled + "foo.json", rawJ("foo", "[" + rawD("apps/foo", true, false) + "]", "[]", "[]", "usb"));
		put(d.sd + "/" + kInstalled + "foo.json.bak", "old");
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/foo") && !there(d.sd + "/" + kInstalled + "foo.json") && !there(d.sd + "/" + kInstalled + "foo.json.bak"));
	}
	{ // the folder is a symlink: nothing is removed and the record stays
		Dev d;
		damagedBase(d);
		std::error_code ec;
		fs::remove_all(d.sd + "/apps/foo", ec);
		fs::create_directory_symlink(d.outside, d.sd + "/apps/foo");
		put(d.sd + "/" + kInstalled + "foo.json", "{ junk");
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && get(d.outside + "/secret.txt") == "do not touch" && there(d.sd + "/" + kInstalled + "foo.json"));
	}
	// ---- the mode is chosen at job time: when everything has become readable the record rules win, and delete LESS ----
	{
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		damagedBase(d);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "foo", true), envFor(d, d.sd)); // no junk, no journal: nothing damaged
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0 && get(d.sd + "/apps/foo/save.dat") == "my save" && !there(d.sd + "/apps/foo/boot.dol") && !there(d.sd + "/config/foo/x.ini"));
	}
	// ---- L1: a whole-folder delete with the app's own readable record: the record's other folders and outside files stay (and the dialog says so) ----
	{
		Dev d;
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		damagedBase(d);
		put(d.sd + "/" + jp, "{ junk");
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1 && !o.manifestRemoved == false && there(d.sd + "/config/foo/x.ini") && there(d.sd + "/foo/data/readme.txt"));
		const Manifest m = rawManifest("foo", "sd");
		Manifest withOutside = m;
		withOutside.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}));
		withOutside.files.push_back({"config/foo/x.ini", false});
		validateManifest(withOutside);
		Ownership unknown; // damaged: ownership is not known
		DeleteFacts f = deleteFacts(withOutside, unknown);
		CHECK(!f.known && f.leavesElsewhere);
		Manifest plain = rawManifest("foo", "sd");
		plain.dirs.push_back(dirOf("apps/FOO", true, false, {"apps/FOO/boot.dol"}));
		validateManifest(plain);
		CHECK(!deleteFacts(plain, unknown).leavesElsewhere);
		Manifest two = plain;
		two.dirs.push_back(dirOf("apps/foo2", true, false, {"apps/foo2/x"}));
		validateManifest(two);
		CHECK(deleteFacts(two, unknown).leavesElsewhere);
	}
	// ---- texts: what is damaged is named; L1 and L2 wording ----
	{
		DeleteDialogInput in;
		in.appName = "Foo";
		in.dirs = {"Foo"}; // the folder as it is on the device
		in.hasManifest = false;
		in.device = Device::Sd;
		in.deviceIdText = "sd";
		const std::string tail = " folder will be deleted, including any saves or settings in it, or files another app keeps there.";
		in.listingFailed = true;
		DeleteConfirmText c = deleteConfirmText(in);
		CHECK(c.lead == "OpenShop couldn't check everything on your SD card.");
		CHECK(c.message == "OpenShop can't tell which files are the app's. The whole sd:/apps/Foo" + tail + "\n\nThe app records folder couldn't be listed.");
		in.listingFailed = false;
		in.tooManyRecords = true;
		CHECK(deleteConfirmText(in).message.find("There are too many app records to read.") != std::string::npos);
		in.tooManyRecords = false;
		in.journalUnreadable = true;
		c = deleteConfirmText(in);
		CHECK(c.message == "OpenShop can't tell which files are the app's. The whole sd:/apps/Foo" + tail + "\n\nAn unfinished install's journal couldn't be read.");
		in.unreadableRecords = {"apps/OpenShop/installed/zzz.json"};
		c = deleteConfirmText(in);
		CHECK(c.message.find("Can't read: apps/OpenShop/installed/zzz.json. An unfinished install's journal couldn't be read.") != std::string::npos);
		in.journalUnreadable = false;
		in.leavesElsewhere = true;
		c = deleteConfirmText(in);
		CHECK(c.lead == "Some of OpenShop's app records couldn't be read.");
		const std::string stay = "\n\nFiles Foo put in other folders stay on your SD card.";
		CHECK(c.message.size() >= stay.size() && c.message.compare(c.message.size() - stay.size(), stay.size(), stay) == 0 && c.message.find("or files another app keeps there") != std::string::npos);
		DeleteDamage dm;
		dm.journal = true;
		CHECK(deleteErrorText(DeleteError::RecordsUnreadable, Device::Sd, dm).find("An unfinished install's journal couldn't be read.") != std::string::npos);
		dm.listing = true;
		CHECK(deleteErrorText(DeleteError::RecordsUnreadable, Device::Sd, dm).find("The app records folder couldn't be listed.") != std::string::npos);
		CHECK(deleteErrorText(DeleteError::JournalNamesApp, Device::Usb).find("USB drive") != std::string::npos);
		CHECK(deleteErrorText(DeleteError::JournalPending, Device::Sd) == kJournalRestartText);
	}
}

// M1: a record is untrusted text. Every spelling of "the folder apps/Foo" (and of a file inside it) in ANOTHER record claims the folder.
static void testClaimSpellings() {
	const char* const folderSpellings[] = {"apps/Foo", "apps/Foo/", "apps\\Foo", "apps\\Foo\\", "./apps/Foo", "apps//Foo", "apps/Foo.", "apps/Foo ", "apps/Foo. .", "sd:/apps/Foo", "SD:/apps/FOO",
	                                       "usb:/apps/foo", "Usb:apps/Foo", "/apps/Foo", "//apps//Foo//", "APPS/FOO/", "apps/./Foo", "apps/Foo/./"};
	const char* const fileSpellings[] = {"apps/Foo/plugin.dol", "apps\\Foo\\plugin.dol", "./apps/foo/x/y", "sd:/apps/Foo/z", "/apps/FOO/a", "apps//Foo/q", "apps/Foo./r", "apps/Foo /s"};
	for (const char* sp : folderSpellings) CHECK(claimKey(sp) == "apps/foo");
	for (const char* sp : fileSpellings) CHECK(claimKey(sp).rfind("apps/foo/", 0) == 0);
	CHECK(claimKey("apps/Foo2") != "apps/foo" && claimKey("apps/Fo") != "apps/foo" && claimKey("apps/foo/bar") == "apps/foo/bar");
	CHECK(claimKey("a/b ./c.") == "a/b/c" && claimKey("") == "" && claimKey("///") == "" && claimKey("sd:") == "");
	// the index: a claim of the folder in any spelling, or of ANY path inside it (valid or not), claims the folder; a sibling with the same prefix does not
	for (int kind = 0; kind < 2; kind++) {
		for (const char* sp : kind == 0 ? std::vector<const char*>(std::begin(folderSpellings), std::end(folderSpellings)) : std::vector<const char*>(std::begin(fileSpellings), std::end(fileSpellings))) {
			Manifest b = rawManifest("bee", "sd");
			if (kind == 0) b.dirs.push_back(dirOf(sp, false, true));
			else {
				b.dirs.push_back(dirOf("apps/Bar", true, false, {sp}));
			}
			const ManifestIndex ix = buildManifestIndex({b});
			const bool claimed = !manifestsClaiming(ix, "apps/foo", "").empty() && !manifestsClaiming(ix, "apps/Foo", "").empty();
			if (!claimed) std::printf("  not claimed: kind %d '%s'\n", kind, sp);
			CHECK(claimed);
			CHECK(manifestsClaiming(ix, "apps/Foo2", "").empty() && manifestsClaiming(ix, "apps/Fo", "").empty());
			CHECK(manifestsClaiming(ix, "apps/foo", "BEE").empty()); // the except-slug still skips it
			Ownership own;
			own.known = true;
			own.others = &ix;
			CHECK(planDeleteNoManifest("Foo", "foo", own, allDirs()).refused);
			Manifest me = rawManifest("foo", "sd");
			me.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}));
			validateManifest(me);
			CHECK(everythingEligible(me, own).empty());
		}
	}
	// on a device: in the damaged state (an unreadable record), in the no-record state and in the record state, the folder stays
	for (const char* sp : {"apps/Foo/", "apps\\\\Foo", "./apps/Foo", "apps//Foo", "apps/Foo.", "apps/Foo ", "sd:/apps/Foo", "/apps/Foo"}) {
		for (int mode = 0; mode < 3; mode++) {
			Dev d;
			put(d.sd + "/apps/Foo/a", "a");
			put(d.sd + "/apps/Foo/plugin.dol", "p");
			if (mode != 1) put(d.sd + "/" + kInstalled + "zzz.json", "{ junk");
			put(d.sd + "/" + kInstalled + "bar.json", rawJ("bar", "[" + rawD(jsonEsc(sp), false, true) + "]"));
			if (mode == 2) put(d.sd + "/" + kInstalled + "foo.json", rawJ("foo", "[" + rawD("apps/Foo", true, false, "[\"apps/Foo/a\"]") + "]"));
			const Snap before = snap(d.sd);
			const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "Foo", true), envFor(d, d.sd));
			if (mode != 2) CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::FolderOwned && snap(d.sd) == before);
			else CHECK(there(d.sd + "/apps/Foo/plugin.dol")); // (mode 2 is damaged too: the junk record) -- either way the folder is not removed
		}
	}
	for (const char* sp : {"apps/Foo/plugin.dol", "apps\\\\Foo\\\\plugin.dol", "./apps/foo/x/y", "sd:/apps/Foo/z"}) { // a listed file INSIDE the folder (files[] of another record)
		Dev d;
		put(d.sd + "/apps/Foo/a", "a");
		put(d.sd + "/" + kInstalled + "zzz.json", "{ junk");
		put(d.sd + "/" + kInstalled + "bar.json", rawJ("bar", "[" + rawD("apps/Bar", true, false) + "]", "[{\"path\":\"" + jsonEsc(sp) + "\",\"preexisting\":false}]"));
		const Snap before = snap(d.sd);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::OnlyInstalled, "Foo", true), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::FolderOwned && snap(d.sd) == before);
	}
}

// M3: "Everything" is limited to the folders the dialog offered it for; a folder an Update added since is treated as "only what OpenShop installed".
static void testEverythingShownDirs() {
	auto build = [](Dev& d) {
		CHECK(installApp(d, d.sd, "foo", kFooFiles));
		// What an Update finishing between the dialog and the job does: a second, created folder with a file the install wrote.
		Manifest m = loadM(d, d.sd, "foo");
		m.dirs.push_back(dirOf("apps/foo-extra", true, false, {"apps/foo-extra/extra.dol"}));
		put(d.sd + "/apps/foo-extra/extra.dol", "x");
		put(d.sd + "/apps/foo-extra/user.sav", "the user's");
		put(d.sd + "/apps/foo/save.dat", "save");
		CHECK(saveRaw(d.sd, m));
	};
	{ // offered: foo only
		Dev d;
		build(d);
		const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo"), envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 1);
		CHECK(!there(d.sd + "/apps/foo"));                                            // the offered one goes whole
		CHECK(!there(d.sd + "/apps/foo-extra/extra.dol") && get(d.sd + "/apps/foo-extra/user.sav") == "the user's"); // the new one only loses what was installed
	}
	{ // offered: both
		Dev d;
		build(d);
		DeleteRequest rq = reqFor("foo", DeleteScope::Everything, "foo");
		rq.everythingDirs = {"foo", "foo-extra"};
		const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 2 && !there(d.sd + "/apps/foo") && !there(d.sd + "/apps/foo-extra"));
	}
	{ // offered: nothing (the spec says Everything but names no folder): only what was installed, everywhere
		Dev d;
		build(d);
		DeleteRequest rq = reqFor("foo", DeleteScope::Everything, "foo");
		rq.everythingDirs.clear();
		const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0 && get(d.sd + "/apps/foo/save.dat") == "save" && there(d.sd + "/apps/foo-extra/user.sav"));
	}
	{ // a name that merely looks similar is not "offered" (exact name, ignoring case)
		Dev d;
		build(d);
		DeleteRequest rq = reqFor("foo", DeleteScope::Everything, "foo");
		rq.everythingDirs = {"foo-extra2", "fo"};
		const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
		CHECK(o.state == DeleteOutcome::State::Done && o.trees == 0 && there(d.sd + "/apps/foo/save.dat"));
	}
	// The planner alone: the same rule, and the spec's own scope never grows.
	{
		Manifest m = rawManifest("foo", "sd");
		m.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}));
		m.dirs.push_back(dirOf("apps/foo-extra", true, false, {"apps/foo-extra/a"}));
		validateManifest(m);
		ManifestIndex none;
		const Ownership own{true, &none, ""};
		const std::vector<std::string> shown = {"foo"};
		const DeletePlan p = planDelete(m, own, allDirs(), DeleteScope::Everything, &shown);
		CHECK(hasOp(p, DeleteOpKind::Tree, "apps/foo") && !hasOp(p, DeleteOpKind::Tree, "apps/foo-extra") && hasOp(p, DeleteOpKind::File, "apps/foo-extra/a"));
		CHECK(p.downgraded.size() == 1 && p.downgraded[0] == "apps/foo-extra");
		const DeletePlan q = planDelete(m, own, allDirs(), DeleteScope::OnlyInstalled, &shown);
		CHECK(q.treeDirs.empty());
	}
}

// L2: a stop (the app is closing) ends the delete Failed with the record kept; running Delete again finishes it.
static void testStopAndResume() {
	for (DeleteScope sc : {DeleteScope::OnlyInstalled, DeleteScope::Everything}) {
		// Stopped before anything happens.
		{
			Dev d;
			CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub"}));
			const Snap before = snap(d.sd);
			DeleteEnv e = envFor(d, d.sd);
			e.stop = [] { return true; };
			const DeleteOutcome o = runDelete(reqFor("foo", sc, "foo"), e);
			CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::Stopped && o.stopped && !o.cardMaybeChanged && snap(d.sd) == before);
			CHECK(deleteErrorText(DeleteError::Stopped).find("stopped") != std::string::npos);
		}
		// Stopped after k polls: partly deleted, the record is still there, and a second run finishes exactly what an uninterrupted run does.
		Snap finalSnap;
		{
			Dev d;
			CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub"}));
			put(d.sd + "/apps/foo/big/a/b/c/d.dat", "d");
			for (int i = 0; i < 20; i++) put(d.sd + "/apps/foo/big/f" + std::to_string(i), "x");
			CHECK(runDelete(reqFor("foo", sc, "foo"), envFor(d, d.sd)).state == DeleteOutcome::State::Done);
			finalSnap = snap(d.sd);
		}
		for (int k : {1, 2, 3, 5, 8, 13, 21, 30}) {
			Dev d;
			CHECK(installApp(d, d.sd, "foo", kFooFiles, {"apps/foo/emptysub"}));
			put(d.sd + "/apps/foo/big/a/b/c/d.dat", "d");
			for (int i = 0; i < 20; i++) put(d.sd + "/apps/foo/big/f" + std::to_string(i), "x");
			const Snap before = snap(d.sd);
			int polls = 0;
			DeleteEnv e = envFor(d, d.sd);
			e.stop = [&polls, k] { return ++polls > k; };
			const DeleteOutcome o = runDelete(reqFor("foo", sc, "foo"), e);
			const Snap mid = snap(d.sd);
			CHECK(!addedBetween(before, mid) && !changed(before, mid));
			if (o.state == DeleteOutcome::State::Failed) {
				CHECK(o.stopped && o.error == DeleteError::Stopped);
				CHECK(there(d.sd + "/apps/OpenShop/installed/foo.json"));        // the record stays: the app still shows up and Delete can be run again
				CHECK(runDelete(reqFor("foo", sc, "foo"), envFor(d, d.sd)).state == DeleteOutcome::State::Done);
			}
			CHECK(snap(d.sd) == finalSnap);
		}
	}
}

// L3: "Everything" for a folder NOT named like the app needs one of its listed files to still be there.
static void testEverythingNeedsAListedFile() {
	Manifest m = rawManifest("foo", "sd");
	m.dirs.push_back(dirOf("apps/foo", true, false, {"apps/foo/boot.dol"}));
	m.dirs.push_back(dirOf("apps/foo-data", true, false, {"apps/foo-data/a.dat", "apps/foo-data/b.dat"}));
	validateManifest(m);
	ManifestIndex none;
	const Ownership own{true, &none, ""};
	const std::set<std::string> there1 = {"apps/foo-data/b.dat"};
	FsView some = [&](const std::string& p) { return there1.count(p) ? PathKind::File : PathKind::Absent; };
	FsView nothing = [](const std::string&) { return PathKind::Absent; };
	FsView oneIsAFolder = [](const std::string& p) { return p == "apps/foo-data/a.dat" ? PathKind::Dir : PathKind::Absent; };
	CHECK(everythingEligible(m, own, some) == std::vector<std::string>({"apps/foo", "apps/foo-data"}));
	CHECK(everythingEligible(m, own, nothing) == std::vector<std::string>({"apps/foo"}));      // the app's own name needs no file
	CHECK(everythingEligible(m, own, oneIsAFolder) == std::vector<std::string>({"apps/foo"})); // a folder is not a file
	CHECK(everythingEligible(m, own).size() == 2);                                              // no card to ask: as before
	const DeleteFacts f = deleteFacts(m, own, nothing);
	CHECK(f.known && f.everythingDirs == std::vector<std::string>({"foo"}) && f.dirs.size() == 2);
	CHECK(deleteFacts(m, own, some).everythingDirs.size() == 2);
	FsView dirsOnly = [](const std::string& p) { return p.find('/', 5) == std::string::npos ? PathKind::Dir : PathKind::Absent; }; // the folders are there, no listed file is
	const DeletePlan p = planDelete(m, own, dirsOnly, DeleteScope::Everything);
	CHECK(hasOp(p, DeleteOpKind::Tree, "apps/foo") && !hasOp(p, DeleteOpKind::Tree, "apps/foo-data") && p.downgraded.size() == 1);
	// On a card: the extra folder's listed files are gone, the user's files in it stay.
	Dev d;
	CHECK(installApp(d, d.sd, "foo", kFooFiles));
	Manifest rec = loadM(d, d.sd, "foo");
	rec.dirs.push_back(dirOf("apps/foo-data", true, false, {"apps/foo-data/a.dat"}));
	CHECK(saveRaw(d.sd, rec));
	put(d.sd + "/apps/foo-data/user.sav", "mine");  // a.dat itself is gone
	DeleteRequest rq = reqFor("foo", DeleteScope::Everything, "foo");
	rq.everythingDirs = {"foo", "foo-data"};
	const DeleteOutcome o = runDelete(rq, envFor(d, d.sd));
	CHECK(o.state == DeleteOutcome::State::Done && !there(d.sd + "/apps/foo") && get(d.sd + "/apps/foo-data/user.sav") == "mine");
}

// ---- 5. the real catalog's folders ------------------------------------------------------------------------------------------
static std::vector<std::string> fixtureHints(const char* slug) {
	std::vector<std::string> out;
	json_error_t err;
	json_t* root = json_load_file("tests/fixtures/contents.json", 0, &err);
	if (!root) return out;
	size_t i;
	json_t* a;
	json_array_foreach(root, i, a) {
		const char* s = json_string_value(json_object_get(a, "slug"));
		if (!s || std::strcmp(s, slug) != 0) continue;
		size_t j;
		json_t* h;
		json_array_foreach(json_object_get(a, "subdirectories"), j, h)
			if (json_is_string(h)) out.push_back(json_string_value(h));
	}
	json_decref(root);
	return out;
}

static void testRealFixture() {
	const std::vector<std::string> slugs = {"snes9xgx", "Snes9xRX", "WiiSXRX", "wiiflow", "not64"};
	for (DeleteScope scope : {DeleteScope::OnlyInstalled, DeleteScope::Everything}) {
		Dev d;
		std::map<std::string, std::vector<std::string>> hints;
		std::vector<std::string> planted;
		// Install a synthetic archive for each app: its boot.dol in the app folder(s), one file in every listed outside folder (so the folders are
		// created by the install), the app-folder hints taken from the real catalog.
		for (const std::string& slug : slugs) {
			hints[slug] = fixtureHints(slug.c_str());
			CHECK(!hints[slug].empty());
			std::vector<std::pair<std::string, std::string>> files;
			std::vector<std::string> empties;
			for (const std::string& h0 : filterSubdirHint(hints[slug])) {
				const std::string h = h0.substr(1);
				if (h.rfind("apps/", 0) == 0) {
					if (h.find('/', 5) == std::string::npos) files.push_back({h + "/boot.dol", "dol " + slug});
				} else {
					empties.push_back(h);
				}
			}
			if (!installApp(d, d.sd, slug, files, empties)) std::printf("  fixture install of %s failed\n", slug.c_str());
		}
		// Plant user files in the places the plan names, and one app-saved file in each app folder.
		for (const std::string p : {"Snes9xRX/saves/user1.srm", "WiiSXRX/isos/game.iso", "MCBACKUP/card.mcd", "wiiflow/plugins/user.plugin"}) {
			put(d.sd + "/" + p, "user:" + p);
			planted.push_back(p);
		}
		for (const std::string& slug : slugs) {
			const std::string p = "apps/" + slug + "/save.dat";
			if (there(d.sd + "/apps/" + slug)) { put(d.sd + "/" + p, "saved:" + slug); planted.push_back(p); }
		}
		put(d.sd + "/Games/game.wbfs", "user game");
		planted.push_back("Games/game.wbfs");
		put(d.sd + "/private/wii/title.bin", "sys");
		planted.push_back("private/wii/title.bin");
		const Snap before = snap(d.sd);
		const Snap outsideBefore = snap(d.outside);
		for (const std::string& slug : slugs) {
			const std::string dirName = slug; // hints list /apps/<slug> in the catalog's spelling
			const DeleteOutcome o = runDelete(reqFor(slug, scope, dirName), envFor(d, d.sd));
			if (o.state != DeleteOutcome::State::Done) std::printf("  fixture delete of %s failed (error %d)\n", slug.c_str(), (int)o.error);
			CHECK(o.state == DeleteOutcome::State::Done);
		}
		const Snap after = snap(d.sd);
		CHECK(snap(d.outside) == outsideBefore);
		for (const std::string& p : planted) {
			const bool insideApp = p.rfind("apps/", 0) == 0;
			if (scope == DeleteScope::OnlyInstalled || !insideApp) {
				if (!after.count(p)) std::printf("  [scope %d] planted file lost: %s\n", (int)scope, p.c_str());
				CHECK(after.count(p));
			} else {
				CHECK(!after.count(p)); // Everything: the app's own folder goes with its saved file
			}
		}
		// Folders OpenShop did not create survive: root-level ones the planted files live in are not removed while they hold anything.
		CHECK(after.count("Games") && after.count("private") && after.count("apps") && after.count("apps/OpenShop"));
		CHECK(after.count("Snes9xRX") && after.count("WiiSXRX") && after.count("MCBACKUP") && after.count("wiiflow"));
		for (const std::string& r : removedBetween(before, after)) {
			bool ok = r.rfind("apps/OpenShop/installed/", 0) == 0;
			for (const std::string& slug : slugs) {
				if (r == "apps/" + slug || r.rfind("apps/" + slug + "/", 0) == 0) ok = ok || scope == DeleteScope::Everything || true; // checked file by file above
				for (const std::string& h : hints[slug]) { // every other removal lies on a folder the real hint lists
					std::string hh = h.substr(1);
					if (r == hh || r.rfind(hh + "/", 0) == 0) ok = true;
				}
			}
			if (!ok) std::printf("  [scope %d] removed a path no hint or record names: %s\n", (int)scope, r.c_str());
			CHECK(ok);
		}
		// No-manifest deletes touch only apps/<dir>: a hand-installed copy of another app goes, nothing else does.
		put(d.sd + "/apps/handapp/boot.dol", "h");
		const Snap before2 = snap(d.sd);
		const DeleteOutcome oh = runDelete(reqFor("handapp", scope, "handapp", true), envFor(d, d.sd));
		CHECK(oh.state == DeleteOutcome::State::Done);
		for (const std::string& r : removedBetween(before2, snap(d.sd))) CHECK(r == "apps/handapp" || r == "apps/handapp/boot.dol");
	}
}

// ---- 6. texts ---------------------------------------------------------------------------------------------------------------
static void testTexts() {
	DeleteDialogInput in;
	in.appName = "WiiMC";
	in.deviceIdText = "sd";
	in.device = Device::Sd;
	in.dirs = {"wiimc"};
	in.everythingDirs = {"wiimc"};
	in.outsideFiles = 0;
	in.sizeText = "34.0 MB";
	DeleteConfirmText c = deleteConfirmText(in);
	CHECK(c.title == "Delete WiiMC?" && c.confirmLabel == "Delete" && c.lead.empty());
	CHECK(c.message == "This deletes WiiMC from sd:/apps/wiimc (34.0 MB). You can download it again later.");
	DeleteScopeText s = deleteScopeText(in);
	CHECK(s.title == "How much should be deleted?");
	CHECK(s.message == "WiiMC may have saved files in sd:/apps/wiimc, such as saves or settings. \"Only what OpenShop installed\" keeps them. "
	                   "\"Everything in the app's folder\" deletes them too, and they can't be recovered.");
	CHECK(s.onlyLabel == "Only what OpenShop installed" && s.everythingLabel == "Everything in the app's folder" && s.cancelLabel == "Cancel");
	// Outside files: the extra line, with the right plural. No Everything: the saved-files line instead of dialog 2.
	in.outsideFiles = 1;
	CHECK(deleteConfirmText(in).message.find("It also removes 1 file OpenShop installed in other folders.") != std::string::npos);
	in.outsideFiles = 7;
	CHECK(deleteConfirmText(in).message.find("It also removes 7 files OpenShop installed in other folders.") != std::string::npos);
	CHECK(deleteConfirmText(in).message.find("Files the app saved in its folder are kept.") == std::string::npos); // dialog 2 will follow
	in.everythingDirs.clear();
	CHECK(deleteConfirmText(in).message.find("Files the app saved in its folder are kept.") != std::string::npos);
	// Several folders: named once, "and N more folders".
	in.dirs = {"wii64", "wii64_wiivc", "wii64 Rice", "wii64 Rice_wiivc"};
	in.everythingDirs = {"wii64", "wii64 Rice"};
	CHECK(deleteConfirmText(in).message.find("sd:/apps/wii64 and 3 more folders") != std::string::npos);
	CHECK(deleteScopeText(in).message.find("in sd:/apps/wii64 and 1 more folder, such as") != std::string::npos);
	in.dirs = {"wii64", "x"};
	CHECK(deleteConfirmText(in).message.find("sd:/apps/wii64 and 1 more folder.") != std::string::npos || deleteConfirmText(in).message.find("sd:/apps/wii64 and 1 more folder ") != std::string::npos);
	// USB prefix.
	in.deviceIdText = "usb";
	in.dirs = {"wiimc"};
	CHECK(deleteConfirmText(in).message.find("usb:/apps/wiimc") != std::string::npos);
	// The no-record warning exists ONLY on the no-record path, with the user's exact words.
	in.hasManifest = true;
	CHECK(deleteConfirmText(in).lead.empty() && deleteConfirmText(in).message.find("didn't install this app") == std::string::npos);
	in.hasManifest = false;
	in.deviceIdText = "sd";
	const DeleteConfirmText w = deleteConfirmText(in);
	CHECK(w.lead == "WiiMC wasn't installed with OpenShop.");
	CHECK(w.message == "OpenShop didn't install this app, so it can't tell which files are the app's. The whole sd:/apps/wiimc folder will be deleted, including any saves or settings in it.");
	CHECK(w.title == "Delete WiiMC?" && w.confirmLabel == "Delete");
	// A long name never makes the title unbounded; control bytes never reach a dialog.
	in.appName = std::string(80, 'W') + "\x01\x1b[31m";
	CHECK(deleteConfirmText(in).title.size() < 40 && deleteConfirmText(in).title.find('\x01') == std::string::npos && deleteConfirmText(in).title.find('\x1b') == std::string::npos);
	// Wording rules: nothing is called safe, secure, verified or a tamper check.
	for (DeleteError e : {DeleteError::RecordsUnreadable, DeleteError::NoRecord, DeleteError::FolderOwned, DeleteError::RecordChanged, DeleteError::Incomplete,
	                      DeleteError::Unavailable, DeleteError::Busy, DeleteError::NotReady, DeleteError::NotInstalled}) {
		const std::string t = deleteErrorText(e, Device::Sd);
		CHECK(!t.empty());
		for (const char* bad : {"secure", "verified", "tamper", "safe", "Uninstall", "uninstall"}) CHECK(t.find(bad) == std::string::npos);
	}
	for (const char* bad : {"Uninstall", "uninstall"}) CHECK(deleteConfirmText(in).title.find(bad) == std::string::npos && s.title.find(bad) == std::string::npos);
	CHECK(deleteErrorText(DeleteError::RecordsUnreadable, Device::Usb).find("USB drive") != std::string::npos);
}

// ---- 7. round 3 (2026-12-03) ------------------------------------------------------------------------------------------------

// L1: the journal text names the folder or the slug only at a name boundary.
static void testJournalBoundary() {
	struct C { const char* text; bool names; };
	const C cases[] = {{"x apps/foo.old y", false}, {"x apps/foo2 y", false}, {"apps/foo-bar", false}, {"apps/foo_x", false}, {"{\"slug\":\"foo2\"}", false}, {"{\"slug\":\"foo.old\"}", false},
	                   {"apps/foo/", true}, {"apps/foo\"", true}, {"apps/foo\\\\", true}, {"apps\\\\/foo\\\\/x", true}, {"apps/FOO", true}, {"APPS/Foo ", true}, {"apps/foo2 apps/foo/", true},
	                   {"{\"slug\":\"foo\"}", true}, {"{\"slug\":\"FOO\"}", true}, {"\\\"foo\\\"", true}, {"apps/fo", false}};
	int i = 0;
	for (const C& c : cases) {
		Dev d;
		put(d.sd + "/" + kInstalled + ".journal", c.text);
		const bool got = journalTextNames(d.sd, "foo", "foo", {});
		if (got != c.names) std::printf("  journal text case %d: '%s' gave %d\n", i, c.text, (int)got);
		CHECK(got == c.names);
		i++;
	}
	{ // the same through Delete: a journal that only names foo.old / foo2 does not stop a delete of foo; "apps/foo/" does
		for (int k = 0; k < 2; k++) {
			Dev d;
			CHECK(installApp(d, d.sd, "foo", kFooFiles));
			damagedBase(d);
			put(d.sd + "/" + kInstalled + ".journal", k == 0 ? "{ junk apps/foo.old apps/foo2" : "{ junk apps/foo/");
			const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo", true), envFor(d, d.sd));
			CHECK((o.state == DeleteOutcome::State::Done) == (k == 0));
			CHECK(there(d.sd + "/" + kInstalled + ".journal"));
		}
	}
}

// L4: FAT short aliases.
static void testAliasClaims() {
	const char* const aliases[] = {"apps/FOO~1", "apps/FOOLON~1", "apps/FOOLON~12.TXT", "apps/foo~1", "apps\\FOOLON~1\\x", "sd:/apps/FOOLON~3/plugin.dol", "apps/F~1", "APPS/FOOLON~1."};
	for (const char* a : aliases) {
		Manifest b = rawManifest("bee", "sd");
		b.dirs.push_back(dirOf(a, false, true));
		const ManifestIndex ix = buildManifestIndex({b});
		const std::string al = a;
		const bool longName = al.find("FOOLON") != std::string::npos || al.find("FOO~") != std::string::npos || al.find("foo~") != std::string::npos || al.find("F~") != std::string::npos;
		CHECK(longName);
		CHECK(!manifestsClaiming(ix, "apps/FooLongName", "").empty() || al.find("FOO~") != std::string::npos || al.find("F~") != std::string::npos);
		CHECK(!manifestsClaiming(ix, "apps/foo", "").empty() || al.find("FOOLON") != std::string::npos); // a "foo" folder: FOO~1 claims it, FOOLON~1 cannot
		CHECK(manifestsClaiming(ix, "apps/bar", "").empty() && manifestsClaiming(ix, "apps/OpenShop", "").empty());
		CHECK(manifestsClaiming(ix, "apps/FooLongName", "BEE").empty());
	}
	{ // not an alias shape: no claim on other folders
		for (const char* a : {"apps/foolon~", "apps/foolong~1", "apps/foo~x", "apps/~1", "apps/foo~1.long", "apps/foo~1.a.b", "apps/a.b~1"}) {
			Manifest b = rawManifest("bee", "sd");
			b.dirs.push_back(dirOf(a, false, true));
			const ManifestIndex ix = buildManifestIndex({b});
			CHECK(manifestsClaiming(ix, "apps/foolonger", "").empty());
		}
		Manifest b = rawManifest("bee", "sd");
		b.dirs.push_back(dirOf("apps/FOOLON~1", false, true));
		const ManifestIndex ix = buildManifestIndex({b});
		CHECK(manifestsClaiming(ix, "apps/fool", "").empty() && manifestsClaiming(ix, "apps/fo", "").empty() && manifestsClaiming(ix, "apps/bar/foolon", "").empty());
		CHECK(!manifestsClaiming(ix, "apps/foolon", "").empty() && !manifestsClaiming(ix, "apps/Foolonger/x", "").empty() && !manifestsReferencing(ix, "apps/foolonger/x", "").empty());
		CHECK(dirOwners(ix, "apps/foolonger", "").size() == 1 && dirOwners(ix, "apps/foolonger", "bee").empty());
	}
	{ // an outside top-level alias claims the paths below names it could stand for
		Manifest b = rawManifest("bee", "sd");
		b.dirs.push_back(dirOf("apps/Bar", true, false, {"CONFIG~1/x.ini"}));
		const ManifestIndex ix = buildManifestIndex({b});
		CHECK(!manifestsReferencing(ix, "config/x.ini", "").empty() && manifestsReferencing(ix, "private/x.ini", "").empty());
	}
	{ // the planner: a no-record delete and the Everything eligibility refuse; Installer-style ownsDir asks the same index
		Manifest b = rawManifest("bee", "sd");
		b.dirs.push_back(dirOf("apps/FOOLON~1", false, true));
		const ManifestIndex ix = buildManifestIndex({b});
		Ownership own;
		own.known = true;
		own.others = &ix;
		CHECK(planDeleteNoManifest("Foolong", "foolong", own, allDirs()).refused);
		CHECK(!planDeleteNoManifest("Other", "other", own, allDirs()).refused);
		Manifest me = rawManifest("foolong", "sd");
		me.dirs.push_back(dirOf("apps/foolong", true, false, {"apps/foolong/boot.dol"}));
		validateManifest(me);
		CHECK(everythingEligible(me, own).empty());
		CHECK(!manifestsClaiming(ix, "apps/foolong", "foolong").empty() && manifestsClaiming(ix, "apps/foolong", "bee").empty());
	}
	// on a device: damaged (an unreadable record), no-record and record states all keep the folder
	for (const char* a : {"apps/FOO~1", "apps/FOO~12.TXT", "apps\\\\FOO~1\\\\x", "sd:/apps/FOO~1"}) {
		for (int mode = 0; mode < 3; mode++) {
			Dev d;
			put(d.sd + "/apps/foo/a", "a");
			put(d.sd + "/apps/foo/plugin.dol", "p");
			if (mode != 1) put(d.sd + "/" + kInstalled + "zzz.json", "{ junk");
			put(d.sd + "/" + kInstalled + "bar.json", rawJ("bar", "[" + rawD(jsonEsc(a), false, true) + "]"));
			if (mode == 2) put(d.sd + "/" + kInstalled + "foo.json", rawJ("foo", "[" + rawD("apps/foo", true, false, "[\"apps/foo/a\"]") + "]"));
			const Snap before = snap(d.sd);
			const DeleteOutcome o = runDelete(reqFor("foo", DeleteScope::Everything, "foo", true), envFor(d, d.sd));
			if (mode == 2) CHECK(there(d.sd + "/apps/foo/plugin.dol")); // (junk record too: damaged) the folder is not removed either way
			else CHECK(o.state == DeleteOutcome::State::Failed && o.error == DeleteError::FolderOwned && snap(d.sd) == before);
		}
	}
}

// L3: randomised damaged-state property, checked by an independent oracle. Each run: one app folder (foo / Foo) with a user file, other apps, outside files; two other
// records that randomly claim the folder in any malformed spelling (incl. a file inside it and FAT aliases) or something else, then ONE damage mode. After runDelete, whatever
// vanished must be inside apps/<slug> or the app's own record file (.json / .bak / .tmp) and nothing else; and with a readable other record claiming the folder, or a journal
// that names it, nothing at all may vanish. 1500 iterations (about a second plain, a few seconds under SAN: each is a handful of small files).
static void testDamagedProperty() {
	static const char* const sp[] = {"apps/%s", "apps/%s/", "apps\\\\%s", "./apps/%s", "apps//%s", "apps/%s.", "apps/%s ", "sd:/apps/%s", "/apps/%s", "APPS/%s", "USB:/apps/%s",
	                                 "apps/%s/plugin.dol", "apps\\\\%s\\\\x", "apps/%s/sub/y", "apps/%s~1", "apps/%s~12.TXT", "apps/%.2s~1"};
	const int kN = sizeof(sp) / sizeof(sp[0]);
	int runs = 0, claimedRuns = 0, deletedRuns = 0, journalRefused = 0;
	for (int it = 0; it < 1500; it++) {
		Dev d;
		const std::string slug = pick({"foo", "foo", "Foo"});
		put(d.sd + "/apps/" + slug + "/boot.dol");
		put(d.sd + "/apps/" + slug + "/s/user.sav");
		put(d.sd + "/apps/bar/boot.dol");
		put(d.sd + "/apps/baz/boot.dol");
		put(d.sd + "/apps/OpenShop/keep");
		put(d.sd + "/config/foo/a");
		put(d.sd + "/private/x");
		put(d.sd + "/boot.dol");
		put(d.sd + "/apps/OpenShop/staging/3/root/x");
		bool claimed = false;
		for (const char* r : {"bar", "baz"}) {
			const uint32_t k = rnd() % 5;
			if (k == 4) continue;
			std::string path = std::string("apps/") + r, filesJ = "[]";
			char b[96];
			if (k == 0) { std::snprintf(b, sizeof b, sp[rnd() % kN], pick({"foo", "FOO", "Foo"}).c_str()); path = b; }
			if (k == 1) { std::snprintf(b, sizeof b, sp[rnd() % kN], std::string(r) == "bar" ? "baz" : "bar"); path = b; }
			if (k == 2) { std::snprintf(b, sizeof b, sp[11 + rnd() % 3], "foo"); filesJ = std::string("[{\"path\":\"") + jsonEsc(b) + "\",\"preexisting\":false}]"; }
			const std::string dirPath = jsonEsc(path);
			put(d.sd + "/" + kInstalled + r + ".json", rawJ(r, "[" + rawD(dirPath, rnd() & 1, rnd() & 1) + "]", filesJ));
			// the oracle's own claim reading, from the raw strings
			std::vector<std::string> raws = {path};
			if (k == 2) raws.push_back(b);
			for (const std::string& raw : raws) {
				const std::string key = okey(raw);
				if (key.rfind("apps/", 0) != 0) continue;
				const std::string seg = key.substr(5, key.find('/', 5) == std::string::npos ? std::string::npos : key.find('/', 5) - 5);
				std::string base;
				if (lowerAscii(seg) == lowerAscii(slug) || (oAliasBase(seg, base) && lowerAscii(slug).rfind(base, 0) == 0)) claimed = true;
			}
		}
		const uint32_t mode = rnd() % 5;
		DeleteEnv e = envFor(d, d.sd);
		bool journalNames = false;
		if (mode == 0) put(d.sd + "/" + kInstalled + "zzz.json", "{junk");
		if (mode == 1) { e.ops.list = &listFailsInstalled; claimed = false; } // the others cannot be seen at all: not a visible claim
		if (mode == 2) { journalNames = rnd() & 1; put(d.sd + "/" + kInstalled + ".journal", journalNames ? "{junk apps/" + slug + "/" : "{junk"); }
		if (mode == 3) put(d.sd + "/" + kInstalled + pick({"foo", "FOO", "Foo", "fOo"}) + ".json", "{junk");
		if (mode == 4) {
			put(d.sd + "/" + kInstalled + lowerAscii(slug) + ".json", rawJ(lowerAscii(slug), "[" + rawD("apps/" + slug, true, false) + "]", "[{\"path\":\"config/foo/a\",\"preexisting\":false}]"));
			put(d.sd + "/" + kInstalled + "zzz.json", "{junk");
		}
		const Snap before = snap(d.sd), outsideBefore = snap(d.outside);
		const DeleteOutcome o = runDelete(reqFor(slug, DeleteScope::Everything, slug, true), e);
		const Snap after = snap(d.sd);
		runs++;
		CHECK(snap(d.outside) == outsideBefore);
		for (const std::string& r : removedBetween(before, after)) {
			const std::string lr = lowerAscii(r), ls = lowerAscii(slug), rec = lowerAscii(kInstalled) + ls;
			const bool ok = lr == "apps/" + ls || lr.rfind("apps/" + ls + "/", 0) == 0 || lr == rec + ".json" || lr == rec + ".json.bak" || lr == rec + ".json.tmp";
			if (!ok) std::printf("  property it %d mode %d slug %s removed %s\n", it, (int)mode, slug.c_str(), r.c_str());
			CHECK(ok);
			if ((claimed && mode != 1) || journalNames) { std::printf("  property it %d mode %d: removed %s although the folder is claimed / named\n", it, (int)mode, r.c_str()); CHECK(false); }
		}
		CHECK(!addedBetween(before, after) && !changed(before, after));
		if (claimed && mode != 1) { CHECK(there(d.sd + "/apps/" + slug + "/boot.dol")); claimedRuns++; }
		if (journalNames) { CHECK(there(d.sd + "/apps/" + slug + "/boot.dol")); journalRefused++; }
		if (o.state == DeleteOutcome::State::Done) deletedRuns++;
		for (const char* keep : {"apps/bar/boot.dol", "apps/baz/boot.dol", "apps/OpenShop/keep", "private/x", "boot.dol", "config/foo/a"}) CHECK(after.count(keep));
		CHECK(there(d.sd + "/apps/OpenShop/staging/3/root/x"));
		CHECK(!before.count(kInstalled + ".journal") || after.count(kInstalled + ".journal"));
	}
	std::printf("  damaged-state property: %d runs, %d with a claimed folder, %d with a naming journal, %d deleted\n", runs, claimedRuns, journalRefused, deletedRuns);
	CHECK(claimedRuns > 100 && deletedRuns > 100 && journalRefused > 20);
}

int main() {
	testPlannerBasics();
	testPlannerEligibility();
	testReplacePlanner();
	testPlannerShared();
	testPlannerHostile();
	testInstalledOnly();
	testInstalledOnlyEmpties();
	testEverything();
	testEverythingDowngrades();
	testSharedAndPreexisting();
	testKeptOldEntries();
	testHostileOnDevice();
	testSymlinks();
	testRecordsAndDevices();
	testNoRecordRules();
	testPowerCuts();
	testProperty();
	testClaimKey();
	testClaimsUnicode();
	testUnreadableWholeFolder();
	testDamagedStates();
	testClaimSpellings();
	testJournalBoundary();
	testAliasClaims();
	testDamagedProperty();
	testEverythingShownDirs();
	testStopAndResume();
	testEverythingNeedsAListedFile();
	testRealFixture();
	testTexts();
	return checkReport("delete_test");
}
