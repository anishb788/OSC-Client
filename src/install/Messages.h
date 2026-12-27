// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::Messages (M3 Increment 8): the ONE mapping from install errors (and HTTP transfer errors during an install) to the
// text the user reads. Pure: no SDL, no disk. Every string that a Failed job, a refusal or a toast shows for these cases comes
// from here, so the wording is reviewed in one place.
//
// WORDING RULES (host-tested in install_test): nothing here calls a check "secure", "verified", "safe" or a "tamper" test. The
// archive checksum detects a damaged or cut-off download, nothing more (archives come over plain http, see Md5Sink.h), so the UI's
// only word for a failed one is "damaged". The same goes for the device labels: "SD card" and "USB drive" only.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "catalog/Catalog.h" // InstallRefusal
#include "core/Console.h"
#include "gfx/TextSize.h"
#include "install/AppsDevice.h"
#include "install/JobQueue.h" // ConfirmRequest
#include "net/Http.h"       // HttpError

namespace install {

// What went wrong with an install, beyond the HTTP result. Pre-flight and the job runner use these.
enum class InstallError {
	Damaged,       // the downloaded file did not match the catalog's checksum or size
	ListingMismatch, // the file did not match the catalog AND the shop's refreshed listing is unchanged (user decision 2026-12-05): the shop's file and listing disagree; "damaged" stays for the cases where no refresh was possible or it also mismatched
	NoSpace,       // not enough free space (the amount comes with it)
	NoAppsDevice,  // no SD card or USB drive
	NotOurServer,  // the URL is not an Open Shop Channel archive URL (a retry or a dev hook with a foreign address)
	CantInstall,   // the catalog entry fails installRefusal(); use refusalText() for the reason
	NetworkDown,   // the network is known to be down
	WriteFailed,   // the card could not be written, or is full
	Unavailable,   // the job system or the network worker is not running
	DiskUnreadable, // the free space could not be read from the device
	// Increment 8a: unpacking and committing. `name` (installErrorText's last argument) is a folder name where noted.
	UnreadableArchive,  // the downloaded archive could not be opened or read (it matched the checksum, so the shop's file is bad)
	UnsupportedArchive, // the archive's layout is refused (unsafe names, links, encryption, no boot file, too many entries, ...)
	FolderExists,       // `name`: an app folder that is already on the card and does not belong to this app
	FolderOwned,        // another installed app's record claimed a folder the user was not asked about, or a claim appeared while the job's own question was open (Increment 19: nothing changed; Download again asks)
	ReplaceShared,      // `name`: the app the user agreed to replace shares a folder or file with a THIRD app, so it cannot be removed completely: nothing was changed
	ReplaceBlocked,     // `name`: the app the user agreed to replace has a folder that is not a plain folder OpenShop created (or could not be read): nothing was changed
	ReplaceFileOnly,    // `name`: another installed app keeps files in a folder this app needs but does not own it, so it cannot be replaced: delete it first, nothing was changed
	ReplaceTooLong,     // the replace question would not fit the dialog in full (very long names or many shared folders): never shown trimmed, nothing was changed
	UndeclaredFolders,  // `name`: top-level folders the shop did not list (Increment 10: the worker asks first; this is only the answer-less fallback)
	RecordsUnreadable,  // the manifests on the device could not all be read, so ownership is unknown
	TooManyFiles,       // the manifest or the commit plan would not fit its caps
	CommitFailed,       // a step of the commit failed and was undone: nothing changed (the text leaves that to the UI's own line)
	Interrupted,        // a step failed and could not be undone completely: recovery finishes it at the next start
};

// ONE-LINE SUMMARIES (user decision 2026-12-03): what a Failed row on Downloads says after "Failed: ", a few lowercase words that never wrap (the
// full reason, above, is in the dialog a click on the row opens). One per case; nothing in them calls anything secure, verified or safe.
std::string installErrorSummary(InstallError e);
// The summary for a journal blocker's text (kJournalRestartText / kJournalUnreadableText); "" for any other text.
std::string journalBlockerSummary(const std::string& reasonText);
// For what Preflight refuses with: "not enough space", "no internet connection", ... (Refused: the catalog entry's own wording is the reason).
inline constexpr const char* kSummaryGeneric = "something went wrong";

// "SD card" / "USB drive" (AppsDevice's labels; "no device" for None).
const char* deviceName(Device d);

// Whole megabytes (1 MB = 1048576 bytes), rounded UP and never below 1: "1 MB", "35 MB", "1024 MB" (no digit grouping).
std::string megabytes(uint64_t bytes);
// The same for an amount that is FREE: rounded DOWN (never promises more than there is), and under 1 MB "less than 1 MB". The caller
// writes "<that> is free", so the result for a full card reads "less than 1 MB is free".
std::string freeMegabytes(uint64_t bytes);

// `needed` and `free` are bytes (NoSpace only; ignored by the others). `name` is shown by FolderExists and UndeclaredFolders (UndeclaredFolders: one name, or several joined with ", ", which reads "folders ... (a, b)"; an
// untrusted archive name that already passed validateEntryName, cut to 60 characters here). `device` names the card in NoSpace and WriteFailed.
std::string installErrorText(InstallError e, Device device = Device::None, uint64_t needed = 0, uint64_t freeBytes = 0,
                             const std::string& name = {});

// The reason an app's Download button shows as "Can't be installed" (and what a refused queue attempt says). None -> "".
// `archiveSize` only matters for BadArchiveSize, which covers two cases: 0 is missing information, 4 GiB or more is simply "too large"
// (it is above FAT's limit for one file; Increment 9 review 2026-11-26).
std::string refusalText(InstallRefusal r, uint64_t archiveSize = 0);

// ---- the confirm dialogs (Increment 10) ----
//
// Two kinds of question, both ONE dialog with Cancel focused (B answers Cancel):
//   1. BEFORE the job is queued (App::queueInstallImpl): the app's catalog flags. WRITES_TO_NAND gets the warning (in the warn colour),
//      DEPRECATED a confirmation line, and (Increment 15) "not made for this console" another, all in the same dialog; AI_ASSISTED is only a chip on Detail and never asks. The confirmed flags
//      are copied into JobSpec::confirmedFlags. An app with neither flag installs straight away, with no dialog at all.
//   2. AFTER validation, from the install worker (AwaitingConfirmation, ConfirmRequest): top-level folders the shop's hint did not list,
//      and app folders that exist on the device and are not this app's ("Replace the existing <dir> folder?").
// Every dialog ends with the plain muted line "Installs to: SD card" / "Installs to: USB drive": no toggle (user decision 2026-11-25).
// Wording rules as in the rest of this file: nothing is called secure, verified or safe, and plain http is never mentioned.
inline constexpr uint32_t kFlagNand = 1u;       // WRITES_TO_NAND
inline constexpr uint32_t kFlagDeprecated = 2u; // DEPRECATED
inline constexpr uint32_t kFlagConsole = 4u;    // the app's catalog platforms don't include this console (Increment 15; not a catalog flag, see consolerules)

// The catalog flags of `app` that need a confirmation (kFlagNand | kFlagDeprecated); AI_ASSISTED is not one of them.
uint32_t confirmFlags(const AppEntry& app);
// The same, plus kFlagConsole when the app's `platforms` name other consoles but not `console` (core/Console.h: an empty or unrecognised list never warns).
// Every place that asks before installing uses THIS one (App::queueInstallImpl, the Update all batch), so the single and the batch dialogs agree.
uint32_t confirmFlags(const AppEntry& app, Console console);
// The line the console warning shows: "This app isn't made for your Wii mini. It may not start, or may not work properly."
std::string consoleWarningText(Console console);

struct ConfirmText {
	std::string title;
	std::string message;     // muted paragraph ("" = none)
	std::string warning;     // paragraph in the warn colour ("" = none)
	std::string footnote;    // muted, last: "Installs to: SD card"
	std::string confirmLabel; // the second button; the first is always "Cancel", and it is the focused one
};
// `name` is the app's catalog name (cut for the title, never trusted for layout), `device` the apps device.
// `update`: the question is about an Update of an installed app (title "Update <name>?", button "Update").
// kFlagConsole adds consoleWarningText(`console`) and makes the confirm button "Install anyway" / "Update anyway".
ConfirmText flagConfirmText(uint32_t flags, const std::string& name, Device device, bool update = false, Console console = Console::Wii);
// The post-validation question. `req` must not be empty. `device` names the card; `deviceIdText` ("sd" | "usb") is the prefix shown before
// ":/apps/<dir>". Folder names come from the archive (already validated), shown through shownName().
ConfirmText folderConfirmText(const ConfirmRequest& req, const std::string& name, Device device, const std::string& deviceIdText);
// "Installs to: SD card" / "Installs to: USB drive" ("Installs to: SD card or USB drive" without a device).
std::string installsToLine(Device device);
// "<C> also keeps files in sd:/apps/wiimc. Delete <C> first, then try again. Nothing was changed." (queue time and job time; `claimants[i].shared` = the folders; every name in full).
// When that would not fit the notice dialog it is said without the names: "2 apps also keep files in folders this app needs. Delete them first, ...".
std::string replaceFileOnlyText(const std::vector<ReplaceOwner>& claimants, const std::string& deviceIdText);
// The replace question (Increment 19), asked BEFORE the job is queued when an installed app's record owns a folder the new app needs. ONE dialog PER old app (user decision
// 2026-12-18), Cancel focused, buttons Cancel | Replace. `newName` is the catalog name of the app being installed. Names the folder(s) the two apps SHARE only (the old app's
// other folders are removed too but never listed) and every name in full in the body (the title may cut the old app's name). Never says anything is secure or verified: "checked" only.
// `index` / `count`: this is question index + 1 of `count`; the footnote says "(1 of 2)" when count > 1.
// `downloaded` is true for the job's own question (an owner found only after the download, ConfirmRequest::replaceApps): the app is then already downloaded and checked, so the
// text says that instead of promising it. folderConfirmText gives that text for a request that has replaceApps (one owner, replacePos / replaceCount).
ConfirmText replaceConfirmText(const std::string& newName, const ReplaceOwner& owner, Device device, const std::string& deviceIdText, bool downloaded = false, size_t index = 0, size_t count = 1);
// The replace dialog's body: 15 pt in a 416 px column, at most kReplaceBodyLines lines (12 lines + the title and buttons fill the 480 px screen). The question is NEVER trimmed:
// a text fits when the message wraps into that many lines (measured with a width that is never below the real one) and the footnote into one.
// Large text (M4 9): the dialog is wider (512 px) and takes 10 lines of 18 pt. A question that fits only at Normal size is shown at Normal size
// (user decision 2026-12-26), so Large never refuses what Normal allows. replaceTextFits is true when the text fits at either; when it is false
// the caller refuses with replaceTooLongText() instead of asking. The dialog is drawn with Dialog::noTrim.
inline constexpr int kReplaceBodyW = 416, kReplaceBodyLines = 12;            // Normal
inline constexpr int kReplaceLargeBodyW = 512, kReplaceLargeBodyLines = 10;  // Large
bool replaceTextFits(const ConfirmText& t);
// The question is drawn with Large text: the running size is Large and it fits there. Otherwise it is drawn at Normal size.
bool replaceShownLarge(const ConfirmText& t);
// The width (px) replaceTextFits assumes for `s` at `pt` points: never below the real width in the dialog's font (tests compare it with Text::width).
int replaceWidthUpperBound(std::string_view s, int pt);
// The room one character is counted as at 15 pt, before the slack.
int replaceCharAdvance15(uint32_t cp);
// What App does next with the queue-time questions (one per old app, in `owners` order = sorted by name). `confirmed`: the slugs the user already said Replace to.
//   Proceed  every owner has been agreed to (or there are none): queue the job.
//   Ask      show `text` (the question about owners[next]); a Replace calls this again with `next`'s slug added; Cancel stops everything, nothing is queued.
//   TooLong  some question still to come would not fit the dialog in full: nothing is asked, nothing is changed (replaceTooLongText()).
struct ReplaceStep {
	enum class Action { Proceed, Ask, TooLong } action = Action::Proceed;
	size_t next = 0;
	ConfirmText text;
};
ReplaceStep nextReplaceStep(const std::string& newName, const std::vector<ReplaceOwner>& owners, const std::vector<std::string>& confirmed, Device device, const std::string& deviceIdText);
// "OpenShop can't show everything that replacing another app would remove, because a name is too long. Nothing was changed. ..." (InstallError::ReplaceTooLong)
std::string replaceTooLongText();
// Why Update all leaves an app out when its update would replace another app: "It would replace WiiMC. Open the app and press Update to be asked first."
std::string replaceSkipText(const std::vector<ReplaceOwner>& owners);
// An untrusted (already validated) archive name made safe to show: control characters become '?', cut to 60 bytes with "...".
std::string shownName(const std::string& n);

// The two texts a Failed job shows when an earlier install left its journal behind (Jobs.cpp's journalBlocker returns them; the dev
// failure kinds and the tests use the same constants). The job itself changed nothing, but the CARD is not in a settled state, so such a
// job fails with TaskOutcome::cardMaybeChanged and the UI never adds "Nothing was changed on your SD card." to it.
inline constexpr const char* kJournalRestartText =
    "An earlier install was interrupted and has not been finished yet. Restart OpenShop to recover it.";
inline constexpr const char* kJournalUnreadableText =
    "The apps folder on this device has an unfinished install that OpenShop can't read. "
    "Remove apps/OpenShop/installed/.journal, or use the other device.";


// ---- Delete (Increment 12) ----
// What went wrong with a Delete job (nothing is removed for the first four; Incomplete may have removed some, and the manifest is then kept so
// Delete can simply be run again). `device` names the card.
enum class DeleteError {
	RecordsUnreadable, // the app records on the device cannot all be read, so what other apps share is unknown: nothing was deleted
	NoRecord,          // the app has no record (and the user did not confirm a whole-folder delete): nothing was deleted
	FolderOwned,       // another app's record names the folder: nothing was deleted
	RecordChanged,     // the record no longer matches what the user was asked about: nothing was deleted
	Incomplete,        // some files or folders could not be removed; the rest was
	Unavailable,       // the job system is not running
	Busy,              // a question is open, or no apps device
	NotReady,          // the installed-apps scan has not described this app yet
	NotInstalled,      // the app is not on the apps device (any more)
	Stopped,           // the app was closing: the delete stopped part-way (the record is kept; Delete can be run again)
	JournalPending,    // a readable install journal is waiting for recovery: a restart recovers it first (kJournalRestartText); nothing was deleted
	JournalNamesApp,   // the install journal cannot be read and names this app or its folder: nothing was deleted
	AlreadyDeleting,   // a Delete job of this app or folder is already in line: a second one is not queued
};
// What is damaged on the device when a Delete is limited to the whole folder of the app (user decisions 2026-12-02, D1 and the second one). Any one of them.
struct DeleteDamage {
	std::vector<std::string> records; // unreadable record files ("apps/OpenShop/installed/foo.json", at most 8)
	bool listing = false;             // the installed/ folder exists but cannot be listed
	bool tooMany = false;             // more app records than OpenShop reads (the list was cut short)
	bool journal = false;             // an unfinished install's journal cannot be read
	bool any() const { return !records.empty() || listing || tooMany || journal; }
};
// The sentences that name what is damaged, one per cause ("Can't read: apps/OpenShop/installed/foo.json.", "The app records folder couldn't be listed.", ...).
std::string damageText(const DeleteDamage& d);
// `records` (optional): the unreadable record files ("apps/OpenShop/installed/foo.json"); RecordsUnreadable and the refusals that came with
// them name up to three.
std::string deleteErrorText(DeleteError e, Device device, const DeleteDamage& damage);
std::string deleteErrorText(DeleteError e, Device device = Device::None, const std::vector<std::string>& records = {});
std::string deleteErrorSummary(DeleteError e);
// "apps/OpenShop/installed/foo.json" or "... foo.json, bar.json and 2 more" (at most three names, each cut short).
std::string unreadableRecordsText(const std::vector<std::string>& records);

// What the two Delete dialogs are worded from (App fills it from the InstalledIndex's DeleteFacts and the catalog entry; plain values).
struct DeleteDialogInput {
	std::string appName;
	std::string deviceIdText = "sd";        // "sd" | "usb": the prefix of "<dev>:/apps/<dir>"
	Device device = Device::Sd;
	std::vector<std::string> dirs;          // folder names under apps/ ("" list: not known)
	std::vector<std::string> everythingDirs; // those that qualify for "Everything in the app's folder"
	int outsideFiles = 0;                   // files outside apps/ that an OpenShop-recorded delete removes
	bool hasManifest = true;                // false: a hand install, the whole folder goes
	std::vector<std::string> unreadableRecords; // non-empty: app records on the device could not be read, so the whole folder goes (user decision 2026-12-02, D1); implies !hasManifest
	bool listingFailed = false;             // likewise: the app records folder could not be listed
	bool tooManyRecords = false;            // likewise: too many app records
	bool journalUnreadable = false;         // likewise: an unfinished install's journal could not be read
	bool leavesElsewhere = false;           // whole-folder mode, and the app's own readable record lists other folders or files outside apps/ (they stay)
	bool damaged() const { return !unreadableRecords.empty() || listingFailed || tooManyRecords || journalUnreadable; }
	bool inCatalog = true;
	bool leftover = false;                  // a folder with only the user's files left (user decision 2026-12-02, D2): wording of the whole-folder warning
	std::string sizeText;                   // "34.0 MB" or ""
	// My apps' "Not in catalog" row (Increment 14a): a folder with no record that no catalog app owns. Same dialog and the same warning line, titled "Delete folder?", the
	// button "Delete folder", and the version meta.xml gave ("v1.2.0", "" = none) on a line of its own.
	bool notInCatalogFolder = false;
	std::string versionText;
};
// Dialog 1 (confirm). Cancel is the first button and focused, the second is `confirmLabel` ("Delete", destructive). `warning` is ignored here: the
// no-record line is `lead` (shown above the body with a warning icon, muted, never red).
struct DeleteConfirmText {
	std::string title, lead, message, confirmLabel;
};
DeleteConfirmText deleteConfirmText(const DeleteDialogInput& in);
// Dialog 2 (scope), shown only when in.everythingDirs is not empty and the app has a record.
struct DeleteScopeText {
	std::string title, message, onlyLabel, everythingLabel, cancelLabel;
};
DeleteScopeText deleteScopeText(const DeleteDialogInput& in);
// "<dev>:/apps/wii64" or "<dev>:/apps/wii64 and 3 more folders" (names cut, never longer than a short line).
std::string deleteFolderLine(const std::vector<std::string>& dirs, const std::string& deviceIdText);

// The text for a failed download. `status` is HttpResult::status (used for HttpStatus). Cancelled -> "Cancelled." (the queue shows
// cancelled jobs as such and never displays it as an error). Never mentions the transport, TLS or checksums.
std::string downloadErrorText(HttpError e, int status = 0);
// The one-line summary of the same ("no internet connection", "server too slow", ...).
std::string downloadErrorSummary(HttpError e);

// True for the failures one automatic retry from zero may fix (the Increment 8 retry rule): NoNetwork, Dns, Connect, Timeout and a
// 5xx answer. Never Io, TooLarge, Redirects, Cancelled, 4xx or anything else.
bool isRetryable(HttpError e, int status);

} // namespace install
