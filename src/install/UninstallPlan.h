// SPDX-License-Identifier: GPL-3.0-or-later
// The Delete planner (M3 Increment 12): PURE. From one app's manifest, what the OTHER manifests on the device say, a read-only view of
// the device and the chosen scope, it says exactly which paths the Delete executor (Uninstall.h) may remove, in which order and how, and
// which it must keep (and why). No SDL, no disk access of its own.
//
// THE MODEL (manifest-only; user decisions 2026-11-25 and 2026-11-26). Delete is driven ONLY by the manifest on the app's device, never
// by the catalog's `subdirectories`. Every path is root-relative ("apps/Foo/boot.dol") and is re-validated here with the rules the
// manifest loader uses (validateManifest), whatever the file claims.
//
//   scope InstalledOnly (the default), for every app dir and for everything outside apps/:
//     inside apps/<dir>   the dir's files[] that no other manifest lists                          -> File ops
//                         then its createdSubdirs[] (deepest first)                                 -> EmptyDir ops
//                         then apps/<dir> itself, ONLY when the manifest says OpenShop created it
//                         (created:true) and no other manifest names it                            -> EmptyDir op
//                         A folder holding anything else (saves, ".old" kept entries, user files) is kept.
//     outside apps/       files[] entries that are not `preexisting` and that no other manifest lists -> File ops
//                         then createdDirs[] (deepest first), only if empty and not listed by another -> EmptyDir ops
//   scope Everything, for an app dir that qualifies (everythingEligible): the whole apps/<dir> tree      -> one Tree op. A dir that does
//     not qualify behaves as InstalledOnly (logged). Outside apps/ the rules are the same for both scopes.
//   NEVER, in any scope: a system root, "/", "apps", "apps/OpenShop" or anything below it, a root-level folder that this manifest does not
//     list in createdDirs[], a path that fails the name rules (skipped and logged), a file another manifest lists, a `preexisting` file,
//     a path that is a symlink or a folder where a file is expected, anything taken from the catalog's `subdirectories`.
//   The manifest itself is removed by the executor, last, and only when everything before it went through.
//
// CLAIMS (Increment 12 review H1). Every "does another app's record claim this path / folder" question goes through the manifest index's OVER-CLAIMING
// key (claimKey, Rules.h): names that differ only in non-ASCII characters count as one name, so a claim is never missed (FAT's case folding is wider
// than foldKeyUnicode). A wrong claim only makes Delete keep a file. Listed files are removed even if the user has edited them: the record says
// OpenShop wrote the file, and a Delete of the app takes it with it (the dialogs promise "saves and settings the app made" are kept, not edits).
//
// OWNERSHIP. `Ownership::known` must be true. It is false when the manifest list was truncated, could not be read, or any OTHER record is
// unreadable (it could be the owner of anything): the planner then REFUSES the whole plan (nothing is removed, the caller says why).
// Callers build `others` from every manifest on the device except the app's own, and pass the index of THAT set.
//
// ORDER. outside files, outside created dirs (deepest first), then the app dirs; the manifest last. A cut in the middle therefore leaves the
// manifest and (normally) the app folder, so the app still shows as installed and Delete can simply be run again: every step is idempotent.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "install/JobQueue.h" // DeleteScope
#include "install/Manifest.h"

namespace install {

// What the device holds at a root-relative path (lstat semantics: a symlink is Link, never followed).
enum class PathKind { Absent, File, Dir, Link, Error };
using FsView = std::function<PathKind(const std::string& relPath)>;

struct Ownership {
	bool known = false;               // see above
	const ManifestIndex* others = nullptr; // index over the manifests of the device (null = none)
	std::string exceptSlug;           // the app's own slug when `others` also holds its manifest (queries skip it); empty when it does not
};

enum class DeleteOpKind {
	File,     // exactly one file (a folder or symlink there is kept)
	EmptyDir, // one folder, only if it has no entries
	Tree,     // a whole apps/<dir> (Everything scope only)
};
struct DeleteOp {
	DeleteOpKind kind = DeleteOpKind::File;
	std::string path; // root-relative, '/' separated, validated
};
struct DeleteSkip {
	std::string path;
	std::string reason;
	bool io = false; // the device could not be read for this path: the job must not call itself complete
};
struct DeletePlan {
	bool refused = false;
	std::string refusal; // log text (the UI text comes from Messages)
	std::vector<DeleteOp> ops; // in execution order
	std::vector<DeleteSkip> skipped;
	std::vector<std::string> treeDirs;      // app dirs removed whole (Everything), "apps/<dir>"
	std::vector<std::string> downgraded;    // app dirs asked for as Everything that fell back to InstalledOnly
	size_t outsideFiles = 0;                // File ops outside apps/ (the "also removes n files" figure)
};

// "apps/<dir>" paths of the manifest's dirs that qualify for Everything: valid; recorded as created (created:true) or as the app's own
// folder updated over a hand install (adopted:true AND the folder's name equals the slug, case-insensitive); no other manifest names the
// dir; and (name == slug, or the manifest lists a file the install itself wrote there, and with `fs` set one of those files is still there).
// Empty when ownership is not known.
std::vector<std::string> everythingEligible(const Manifest& m, const Ownership& own, const FsView& fs = {});

// m's valid flags are recomputed (a copy; the argument is not changed). `fs` is asked about app dirs (Tree and EmptyDir ops): Absent
// -> nothing to do, a file or symlink where a folder should be -> kept, Error -> kept and flagged io. It is never asked about the files that
// are removed one by one (the executor's File removal refuses a folder atomically); the one exception is "Everything" for a folder NOT named like
// the app (review L3): there it asks about the folder's listed files until one is still there (none left = nothing proves the folder is the app's).
// `everythingShown` (review M3; null = no restriction): the folder names (under apps/) the dialog offered "Everything" for. "Everything" is applied
// to those only; a folder that is not on the list (an Update added it between the dialog and the job) gets InstalledOnly.
DeletePlan planDelete(const Manifest& m, const Ownership& own, const FsView& fs, DeleteScope scope, const std::vector<std::string>* everythingShown = nullptr);

// A hand install (no manifest): the whole apps/<dir> as one Tree op. `dirName` is one segment under apps/. `slug` (may be empty for a
// "Not in catalog" folder): when set, the folder's name must equal it (case-insensitive), the rule the index matches by. Refused when
// ownership is unknown or another manifest names the folder.
DeletePlan planDeleteNoManifest(const std::string& dirName, const std::string& slug, const Ownership& own, const FsView& fs);

// ---- REPLACE (M3 Increment 19): removing ANOTHER app completely so a new one can use its folder ------------------------------------------------
// An install that needs a folder another installed app's record owns first asks the user; if confirmed, the job removes the old app COMPLETELY (journaled
// with the new app's commit, see Commit.h): every folder its record owns as a whole tree (the "Everything" rule, so saves and settings go too), the files
// its record lists outside apps/, and the record. This planner answers "may it, and what exactly?" from the old record, a read-only view of the device and
// what every OTHER record says. It is stricter than Delete on purpose: a replace never half-removes an app.
//   REFUSED (nothing at all is removed) when, for the old app:
//     * ownership is unknown (`own.known` false: a truncated or unreadable record list) - Block::Unreadable;
//     * a folder of its record is claimed by ANOTHER (third) app's record (over-claiming key), or a file outside apps/ that its record lists (and did not
//       find there before) is - Block::Shared (`path` names it);
//     * a folder of its record is not a valid app folder, is not one Everything may remove (it must be created by OpenShop, or the app's own adopted
//       folder, and a folder not named like the app must still hold one of its listed files), is a link or a file, or cannot be read; or a file outside
//       apps/ is not a path a delete may touch (deleteGuardFor) - Block::NotWhole. (A `preexisting` file was not OpenShop's: it stays, and is not a reason to refuse.)
//   Otherwise `dirs` are the app folders that are on the device (a folder that is already gone is in `goneDirs`), `files` the outside files to remove, `emptyDirs`
//   the outside folders the record says OpenShop created (deepest first; removed only when empty, after the commit, best effort: a cut leaves an empty folder).
// `own.others` must index every record EXCEPT the old app's and the new app's own.
enum class ReplaceBlock { None, Unreadable, Shared, NotWhole };
struct ReplaceOldPlan {
	ReplaceBlock block = ReplaceBlock::None;
	std::string path;                  // the folder or file that blocks (root-relative), "" for Unreadable
	std::vector<std::string> dirs;     // "apps/<dir>", as the record spells them
	std::vector<std::string> goneDirs; // the record's folders that are already gone from the device (a hand deletion): nothing to remove, and the record is parked all the same
	std::vector<std::string> files;    // outside files to remove
	std::vector<std::string> emptyDirs; // outside folders the record created
	bool ok() const { return block == ReplaceBlock::None; }
};
// `canRemoveFile` decides whether the executor's guard would accept a File op for that path (Uninstall.h's deleteGuardFor is non-empty); null accepts every valid path.
ReplaceOldPlan planReplaceOld(const Manifest& old, const Ownership& own, const FsView& fs, const std::function<bool(const std::string&)>& canRemoveFile = {});

// What the UI needs to word the two dialogs, from the manifest and ownership at SCAN time (App's InstalledIndex keeps it per app). The
// job re-derives everything from the card when it runs; this is only for the questions, and only ever errs towards "less".
struct DeleteFacts {
	bool known = false;                       // computed (false for an entry that has not been scanned yet: the UI waits)
	std::vector<std::string> dirs;            // the manifest's valid app folders, names under apps/ (real casing)
	std::vector<std::string> everythingDirs;  // those that qualify for Everything (names)
	// App folders (names under apps/) the record names only through a file or subfolder INSIDE them, not as one of its dirs (Increment 19: such an app keeps files in a
	// folder it does not own, so another app cannot replace it for that folder). At most 32; scan-time, for the Replace question only.
	std::vector<std::string> claimedFolders;
	int outsideFiles = 0;                     // files outside apps/ that the delete would remove (not preexisting, not listed by another)
	// Set whether or not ownership is known: the record lists app folders other than the one named like the app, or files outside apps/ that OpenShop
	// wrote. A whole-folder delete (damaged state, round 2 L1) leaves those on the device, and the dialog says so.
	bool leavesElsewhere = false;
};
// `m` must have its valid flags set (parseManifest / loadManifest do); it is not copied. `fs` (optional) is asked about listed files of a folder
// not named like the app (review L3), a few stats at most per such folder.
DeleteFacts deleteFacts(const Manifest& m, const Ownership& own, const FsView& fs = {});

} // namespace install
