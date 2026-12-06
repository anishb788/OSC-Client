// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::ProgressText (M3 Increment 9): everything Detail's primary action area SAYS about an app's install, as pure functions of
// plain values (no SDL, no disk, no Ui), so the wording and the rounding are host-tested in install_test. DetailScreen copies the
// values it needs out of Jobs::snapshot() into a PrimaryInput each frame and draws the PrimaryView that comes back.
//
// QUANTISING. A new string appears only when something the user can see changed: the percentage by 1%, a size in MB by 0.1 MB (a size
// under 1 MB by 16 KB), the time left by 5 s (or by a minute). So the text cache in Text never fills with near-identical strings and
// the line does not flicker; at the Wii's download speed that is a few changes a second at most.
//
// WORDING RULES (the same as Messages.h): nothing here calls anything "secure", "verified", "safe" or a "tamper" check. Archives come
// over plain http; the checksum only catches a damaged or cut-off download, and the UI's word for the step is "Checking".
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "catalog/Catalog.h" // InstallRefusal
#include "install/AppsDevice.h"
#include "install/JobQueue.h" // JobState, Stage
#include "install/Jobs.h"     // JobSnapshot
#include "install/VersionLabel.h" // versionLabel

namespace install {

// done / total as 0..1, or -1 when the total is unknown (0). Clamped.
float fraction(uint64_t done, uint64_t total);
// "42%". Never "100%" before the work is complete (a fraction under 1 shows at most 99%); "" for an unknown fraction (< 0).
std::string percentChip(float fraction);
// "4.6 of 11.0 MB" (done is floored to 0.1 MB, the total rounded, and the done figure never shows more than the total); a total under
// 1 MB reads "340 of 800 KB"; an unknown total reads "4.6 MB so far".
std::string transferredText(uint64_t done, uint64_t total);
// "1st", "2nd", "3rd", "4th", "11th", "12th", "13th", "21st", "112th".
std::string ordinal(int n);
// "about 40 s left" (5 s steps below 55 s, "a few seconds left" under 10 s), "about 3 min left" (from 55 s on, so never "about 60 s"),
// "over an hour left"; "" for an unknown (negative) estimate.
std::string etaText(double seconds);

// A smoothed transfer rate, fed the bytes done once per frame. It samples at most every 500 ms, averages with weight 0.3 on the newest
// sample and gives no estimate before three samples (so about the first 1.5 s), so a stall or a burst at the start does not show a wild
// figure. Bytes going backwards (a retry from zero) start it over.
class RateEstimator {
public:
	void reset() { *this = RateEstimator(); }
	void sample(uint64_t done, uint32_t nowMs);
	// Seconds until `total`, or -1 when there is no usable rate yet (or the total is unknown or already reached).
	double etaSeconds(uint64_t done, uint64_t total) const;
	double bytesPerSecond() const { return rate_; }

private:
	bool started_ = false;
	uint32_t lastMs_ = 0;
	uint64_t lastDone_ = 0;
	double rate_ = 0;
	int samples_ = 0;
};

// What Detail's primary area shows for one app, from one frame's snapshot.
enum class PrimaryKind {
	Download,    // the blue Download pill
	CantInstall, // disabled capsule, the refusal reason in the caption
	Queued,      // "Queued · 2nd in line"
	Working,     // the progress capsule (downloading, checking, installing, finishing)
	Failed,      // the blue Try again pill (or disabled when the app left the catalog), the reason in the caption
	Update,      // the blue "Update to v<catalog version>" pill (Increment 11: the index says an update is available)
	Reinstall,   // the blue "Reinstall" pill (Increment 12, D2): only the user's own files are left in the app's folder after a partial Delete
	Checking,    // the disabled "Checking…" capsule while the apps device's first scan is out (no Download is offered meanwhile)
	Installed,   // the green status capsule "Installed · v<version>" (the index, or this session's history while the scan has not answered)
};

struct CaptionLine {
	// A "\n" is a hard line break (so "Nothing was changed" / "on your SD card." never leaves a lone "card." line).
	std::string text;
	bool warn = false;      // drawn in the warning colour (a failure's reason)
	bool optional = false;  // dropped, all of it, when the other lines leave no room for it (the caption is capped at kCaptionMaxLines)
};
// The most lines the caption under the capsule ever takes. Detail reserves exactly this much height, so what sits below it (the flag chips)
// never moves between states.
inline constexpr int kCaptionMaxLines = 5;

struct PrimaryView {
	PrimaryKind kind = PrimaryKind::Download;
	std::string label; // the capsule's text
	std::string chip;  // Working: "42%", or "" while indeterminate
	float fraction = -1; // Working: 0..1, -1 = indeterminate
	bool anyway = false; // Download: the label is "Download anyway" (not made for this console), which needs a smaller font
	bool enabled = true; // false: greyed, and A does nothing (Queued stays enabled: A opens the Downloads screen)
	std::vector<CaptionLine> caption; // under the capsule; the screen wraps it into at most kCaptionMaxLines lines
};

// This app's job in the line (running or queued), copied from a JobView.
struct ActiveJob {
	JobState state = JobState::Queued;
	Stage stage = Stage::Waiting;
	uint64_t done = 0, total = 0;
	bool inCommit = false;
	bool cancelling = false;
	bool isDelete = false;     // a Delete job (Increment 12): "Deleting…", not an install
	int position = -1;         // USER jobs only, 0 = the first (running or next); see JobView
	std::string aheadName;     // Queued: the user job directly ahead ("" when there is none or it is not known)
	double etaSeconds = -1;    // from a RateEstimator, -1 = unknown
};

struct PrimaryInput {
	InstallRefusal refusal = InstallRefusal::None;
	uint64_t archiveSize = 0, uncompressedSize = 0;
	Device device = Device::None;     // the apps device (captions say "SD card" or "USB drive")
	bool inCatalog = true;            // Try again re-resolves by slug; false -> disabled
	bool hasActive = false;
	ActiveJob active;
	// The latest Install/Update history entry of this app (a Delete entry does not count): none, Done, or Failed with its text.
	enum class Last { None, Done, Failed } last = Last::None;
	std::string lastError;
	bool lastCardMaybeChanged = false; // Failed: the card may not be settled (JobView::cardMaybeChanged)
	// What the InstalledIndex says about this app on the apps device (Increment 11): not installed (or the scan has not answered yet),
	// installed and current, or installed with a different catalog version.
	enum class Index { None, Current, UpdateAvailable, Leftover } index = Index::None;
	std::string installedVersion; // the version found on the card ("" = unknown)
	std::string catalogVersion;   // the catalog's version (the label of Update)
	std::string leftoverPath;     // Index::Leftover: "sd:/apps/WiiMC", where the user's files still are
	// The newest history entry of THIS app is a Failed Delete (Increment 12): its reason, shown under the Delete pill (the app is still installed).
	std::string deleteFailure;
	bool unsupportedConsole = false; // Increment 15: the catalog's platforms don't include this console: the Download pill reads "Download anyway" (the confirmation is App's)
	bool checking = false;        // the scan of the apps device is out and has not answered: the Download is replaced by a disabled "Checking…"
};

PrimaryView primaryView(const PrimaryInput& in);

// What Detail derives from one snapshot for one app, as plain values: the PrimaryInput (without the things only the screen knows:
// the device, the refusal and the time left), the id of the job in the line (0 = none) and the id of the Failed history entry
// "Try again" replaces (0 = none; set only when the app's latest Install/Update entry is that Failed one).
struct SnapshotPick {
	PrimaryInput in;
	JobId activeId = 0;
	JobId failedId = 0;
};
// The app's own user job in the line (Install, Update or Delete), else its newest Install/Update history entry (a Delete entry ends the search: the app
// was deleted since; a FAILED Delete leaves its reason in `in.deleteFailure`). `in.active.etaSeconds` stays -1 (the screen's RateEstimator fills it).
SnapshotPick pickFromSnapshot(const JobSnapshot& snap, const std::string& slug);

// "SD card" / "USB drive"; "SD card or USB drive" when there is no device.
std::string cardLabel(Device d);

// ---------------------------------------------------------------------------------------------------------------------------------
// Increment 13a: the top-bar Downloads capsule, from one snapshot (plain values, host-tested).
//   * `count` = running + queued USER jobs (JobSnapshot::active); the strip and the accent border show only while count > 0.
//   * `fraction` = the running job's own measure (jobFraction); < 0 = no measure (the strip sweeps), 0 while nothing runs yet.
//   * `failure` = a user job has Failed since the Downloads screen last showed the failures (`seenFailedUpTo` = the highest Failed id
//     it showed). Its badge is the warn colour: the count when jobs are in line, a "!" when nothing is.
// The badge is a glossy rounded square or capsule (Widgets), never a circle.
struct CapsuleState {
	bool active = false;
	float fraction = -1;
	int count = 0;
	bool failure = false;
	std::string badge; // "" = no badge; "3", "99+" or "!"
};
// done / total of one running job as the strip and the bars draw it: -1 = no measure (checking, committing, a short Delete), 0 = not started
// or waiting for the user's OK.
float jobFraction(const JobView& v);
CapsuleState capsuleState(const JobSnapshot& snap, JobId seenFailedUpTo);
// Increment 13b: the Refresh LoadingScreen's info chip, "<App> keeps downloading in the background", while the RUNNING user job is in its download
// stage (state Downloading); "" while it checks, extracts, installs, waits for an answer, or when nothing runs or only queued jobs are in line.
// A job with no name falls back to its slug, and a Delete or a job of no app to "A download".
std::string refreshChipText(const JobSnapshot& snap);
// The highest id of a Failed user job in the history (0 = none): what App remembers when Downloads is shown.
JobId newestFailedId(const JobSnapshot& snap);

// ---------------------------------------------------------------------------------------------------------------------------------
// Increment 13: the Downloads screen's rows. DownloadsScreen holds only job ids and the paging; every frame it asks buildDownloadRows() for
// the rows of the current snapshot and draws them (so a Refresh, a finished job or a removed one changes nothing it has to remember).
enum class DlSection { Now, UpNext, Finished };
enum class DlAction { None, Cancel, Remove, Retry };
enum class DlResult { None, Installed, Updated, Deleted, Failed };

struct DlRow {
	JobId id = 0;
	DlSection section = DlSection::Now;
	JobKind kind = JobKind::Install;
	std::string slug, name;   // name is display-safe (shownName)
	std::string status;       // second line, in `tone`
	std::string tail;         // Finished/Done: muted text after `status` on the same line
	enum class Tone { Muted, Ok, Warn } tone = Tone::Muted;
	float fraction = -1;      // Now: the bar (< 0 = sweeping)
	DlResult result = DlResult::None; // Finished
	DlAction action = DlAction::None;
	bool actionEnabled = true;
	std::string actionWhy;    // a disabled Cancel: why, shown when it is pressed ("" = pressing it does nothing at all)
	std::string note;         // Failed: "No longer in the catalog" / "Already in line" when Retry is disabled for that reason
	// Failed (user decision 2026-12-03): `status` reads "Failed: <summary>" on one line; a click on the row opens a dialog with the full `reason`.
	std::string summary;      // the one-line reason (Messages.h), never wraps
	std::string reason;       // the full text
	bool cardMaybeChanged = false;
	std::string device;       // "sd" | "usb" | ""
};
struct DlContext {
	std::function<bool(const std::string& slug)> inCatalog; // null = every slug resolves
	JobId etaJob = 0;
	double etaSeconds = -1;                                 // for the running job `etaJob`, from the screen's RateEstimator
};
// NOW (the running job, also one that is stopping), then UP NEXT (queued, in order), then FINISHED (the history, newest first). Internal jobs
// are never listed.
std::vector<DlRow> buildDownloadRows(const JobSnapshot& snap, const DlContext& ctx = {});
// The label of an action pill: "Cancel", "Remove", "Retry"; "" for None.
const char* dlActionLabel(DlAction a);
// The dialog a click on a Failed row opens: title "<App> couldn't be installed|updated|deleted", the full reason (never cut: the dialog wraps it) and, when
// the card was left alone (cardMaybeChanged false), "Nothing was changed on your SD card." as a second paragraph (not repeated for a Delete whose
// reason already says "Nothing was deleted."). `canRetry` = the row's Retry is enabled: the dialog then also offers "Try again".
struct FailureDialog {
	std::string title, message;
	bool canRetry = false;
};
FailureDialog failureDialog(const DlRow& row);
// A job of the same app already in the line (retrying a Failed row would queue a second one). Install / Update retries look at Install and Update jobs
// with that slug; a Delete retry at Delete jobs with that slug (or, with no slug, that folder).
bool retryAlreadyInLine(const JobSnapshot& snap, JobKind kind, const std::string& slug, const std::string& deleteDir);
// The newest Failed row among rows[first, last) (a drawn page): 0 when none. Downloads marks only these as seen (Increment 13 review L2).
// A Delete job (user job, queued or running) for this app or folder is in line: `slug` equals the job's slug (folded as the index does) or `dir` equals its
// deleteDir (foldKeyUnicode, as the index compares folders). Either may be "" (not used). Review 2026-12-05 M1.
bool deleteInLine(const JobSnapshot& snap, const std::string& slug, const std::string& dir);
JobId newestFailedInRange(const std::vector<DlRow>& rows, size_t first, size_t last);
// Cancel did not take (JobQueue::cancel returned false): what to tell the user. "" = nothing (the job is already finished or gone), otherwise the
// sentence for the "Can't cancel right now" dialog: already stopping, already finished, or the commit-phase text (cancelRefusedText).
std::string cancelRefusal(const JobQueue& q, JobId id, Device device);
// Where the D-pad focus goes on the Downloads screen, decided from plain flags (host-tested; Increment 13 review H1). `onTop` = the screen's layer is
// live (no dialog, no fade): while it is not, NOTHING changes, not even the memory of whether an action had focus.
struct DlFocusIn {
	bool onTop = true, pointerMode = false;
	bool anyActions = false;    // the page has at least one action item
	bool actionFocused = false; // one of the page's action items (or Clear finished) has focus now
	bool hadActionFocus = false; // ... had it last frame
	bool pendingFirst = false;  // Down moved to the next page: put focus on its first action
	// Coming back from a dialog (Increment 13 review round 2, L1): the id (a row, a pill, Back) that had focus while the layer was last live is
	// remembered, and put back when the layer is live again, if that item is still on the page. `focusedId` = the focused item's id this frame
	// (0 = none); `rememberedId` = the memory; `rememberedExists` = that id is among this frame's items; `wasOnTop` = onTop on the previous frame.
	uint64_t focusedId = 0, rememberedId = 0;
	bool rememberedExists = false, wasOnTop = true;
};
struct DlFocusOut {
	bool focusFirst = false;    // setFocus(first action, or Back when there is none)
	bool pendingFirst = false;  // the new memory
	bool hadActionFocus = false;
	bool restoreRemembered = false; // setFocus(rememberedId): the dialog that was over the screen is gone and the item is still there
	uint64_t rememberedId = 0;  // the new memory
	bool wasOnTop = true;       // the new memory
};
DlFocusOut downloadsFocus(const DlFocusIn& in);
// "1 downloading · 1 waiting", "2 waiting", "1 deleting", "Nothing downloading".
std::string downloadsSubtitle(const JobSnapshot& snap);
// Why a Cancel on a job that has entered its commit phase is refused (the dialog the disabled capsule opens).
std::string cancelRefusedText(JobKind kind, Device device);

} // namespace install
