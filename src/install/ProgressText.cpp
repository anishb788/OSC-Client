// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/ProgressText.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "install/Messages.h"

namespace install {

namespace {
constexpr uint64_t kMiB = 1024ull * 1024;
constexpr uint64_t kKiB = 1024ull;

std::string tenths(uint64_t t) { return std::to_string(t / 10) + "." + std::to_string(t % 10); }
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
	if (total == 0) return tenths(done * 10 / kMiB) + " MB so far";
	if (total < kMiB) {
		const uint64_t kb = std::min(done, total) / (16 * kKiB) * 16; // 16 KB steps
		return std::to_string(kb) + " of " + std::to_string((total + kKiB / 2) / kKiB) + " KB";
	}
	const uint64_t totalT = (total * 10 + kMiB / 2) / kMiB;
	const uint64_t doneT = std::min(done * 10 / kMiB, totalT);
	return tenths(doneT) + " of " + tenths(totalT) + " MB";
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
					j.aheadName = v.name;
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
	v.label = "Download";
	std::string cap = formatSize(in.archiveSize) + " download";
	if (in.device != Device::None) cap += " · " + formatSize(in.uncompressedSize) + " on " + cardLabel(in.device);
	v.caption.push_back({cap});
	return v;
}

} // namespace install
