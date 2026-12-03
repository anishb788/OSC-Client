// SPDX-License-Identifier: GPL-3.0-or-later
// The Delete executor (M3 Increment 12): everything the Delete job does on the install worker. It re-validates EVERYTHING against the card
// (the UI's questions were asked earlier, from the index; the card is the truth), plans with install::planDelete (UninstallPlan.h), then
// removes one path at a time through FileUtil's guarded removeTree (kinds File / EmptyDir / Tree) and removes the manifest last.
//
// SAFETY (this code deletes the user's files; when in doubt it keeps them)
//   * Every removal is removeTree with `mustBeUnder` and the storage roots: never a root, "apps", "apps/OpenShop" (or anything in it), never a
//     path that is not strictly inside the folder it is allowed to touch, never a ".." or FAT-alias name, never a symlink followed. A single
//     file is removed with RemoveKind::File (a folder there is refused), an empty folder with RemoveKind::EmptyDir (a folder with anything in
//     it, a file or a symlink there is kept). Only the Everything scope uses Tree, and only on "apps/<one segment>" (isAppDirPath).
//   * Before it plans anything: the install journal is looked at (a READABLE one is an interrupted install a restart recovers: DeleteError::JournalPending,
//     nothing deleted), then the records of the device are listed afresh (listManifests: a record for the other device counts as unreadable).
//   * DAMAGED STATE (user decisions 2026-12-02, D1 and the second one): ANY of an unreadable record, an installed/ folder that exists but cannot be listed, a
//     truncated record list (too many records) or an unreadable/corrupt/foreign install journal. The ONLY delete done then is the confirmed WHOLE-FOLDER delete
//     (JobSpec::deleteWhole) of apps/<dir> with <dir> equal to the slug (case-insensitive): one Tree op, nothing outside apps/, no "only what installed" /
//     "Everything" scopes, never apps/OpenShop (staging, the journal) or a folder with another name, and never a folder that a READABLE record of another app claims
//     (FolderOwned; claims are normalised and a claim of any path inside the folder counts, see claimKey). With an unreadable journal whose text names the slug or the
//     folder nothing is deleted (JournalNamesApp); a journal that cannot be read at all does not stop the folder delete. The app's own readable record, and its own
//     unreadable record installed/<slug>.json, are removed after the folder is gone (what the readable one lists elsewhere stays and is logged). Every refusal names
//     the damage (DeleteOutcome::damage). The mode is chosen HERE from the card at job time: if everything is readable now, the normal record rules apply and
//     delete less, never more.
//   * The app's own record is the one found in that list. No record: only when the user confirmed the whole-folder warning (JobSpec::deleteWhole)
//     and the folder is apps/<name> with name == slug (or any single-segment folder when the job carries no slug) and no other record names it.
//     A record that exists wins over deleteWhole (it removes only what the record lists, scope from the spec).
//   * "Everything" is applied only to the dirs that still qualify (recomputed here, with the card: a folder not named like the app needs one of its
//     listed files to still be there) AND that the dialog offered it for (DeleteRequest::everythingDirs, review M3); the others get InstalledOnly.
//   * It never removes more than the spec asked for: a spec scope of OnlyInstalled never becomes Everything, and a record that appeared since
//     a whole-folder question never widens it.
//
// NO JOURNAL (the plan's decision, kept): every step is idempotent and the order is outside files, outside created dirs, the app dir, THEN the
// manifest. A power cut leaves the manifest, so the app still shows as installed and Delete simply runs again; nothing is half-recorded. The one
// window left (all of the app folder gone, manifest not yet) leaves a record of an app that is not there: the scan ignores it ("stale") and the
// next Install of the app merges with it.
//
// COMMIT PHASE: the runner calls env.enterCommit() before the first removal and gives up (Cancelled, nothing changed) when it answers false.
// From then on Cancel is refused (a delete is short), shutdown waits for it like any commit.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/FileUtil.h"
#include "install/AppsDevice.h"
#include "install/JobQueue.h"
#include "install/Messages.h"
#include "install/UninstallPlan.h"

namespace install {

struct DeleteRequest {
	std::string slug;                 // the app (may be empty only with deleteWhole: a "Not in catalog" folder)
	std::string dir;                  // JobSpec::deleteDir
	bool deleteWhole = false;         // JobSpec::deleteWhole
	DeleteScope scope = DeleteScope::OnlyInstalled;
	std::vector<std::string> everythingDirs; // JobSpec::deleteEverythingDirs: the folder names (under apps/) the scope dialog offered "Everything" for
};

struct DeleteEnv {
	std::string root;                 // the apps device's root ("sd:", "./sdcard", ...)
	std::string device;               // "sd" | "usb"
	std::vector<std::string> removeRoots; // FileUtil::removeTree's roots (platform::storageRoots())
	FileOps ops;                      // tests inject failures
	std::function<bool()> enterCommit; // before the first removal; false = cancelled first, nothing changed (null = always true)
	std::function<void(size_t done, size_t total)> progress;
	// Polled before every removal and (as removeTree's `stop`) inside every Tree walk: true = the app is closing; the job ends Failed (DeleteError::
	// Stopped) with the record kept, so Delete can be run again (review L2). Null = never.
	std::function<bool()> stop;
	// Tests and the DEBUGTOOLS dev options: called after each removal step (0-based) with what it did. Returning true STOPS the job right there
	// like a power cut (the executor returns at once: no manifest removal, nothing undone).
	std::function<bool(size_t step, const std::string& what)> afterStep;
};

struct DeleteOutcome {
	enum class State { Done, Failed, Cancelled } state = State::Done;
	DeleteError error = DeleteError::Incomplete; // Failed
	bool cardMaybeChanged = false;               // Failed: some removal may have happened
	bool stoppedByHook = false;                  // afterStep asked for the stop (tests, the dev power-cut option)
	bool stopped = false;                        // env.stop answered true (Failed, DeleteError::Stopped)
	std::vector<std::string> unreadable;         // Failed, and the job ran while records were unreadable: "apps/OpenShop/installed/<name>.json" (at most 8)
	DeleteDamage damage;                         // Failed, and the job ran in the damaged state: what was damaged (unreadable == damage.records)
	std::string remainingDir;                    // Done: an app folder (name under apps/) that is still on the device (user files were kept), else ""
	// counts, for the log and the tests
	size_t files = 0, dirs = 0, trees = 0;       // removed
	size_t kept = 0;                             // left alone on purpose (not empty, a folder where a file was expected, ...)
	size_t errors = 0;                           // removals that failed
	size_t skipped = 0;                          // plan entries not acted on (shared, preexisting, invalid, ...)
	size_t steps = 0;                            // removal steps attempted
	bool manifestRemoved = false;
};

DeleteOutcome runDelete(const DeleteRequest& req, const DeleteEnv& env);

// The mustBeUnder FileUtil is given for a root-relative path of the given kind, or "" when the path is not one a delete may touch at all (so
// the caller refuses it). Exposed for the tests: it is where "never outside the app's own folders" is decided.
std::string deleteGuardFor(const std::string& root, const std::string& relPath, DeleteOpKind kind);

} // namespace install
