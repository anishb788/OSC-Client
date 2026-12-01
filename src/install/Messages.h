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

#include "catalog/Catalog.h" // InstallRefusal
#include "install/AppsDevice.h"
#include "install/JobQueue.h" // ConfirmRequest
#include "net/Http.h"       // HttpError

namespace install {

// What went wrong with an install, beyond the HTTP result. Pre-flight and the job runner use these.
enum class InstallError {
	Damaged,       // the downloaded file did not match the catalog's checksum or size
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
	FolderOwned,        // an app folder that another installed app owns
	UndeclaredFolders,  // `name`: top-level folders the shop did not list (Increment 10: the worker asks first; this is only the answer-less fallback)
	RecordsUnreadable,  // the manifests on the device could not all be read, so ownership is unknown
	TooManyFiles,       // the manifest or the commit plan would not fit its caps
	CommitFailed,       // a step of the commit failed and was undone: nothing changed (the text leaves that to the UI's own line)
	Interrupted,        // a step failed and could not be undone completely: recovery finishes it at the next start
};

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
//      DEPRECATED a confirmation line, both in the same dialog; AI_ASSISTED is only a chip on Detail and never asks. The confirmed flags
//      are copied into JobSpec::confirmedFlags. An app with neither flag installs straight away, with no dialog at all.
//   2. AFTER validation, from the install worker (AwaitingConfirmation, ConfirmRequest): top-level folders the shop's hint did not list,
//      and app folders that exist on the device and are not this app's ("Replace the existing <dir> folder?").
// Every dialog ends with the plain muted line "Installs to: SD card" / "Installs to: USB drive": no toggle (user decision 2026-11-25).
// Wording rules as in the rest of this file: nothing is called secure, verified or safe, and plain http is never mentioned.
inline constexpr uint32_t kFlagNand = 1u;       // WRITES_TO_NAND
inline constexpr uint32_t kFlagDeprecated = 2u; // DEPRECATED

// The flags of `app` that need a confirmation (kFlagNand | kFlagDeprecated); AI_ASSISTED is not one of them.
uint32_t confirmFlags(const AppEntry& app);

struct ConfirmText {
	std::string title;
	std::string message;     // muted paragraph ("" = none)
	std::string warning;     // paragraph in the warn colour ("" = none)
	std::string footnote;    // muted, last: "Installs to: SD card"
	std::string confirmLabel; // the second button; the first is always "Cancel", and it is the focused one
};
// `name` is the app's catalog name (cut for the title, never trusted for layout), `device` the apps device.
// `update`: the question is about an Update of an installed app (title "Update <name>?", button "Update").
ConfirmText flagConfirmText(uint32_t flags, const std::string& name, Device device, bool update = false);
// The post-validation question. `req` must not be empty. `device` names the card; `deviceIdText` ("sd" | "usb") is the prefix shown before
// ":/apps/<dir>". Folder names come from the archive (already validated), shown through shownName().
ConfirmText folderConfirmText(const ConfirmRequest& req, const std::string& name, Device device, const std::string& deviceIdText);
// "Installs to: SD card" / "Installs to: USB drive" ("Installs to: SD card or USB drive" without a device).
std::string installsToLine(Device device);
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

// The text for a failed download. `status` is HttpResult::status (used for HttpStatus). Cancelled -> "Cancelled." (the queue shows
// cancelled jobs as such and never displays it as an error). Never mentions the transport, TLS or checksums.
std::string downloadErrorText(HttpError e, int status = 0);

// True for the failures one automatic retry from zero may fix (the Increment 8 retry rule): NoNetwork, Dns, Connect, Timeout and a
// 5xx answer. Never Io, TooLarge, Redirects, Cancelled, 4xx or anything else.
bool isRetryable(HttpError e, int status);

} // namespace install
