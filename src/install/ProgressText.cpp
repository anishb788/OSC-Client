// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/ProgressText.h"

#include "gfx/GlyphText.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/I18n.h"
#include "install/Messages.h"
#include "install/Rules.h" // foldKey, foldKeyUnicode

namespace install {

namespace {
constexpr uint64_t kMiB = 1024ull * 1024;
constexpr uint64_t kKiB = 1024ull;

std::string tenths(uint64_t t) { return i18n::localDecimal(std::to_string(t / 10) + "." + std::to_string(t % 10)); }
} // namespace

float fraction(uint64_t done, uint64_t total) {
	if (total == 0) return -1.0f;
	if (done >= total) return 1.0f;
	return (float)((double)done / (double)total);
}

std::string percentChip(float f) {
	if (f < 0) return {};
	int pct = (int)std::floor(std::min(1.0f, f) * 100.0f);
	if (f < 1.0f) pct = std::min(pct, 99);
	return std::to_string(pct) + "%";
}

std::string transferredText(uint64_t done, uint64_t total) {
	if (total == 0) return trf("progress.mb_so_far", {tenths(done * 10 / kMiB)});
	if (total < kMiB) {
		const uint64_t kb = std::min(done, total) / (16 * kKiB) * 16; // 16 KB steps
		return trf("progress.of_kb", {std::to_string(kb), std::to_string((total + kKiB / 2) / kKiB)});
	}
	const uint64_t totalT = (total * 10 + kMiB / 2) / kMiB;
	const uint64_t doneT = std::min(done * 10 / kMiB, totalT);
	return trf("progress.of_mb", {tenths(doneT), tenths(totalT)});
}

std::string ordinal(int n) {
	const int a = n < 0 ? -n : n;
	const char* suffix = "th";
	if (a % 100 < 11 || a % 100 > 13) {
		switch (a % 10) {
		case 1: suffix = "st"; break;
		case 2: suffix = "nd"; break;
		case 3: suffix = "rd"; break;
		default: break;
		}
	}
	return std::to_string(n) + suffix;
}

std::string etaText(double s) {
	if (!(s >= 0)) return {};
	if (s < 10) return "a few seconds left";
	if (s < 55) return "about " + std::to_string((int)(std::ceil(s / 5.0) * 5)) + " s left";
	if (s < 3600) return "about " + std::to_string((int)std::ceil(s / 60.0)) + " min left";
	return "over an hour left";
}

void RateEstimator::sample(uint64_t done, uint32_t nowMs) {
	if (!started_ || done < lastDone_) {
		reset();
		started_ = true;
		lastMs_ = nowMs;
		lastDone_ = done;
		return;
	}
	const uint32_t dt = nowMs - lastMs_;
	if (dt < 500) return;
	const double inst = (double)(done - lastDone_) * 1000.0 / dt;
	rate_ = samples_ == 0 ? inst : rate_ * 0.7 + inst * 0.3;
	samples_++;
	lastMs_ = nowMs;
	lastDone_ = done;
}

double RateEstimator::etaSeconds(uint64_t done, uint64_t total) const {
	if (samples_ < 3 || rate_ < 1.0 || total == 0 || done >= total) return -1;
	return (double)(total - done) / rate_;
}

std::string cardLabel(Device d) {
	switch (d) {
	case Device::Sd: return "SD card";
	case Device::Usb: return "USB drive";
	case Device::None: break;
	}
	return "SD card or USB drive";
}

SnapshotPick pickFromSnapshot(const JobSnapshot& snap, const std::string& slug) {
	SnapshotPick p;
	PrimaryInput& in = p.in;
	const JobView* active = nullptr;
	for (const JobView& v : snap.line)
		if (!v.internal && v.slug == slug) {
			active = &v;
			break;
		}
	if (active) {
		in.hasActive = true;
		p.activeId = active->id;
		ActiveJob& j = in.active;
		j.state = active->state;
		j.stage = active->stageId;
		j.done = active->done;
		j.total = active->total;
		j.inCommit = active->inCommit;
		j.cancelling = active->cancelling;
		j.isDelete = active->kind == JobKind::Delete;
		j.position = active->position;
		if (active->position > 0)
			for (const JobView& v : snap.line)
				if (!v.internal && v.position == active->position - 1) {
					j.aheadName = glyphtext::shownDir(v.name);
					break;
				}
		return p;
	}
	for (const JobView& v : snap.history) { // newest first
		if (v.slug != slug) continue;
		if (v.kind == JobKind::Delete) { // the app was deleted since (nothing to show about its install), or the delete failed (the app is still there)
			if (v.state == JobState::Failed) in.deleteFailure = v.error.empty() ? std::string("Something went wrong.") : v.error;
			break;
		}
		if (v.state == JobState::Done) in.last = PrimaryInput::Last::Done;
		else if (v.state == JobState::Failed) {
			in.last = PrimaryInput::Last::Failed;
			in.lastError = v.error;
			in.lastCardMaybeChanged = v.cardMaybeChanged;
			p.failedId = v.id;
		}
		break;
	}
	return p;
}

namespace {
// "Please don't turn off your console or remove the SD card".
std::string keepPoweredText(Device d) { return "Please don't turn off your console or remove the " + cardLabel(d); }

PrimaryView workingView(const PrimaryInput& in, const ActiveJob& a) {
	PrimaryView v;
	v.kind = PrimaryKind::Working;
	v.fraction = -1;
	if (a.cancelling) {
		v.label = "Cancelling…";
		// While bytes are still coming in (or being checked) the download is what stops; later steps just finish what they are doing.
		const bool fetching = a.state == JobState::Downloading || a.state == JobState::Verifying || a.stage == Stage::Downloading ||
		                      a.stage == Stage::Verifying || a.stage == Stage::Checking;
		v.caption.push_back({fetching ? "Stopping the download" : "Stopping…"});
		return v;
	}
	if (a.isDelete) {
		// Deleting has no download or check: one removal after another (a whole folder is ONE step, so a total of 2 or less has no useful bar).
		v.label = "Deleting…";
		v.fraction = a.total > 2 ? fraction(a.done, a.total) : -1;
		v.chip = percentChip(v.fraction);
		v.caption.push_back({keepPoweredText(in.device)});
		return v;
	}
	switch (a.state) {
	case JobState::Downloading: {
		v.label = "Downloading…";
		v.fraction = fraction(a.done, a.total);
		std::string l1 = transferredText(a.done, a.total);
		const std::string eta = etaText(a.etaSeconds);
		if (!eta.empty()) l1 += " · " + eta;
		v.caption.push_back({l1});
		v.caption.push_back({"Keep browsing, it carries on"});
		break;
	}
	case JobState::Verifying:
		v.label = "Checking…";
		v.caption.push_back({"Checking the download"});
		v.caption.push_back({"Keep browsing, it carries on"});
		break;
	case JobState::Finalizing:
		v.label = "Finishing…";
		v.caption.push_back({keepPoweredText(in.device)});
		break;
	case JobState::AwaitingConfirmation:
		v.label = "Waiting for your OK"; // the question is on screen (App raises it); Downloads uses the same words (stageLabel)
		v.fraction = 0;                  // an empty, still capsule: nothing is moving, the user is the one being waited for
		v.caption.push_back({"Nothing has been added yet"});
		break;
	case JobState::Installing:
	default:
		if (a.stage == Stage::Waiting || a.stage == Stage::Checking) {
			v.label = "Starting…";
			v.caption.push_back({"Keep browsing, it carries on"});
			break;
		}
		v.label = "Installing…";
		// Follows the extraction; the commit step has no measure of its own.
		if (a.stage != Stage::Committing) v.fraction = fraction(a.done, a.total);
		v.caption.push_back({keepPoweredText(in.device)});
		break;
	}
	v.chip = a.state == JobState::AwaitingConfirmation ? std::string() : percentChip(v.fraction);
	return v;
}
} // namespace

PrimaryView primaryView(const PrimaryInput& in) {
	PrimaryView v;
	if (in.hasActive) {
		const ActiveJob& a = in.active;
		if (a.state == JobState::Queued && !a.cancelling) {
			v.kind = PrimaryKind::Queued;
			v.label = a.position >= 0 ? "Queued · " + ordinal(a.position + 1) + " in line" : "Queued";
			if (a.isDelete) v.caption.push_back({a.aheadName.empty() ? "Deleting soon" : "Deletes after " + a.aheadName});
			else v.caption.push_back({a.aheadName.empty() ? "Starts soon" : "Starts after " + a.aheadName});
			return v;
		}
		return workingView(in, a);
	}
	// Installed and current: the app stays "Installed" even if the shop could not install it again today.
	if (in.index == PrimaryInput::Index::Current && in.last != PrimaryInput::Last::Failed) {
		v.kind = PrimaryKind::Installed;
		const std::string ver = versionLabel(in.installedVersion);
		v.label = ver.empty() ? "Installed" : "Installed · " + ver;
		v.enabled = false;
		v.caption.push_back({"On your " + cardLabel(in.device)});
		return v;
	}
	if (in.refusal != InstallRefusal::None) {
		v.kind = PrimaryKind::CantInstall;
		v.label = "Can't be installed";
		v.enabled = false;
		v.caption.push_back({refusalText(in.refusal, in.archiveSize)});
		return v;
	}
	if (in.last == PrimaryInput::Last::Failed) {
		v.kind = PrimaryKind::Failed;
		v.label = "Try again";
		v.enabled = in.inCatalog;
		v.caption.push_back({in.lastError.empty() ? std::string("Something went wrong.") : in.lastError, true});
		if (!in.inCatalog) v.caption.push_back({"No longer in the catalog"});
		else if (!in.lastCardMaybeChanged) {
			// Optional: a long reason takes the room. Not for a failure that may have left the card unsettled (Increment 8a review).
			CaptionLine l{"Nothing was changed\non your " + cardLabel(in.device) + ".", false, true};
			v.caption.push_back(std::move(l));
		}
		return v;
	}
	if (in.index == PrimaryInput::Index::UpdateAvailable) {
		const std::string cat = versionLabel(in.catalogVersion), had = versionLabel(in.installedVersion);
		v.kind = PrimaryKind::Update;
		v.label = cat.empty() ? "Update" : "Update to " + cat;
		v.caption.push_back({(had.empty() ? std::string("Installed version unknown") : had + " installed") + " · " + formatSize(in.archiveSize) + " download"});
		return v;
	}
	if (in.index == PrimaryInput::Index::Leftover) { // a partial Delete kept the user's files: the app is not installed, Reinstall puts it back over them
		v.kind = PrimaryKind::Reinstall;
		v.label = "Reinstall";
		v.caption.push_back({"Your files are still in " + in.leftoverPath});
		return v;
	}
	if (in.last == PrimaryInput::Last::Done) { // the scan has not answered (yet): this session's own install
		v.kind = PrimaryKind::Installed;
		v.label = "Installed";
		v.enabled = false;
		v.caption.push_back({"On your " + cardLabel(in.device)});
		return v;
	}
	if (in.checking) { // the installed-apps scan is out: do not offer a Download that might be an Update
		v.kind = PrimaryKind::Checking;
		v.label = "Checking…";
		v.enabled = false;
		v.caption.push_back({"Looking at your " + cardLabel(in.device)});
		return v;
	}
	v.kind = PrimaryKind::Download;
	v.anyway = in.unsupportedConsole;
	v.label = v.anyway ? "Download anyway" : "Download";
	std::string cap = formatSize(in.archiveSize) + " download";
	if (in.device != Device::None) cap += " · " + formatSize(in.uncompressedSize) + " on " + cardLabel(in.device);
	v.caption.push_back({cap});
	return v;
}

// ---- Increment 13b: the Refresh LoadingScreen's info chip ----

std::string refreshChipText(const JobSnapshot& snap) {
	for (const JobView& v : snap.line) {
		if (v.internal || v.state != JobState::Downloading) continue;
		const std::string n = shownName(v.name.empty() ? v.slug : v.name);
		return (n.empty() ? std::string("A download") : n) + " keeps downloading in the background";
	}
	return {};
}

// ---- Increment 13a: the top-bar capsule ----

float jobFraction(const JobView& v) {
	if (v.state == JobState::Queued) return 0;
	if (v.state == JobState::AwaitingConfirmation || v.stageId == Stage::Confirming) return 0;
	if (v.cancelling || v.inCommit) return -1;
	if (v.kind == JobKind::Delete) return v.total > 2 ? fraction(v.done, v.total) : -1;
	switch (v.state) {
	case JobState::Downloading: return fraction(v.done, v.total);
	case JobState::Verifying:
	case JobState::Finalizing: return -1;
	default: break;
	}
	if (v.stageId == Stage::Extracting) return fraction(v.done, v.total);
	if (v.stageId == Stage::Sleeping) return fraction(v.done, v.total);
	return -1;
}

JobId newestFailedId(const JobSnapshot& snap) {
	JobId m = 0;
	for (const JobView& v : snap.history)
		if (!v.internal && v.state == JobState::Failed) m = std::max(m, v.id);
	return m;
}

CapsuleState capsuleState(const JobSnapshot& snap, JobId seenFailedUpTo) {
	CapsuleState c;
	c.count = (int)snap.active;
	c.active = c.count > 0;
	c.failure = newestFailedId(snap) > seenFailedUpTo;
	if (c.active) {
		c.fraction = 0; // jobs in line, none started: an empty strip
		for (const JobView& v : snap.line)
			if (!v.internal && v.state != JobState::Queued) {
				c.fraction = jobFraction(v);
				break;
			}
	}
	if (c.count > 0) c.badge = c.count > 99 ? "99+" : std::to_string(c.count);
	else if (c.failure) c.badge = "!";
	return c;
}

// ---- Increment 13: the Downloads rows ----

std::string cancelRefusedText(JobKind kind, Device device) {
	const std::string card = cardLabel(device);
	if (kind == JobKind::Delete)
		return "OpenShop is already removing files from your " + card + ". It can't stop in the middle, so it finishes first. Please don't turn off your console.";
	return "OpenShop is already writing to your " + card + ". It can't stop in the middle without leaving things half done, so it finishes first. Please don't turn off your console.";
}

namespace {
bool isDeleteKind(JobKind k) { return k == JobKind::Delete; }

std::string withChip(std::string s, float f) {
	const std::string chip = percentChip(f);
	return chip.empty() ? s : s + " · " + chip;
}

void nowRow(DlRow& r, const JobView& v, const DlContext& ctx, Device dev) {
	r.action = DlAction::Cancel;
	r.fraction = jobFraction(v);
	const bool confirming = v.state == JobState::AwaitingConfirmation || v.stageId == Stage::Confirming;
	if (v.cancelling) {
		r.status = "Cancelling…";
		r.actionEnabled = false;
		r.actionWhy = "It's already stopping."; // pressing the greyed Cancel says so (Increment 13 review M2)
		return;
	}
	if (confirming) {
		r.status = "Waiting for your OK"; // the same words as Detail's capsule; Cancel is the ordinary cancel() path
		return;
	}
	if (v.inCommit || v.state == JobState::Finalizing) {
		r.status = isDeleteKind(v.kind) ? "Deleting… don't turn off your console" : "Finishing… don't turn off your console";
		r.tone = DlRow::Tone::Warn; // orange: the one thing the user must not do (review L1)
		r.actionEnabled = false; // "cannot be cancelled now": pressing it says why
		r.actionWhy = cancelRefusedText(v.kind, dev);
		return;
	}
	if (isDeleteKind(v.kind)) {
		r.status = withChip("Deleting…", r.fraction);
		return;
	}
	switch (v.state) {
	case JobState::Downloading: {
		std::string s = withChip(transferredText(v.done, v.total), r.fraction);
		if (v.id == ctx.etaJob) {
			const std::string eta = etaText(ctx.etaSeconds);
			if (!eta.empty()) s += " · " + eta;
		}
		r.status = s;
		return;
	}
	case JobState::Verifying: r.status = "Checking the download…"; return;
	default: break;
	}
	if (v.stageId == Stage::Waiting || v.stageId == Stage::Checking) r.status = "Starting…";
	else if (v.stageId == Stage::Extracting) r.status = withChip("Installing", r.fraction);
	else if (v.stageId == Stage::Sleeping) r.status = withChip("Working", r.fraction);
	else r.status = withChip(std::string(v.stage) + "…", r.fraction);
}

std::string lowerFirst(std::string s) {
	if (!s.empty() && s[0] >= 'A' && s[0] <= 'Z') s[0] = static_cast<char>(s[0] - 'A' + 'a');
	return s;
}

void finishedRow(DlRow& r, const JobView& v, const DlContext& ctx, const JobSnapshot& snap) {
	const std::string where = std::string(v.device.empty() ? "sd" : v.device) + ":/apps/";
	if (v.state == JobState::Done) {
		r.tone = DlRow::Tone::Ok;
		if (v.kind == JobKind::Delete) {
			r.result = DlResult::Deleted;
			r.status = "Deleted";
			if (!v.dir.empty()) r.tail = "your own files are still in " + where + glyphtext::shownDir(v.dir);
		} else if (v.kind == JobKind::Update) {
			r.result = DlResult::Updated;
			r.status = "Updated";
			const std::string ver = versionLabel(v.version);
			if (!ver.empty()) r.tail = "to " + ver;
			if (!v.replaced.empty()) r.tail = (r.tail.empty() ? "" : r.tail + ", ") + lowerFirst(replacedLine(v.replaced));
		} else {
			r.result = DlResult::Installed;
			r.status = "Installed";
			if (!v.dir.empty()) r.tail = where + glyphtext::shownDir(v.dir);
			if (!v.replaced.empty()) r.tail = (r.tail.empty() ? "" : r.tail + ", ") + lowerFirst(replacedLine(v.replaced)); // "Replaced " is 9 characters
		}
		return;
	}
	r.result = DlResult::Failed;
	r.tone = DlRow::Tone::Warn;
	r.summary = v.summary.empty() ? std::string(kSummaryGeneric) : v.summary;
	r.reason = v.error.empty() ? std::string("Something went wrong.") : v.error;
	r.cardMaybeChanged = v.cardMaybeChanged;
	r.device = v.device;
	r.status = "Failed: " + r.summary;
	r.action = DlAction::Retry;
	const bool resolvable = v.kind == JobKind::Delete ? true : !v.slug.empty() && (!ctx.inCatalog || ctx.inCatalog(v.slug));
	const bool inLine = retryAlreadyInLine(snap, v.kind, v.slug, v.deleteDir);
	r.actionEnabled = resolvable && !inLine;
	if (!resolvable) r.note = "No longer in the catalog";
	else if (inLine) r.note = "Already in line";
}
} // namespace

std::vector<DlRow> buildDownloadRows(const JobSnapshot& snap, const DlContext& ctx) {
	std::vector<DlRow> rows;
	auto base = [&](const JobView& v, DlSection sec) {
		DlRow r;
		r.id = v.id;
		r.section = sec;
		r.kind = v.kind;
		r.slug = v.slug;
		r.name = shownName(v.name.empty() ? v.slug : v.name);
		return r;
	};
	auto dev = [](const JobView& v) { return parseDeviceId(v.device).value_or(Device::None); };
	for (const JobView& v : snap.line) // running first, then queued
		if (!v.internal && v.state != JobState::Queued) {
			DlRow r = base(v, DlSection::Now);
			nowRow(r, v, ctx, dev(v));
			rows.push_back(std::move(r));
		}
	for (const JobView& v : snap.line)
		if (!v.internal && v.state == JobState::Queued) {
			DlRow r = base(v, DlSection::UpNext);
			r.action = DlAction::Remove;
			r.status = isDeleteKind(v.kind) ? "Waiting to delete"
			           : v.archiveSize ? formatSize(v.archiveSize) + " · waiting" : std::string("Waiting");
			rows.push_back(std::move(r));
		}
	for (const JobView& v : snap.history)
		if (!v.internal && (v.state == JobState::Done || v.state == JobState::Failed)) {
			DlRow r = base(v, DlSection::Finished);
			finishedRow(r, v, ctx, snap);
			rows.push_back(std::move(r));
		}
	return rows;
}

const char* dlActionLabel(DlAction a) {
	switch (a) {
	case DlAction::Cancel: return "Cancel";
	case DlAction::Remove: return "Remove";
	case DlAction::Retry: return "Retry";
	case DlAction::None: break;
	}
	return "";
}

namespace {
// `s` cut to `limit` bytes on a character boundary, "..." appended when cut.
std::string cutName(const std::string& s, size_t limit) {
	if (s.size() <= limit) return s;
	size_t cut = limit - 3;
	while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;
	return s.substr(0, cut) + "...";
}
} // namespace

FailureDialog failureDialog(const DlRow& row) {
	FailureDialog d;
	const char* what = row.kind == JobKind::Delete ? "deleted" : row.kind == JobKind::Update ? "updated" : "installed";
	d.title = cutName(row.name, 24) + " couldn't be " + what;
	d.message = row.reason.empty() ? std::string("Something went wrong.") : row.reason;
	const bool saysNothingDeleted = row.kind == JobKind::Delete && row.reason.find("Nothing was deleted") != std::string::npos;
	if (!row.cardMaybeChanged && !saysNothingDeleted)
		d.message += "\n\nNothing was changed on your " + cardLabel(parseDeviceId(row.device).value_or(Device::None)) + ".";
	d.canRetry = row.action == DlAction::Retry && row.actionEnabled;
	return d;
}

bool retryAlreadyInLine(const JobSnapshot& snap, JobKind kind, const std::string& slug, const std::string& deleteDir) {
	const bool del = kind == JobKind::Delete;
	for (const JobView& v : snap.line) {
		if (v.internal) continue;
		if (del) {
			if (v.kind != JobKind::Delete) continue;
			if (!slug.empty() ? v.slug == slug : (!deleteDir.empty() && v.deleteDir == deleteDir)) return true;
		} else if ((v.kind == JobKind::Install || v.kind == JobKind::Update) && !slug.empty() && v.slug == slug) {
			return true;
		}
	}
	return false;
}

bool deleteInLine(const JobSnapshot& snap, const std::string& slug, const std::string& dir) {
	const std::string slugKey = foldKey(slug), dirKey = foldKeyUnicode(dir);
	for (const JobView& v : snap.line) {
		if (v.internal || v.kind != JobKind::Delete) continue;
		if (!slug.empty() && !v.slug.empty() && foldKey(v.slug) == slugKey) return true;
		if (!dir.empty() && !v.deleteDir.empty() && foldKeyUnicode(v.deleteDir) == dirKey) return true;
	}
	return false;
}

JobId newestFailedInRange(const std::vector<DlRow>& rows, size_t first, size_t last) {
	JobId m = 0;
	for (size_t i = first; i < last && i < rows.size(); i++)
		if (rows[i].result == DlResult::Failed) m = std::max(m, rows[i].id);
	return m;
}

std::string cancelRefusal(const JobQueue& q, JobId id, Device device) {
	const JobEntry* e = q.find(id);
	if (!e) return {}; // gone
	if (e->state == JobState::Done || e->state == JobState::Failed) return {}; // already in the history: nothing to say
	if (e->state == JobState::Cancelled) return "It's already stopping.";
	if (e->running && e->cell && e->cell->finished()) return "It has already finished."; // the runner returned; the result is on its way
	return cancelRefusedText(e->kind, device);
}

DlFocusOut downloadsFocus(const DlFocusIn& in) {
	DlFocusOut o;
	o.pendingFirst = in.pendingFirst;
	o.hadActionFocus = in.hadActionFocus;
	o.rememberedId = in.rememberedId;
	o.wasOnTop = in.onTop;
	if (!in.onTop) return o; // a dialog or a fade is up: it owns the focus; remember nothing new (the focus id in the memory is the one from before it opened)
	if (!in.wasOnTop && in.rememberedId != 0 && in.rememberedExists && !in.pointerMode) {
		// The layer is live again after a dialog: the item that had focus gets it back (else the first-action rule below takes over).
		o.restoreRemembered = true;
		o.pendingFirst = false;
		o.hadActionFocus = in.hadActionFocus;
		return o;
	}
	o.rememberedId = in.focusedId;
	if (in.pendingFirst) {
		o.focusFirst = in.anyActions;
		o.pendingFirst = false;
	} else if (!in.actionFocused && in.hadActionFocus && !in.pointerMode) {
		o.focusFirst = true; // the focused action vanished (a Cancel, a Remove, Clear finished)
	}
	o.hadActionFocus = in.actionFocused;
	return o;
}

std::string downloadsSubtitle(const JobSnapshot& snap) {
	int working = 0, deleting = 0, waiting = 0;
	for (const JobView& v : snap.line) {
		if (v.internal) continue;
		if (v.state == JobState::Queued) waiting++;
		else if (isDeleteKind(v.kind)) deleting++;
		else working++;
	}
	std::string s;
	auto add = [&](int n, const char* what) {
		if (n <= 0) return;
		if (!s.empty()) s += " · ";
		s += std::to_string(n) + " " + what;
	};
	add(working, "downloading");
	add(deleting, "deleting");
	add(waiting, "waiting");
	return s.empty() ? std::string("Nothing downloading") : s;
}

} // namespace install
