// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::MyAppsRows (M3 Increments 14 and 14a): everything the My apps screen SAYS and decides, as pure functions of plain values (no SDL, no disk,
// no Ui), so the tabs, the counts, the order, the paging and the wording are host-tested in install_test. MyAppsScreen holds only the tab, the page and
// folder names; every frame (when the index, the catalog or the tab changed) it asks myAppsRows() for the rows and draws them. A row carries copied
// strings and a slug, never a catalog pointer, so a Refresh (which drops the screen anyway) or a rescan cannot leave anything dangling.
//
// WHAT IS LISTED. Only the apps device's apps (the index never holds the other device's). A LEFTOVER folder (only the user's own files after a partial
// Delete; matched to a catalog app by name) is not an installed app, so it is not a row and not in any count: Detail of that app offers "Reinstall".
//   Updates tab        only apps with an update the UI OFFERS (InstalledApp::updatable: installable, ownership known), in name order.
//   All installed tab  those, then UP TO DATE (matched apps without an offered update), then "Not in the Open Shop Channel catalog" (no match),
//                      each section in name order.
// The Update all button acts on the Updates rows that have no job in the line yet (updateAllTargets), in row order.
//
// WORDING RULES (as Messages.h): nothing here calls anything secure, verified or safe, and plain http is never mentioned.
#include "gfx/TextSize.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "install/AppsDevice.h"
#include "install/InstalledIndex.h"
#include "install/Jobs.h"     // JobSnapshot
#include "install/Messages.h" // ConfirmText

namespace install {

enum class MyAppsTab { Updates, All };
enum class MyRowKind { Update, UpToDate, NotInCatalog };

// What the row builder needs from the catalog, per slug (the caller looks the entry up and copies these; nothing is kept).
struct CatalogInfo {
	std::string name;
	uint64_t archiveSize = 0;
};
// False when the slug is not in the catalog (the row then falls back to the installed name).
using CatalogLookup = std::function<bool(const std::string& slug, CatalogInfo& out)>;

struct MyAppsRow {
	MyRowKind kind = MyRowKind::UpToDate;
	std::string slug;      // the catalog slug ("" for Not in catalog)
	std::string dir;       // the folder under apps/ (the row's identity)
	std::string name;      // display-safe (shownName), the catalog's name, else meta.xml's, else the folder
	std::string installed; // "v1.0" (versionLabel of the installed version), "" = unknown
	std::string available; // Update: "v1.1" (the catalog's)
	std::string sizeText;  // Update: "19.4 MB" (the download), "" when unknown
};

struct MyAppsCounts {
	int installed = 0; // rows of "All installed": every app on the device except leftovers
	int updates = 0;   // rows of "Updates"
};
MyAppsCounts myAppsCounts(const InstalledIndex& ix);

// Updates when there is at least one update, else All installed (epic decision 13).
MyAppsTab defaultTab(int updates);
// The user's own pick wins; until they pick, the default follows the count (so the screen moves to All installed when the last update is done).
MyAppsTab effectiveTab(const std::optional<MyAppsTab>& chosen, int updates);

std::vector<MyAppsRow> myAppsRows(MyAppsTab tab, const InstalledIndex& ix, const CatalogLookup& catalog);

// "Updates (2)" / "All installed (7)".
std::string tabLabel(MyAppsTab tab, const MyAppsCounts& c);
// "7 installed on SD card · 2 updates" ("1 update", no tail at 0). While the scan is out "Checking your SD card…"; without an apps device
// "No SD card or USB drive".
std::string myAppsSubtitle(const InstalledIndex& ix, bool hasAppsDevice, Device device);
// The second line of a row: "v1.0 → v1.1 · 19.4 MB" is returned as parts by the screen (the new version is bold); this is the plain text of an
// Update row, used by the tests and as the fallback: "unknown → v1.1" when the installed version is not known.
std::string updateLineText(const MyAppsRow& r);
const char* sectionTitle(MyRowKind k);

// Paging. A row is kRowH tall, rows are kRowGap apart, a section label (All installed only) takes kHeadH plus kSecGap above it when it follows
// another section. `avail` is the height between the toggles and the bottom bar. Returns the index of the first row of each page; a section label is
// drawn again at the top of every page its rows continue on.
constexpr float kRowH = 58, kRowGap = 5, kHeadH = 22, kSecGap = 4;
// Large text (M4 9) makes rows and labels taller; a page then holds fewer.
inline float rowH() { return textsize::box(kRowH, 66); }
inline float headH() { return textsize::box(kHeadH, 27); }
std::vector<size_t> pageStarts(const std::vector<MyAppsRow>& rows, float avail, bool sectionHeads);

// ---- Update all (Increment 14a) ----
// The slugs of the Updates rows that have no Install, Update or Delete job in the line (a user job of that app, queued or running), in row order. These are
// what the button counts and queues; once every app is in line the button is gone.
std::vector<std::string> updateAllTargets(const std::vector<MyAppsRow>& updateRows, const JobSnapshot& snap);
// A Delete job of this row's folder is in line (queued or running), whatever its slug: a record-bearing "Not in catalog" row's job carries the manifest's slug, so it is
// found by folder alone (deleteInLine, folded as the index folds folders). The row then says "Deleting..." and a click opens Downloads (review 2026-12-05 M1).
bool rowDeleteInLine(const MyAppsRow& row, const JobSnapshot& snap);

// ---- The batch decision after the question (review 2026-12-05 L1, L2) ----
// What App knows about one target NOW (after the user said yes), copied: the catalog entry, the index's answer, the line, the catalog's flags.
struct BatchNow {
	bool inCatalog = false;
	bool updatable = false; // the index still offers an update (InstalledApp::updatable)
	bool leftover = false;
	bool inLine = false;    // an Install / Update / Delete job of the app is in line
	uint32_t flags = 0;     // confirmFlags(app) now
	std::string name;
};
struct BatchEntry {
	std::string slug;
	uint32_t shownFlags = 0; // the flags the question showed (confirmed exactly as shown)
};
enum class BatchVerdict {
	Queue,
	Duplicate,   // the slug appeared before in this batch: silently skipped
	Gone,        // no longer in the catalog (reported)
	NotUpdate,   // not an update to offer any more, or a leftover (reported)
	InLine,      // a job of the app is in line now (reported)
	FlagChanged, // the catalog entry gained a flag the user did not see (reported; it needs a question of its own)
};
enum class BatchOutcome { Cancelled, DeviceChanged, Run };
struct BatchStep {
	std::string slug;
	BatchVerdict verdict = BatchVerdict::Queue;
	std::string name;
};
struct BatchPlan {
	BatchOutcome outcome = BatchOutcome::Run;
	std::vector<BatchStep> steps; // empty unless outcome is Run
};
// `confirmed`: the user said yes (true when no question was asked). `deviceChanged`: "Show apps on" differs from what the question named. Cancel and a changed
// device queue nothing at all; otherwise every entry gets a verdict, in order.
BatchPlan planUpdateAll(bool confirmed, bool deviceChanged, const std::vector<BatchEntry>& items, const std::function<BatchNow(const std::string&)>& now);
// The UI-ready reason a reported verdict goes into the batch notice with ("" for Queue and Duplicate).
std::string batchVerdictReason(BatchVerdict v);

// "Update all (3)".
std::string updateAllLabel(int n);

// The one combined question before a batch that contains flagged apps. `flags` are Messages.h's kFlagNand | kFlagDeprecated | kFlagConsole. Only the apps that
// need an answer are listed (at most five names, then "and N more"); `total` is the number of updates that will be queued.
struct FlaggedApp {
	std::string name;
	uint32_t flags = 0;
};
// `flags` may also hold kFlagConsole (not made for `console`, Increment 15): the list then says "not made for this console" and a paragraph names the console.
ConfirmText updateAllConfirmText(int total, const std::vector<FlaggedApp>& flagged, Device device, Console console = Console::Wii);

// Pre-flight (queue-time) refusals of a batch, in ONE message. `failures` are (app name, UI-ready reason). The same reason for all of them is said
// once; different reasons go one per line. Names are cut and the list never grows with the batch.
struct UpdateFailure {
	std::string name, reason;
};
std::string updateAllFailureTitle(size_t n);
std::string updateAllFailureText(const std::vector<UpdateFailure>& failures);

} // namespace install
