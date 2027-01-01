// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Toasts.h"

#include <algorithm>
#include <vector>

#include "gfx/GlyphText.h"
#include "install/VersionLabel.h"

namespace toasts {

namespace {
const char* pastTense(Verb v) {
	switch (v) {
	case Verb::Installed: return "installed";
	case Verb::Updated: return "updated";
	case Verb::Deleted: return "deleted";
	default: return "";
	}
}
Verb verbFor(install::JobKind k) {
	switch (k) {
	case install::JobKind::Update: return Verb::Updated;
	case install::JobKind::Delete: return Verb::Deleted;
	default: return Verb::Installed; // Install and the dev Sleep job
	}
}

Sound soundFor(Tone t) { return t == Tone::Success ? Sound::Select : t == Tone::Failure ? Sound::Error : Sound::None; }
} // namespace

Toast resultToast(install::JobKind kind, bool failed, const std::string& name, const std::string& version, const std::string& device,
                  const std::string& slug, const std::string& dir, const std::string& replaced) {
	Toast t;
	t.verb = verbFor(kind);
	const std::string who = glyphtext::shownDir(!name.empty() ? name : !slug.empty() ? slug : "App");
	if (failed) {
		t.tone = Tone::Failure;
		t.failed = 1;
		t.title = who + " couldn't be " + pastTense(t.verb);
		t.detail = "see Downloads";
		return t;
	}
	t.tone = Tone::Success;
	t.ok = 1;
	t.title = who + " " + pastTense(t.verb);
	if (t.verb == Verb::Installed) t.detail = (device.empty() ? "sd" : device) + ":/apps" + (dir.empty() ? "" : "/" + glyphtext::shownDir(dir));
	else if (t.verb == Verb::Updated && !version.empty()) t.detail = install::versionLabel(version); // the same rule as the Update label
	// A Delete reports the app folder it left behind in `dir` (files the app saved were kept): say so, once, so "deleted" is not a surprise on the card.
	else if (t.verb == Verb::Deleted && !dir.empty()) t.detail = "Kept your files in " + (device.empty() ? std::string("sd") : device) + ":/apps/" + glyphtext::shownDir(dir);
	if (!replaced.empty() && (t.verb == Verb::Installed || t.verb == Verb::Updated)) t.detail = glyphtext::shownDir(replaced); // the replacement is the news
	return t;
}

Toast noticeToast(const std::string& title, const std::string& detail) {
	Toast t;
	t.tone = Tone::Info;
	t.verb = Verb::Notice;
	t.title = title;
	t.detail = detail;
	return t;
}

Toast summarize(const std::deque<Toast>& results) {
	Toast t;
	Verb okVerb = Verb::Notice, failVerb = Verb::Notice;
	bool okMixed = false, failMixed = false;
	for (const Toast& r : results) {
		t.ok += r.ok;
		t.failed += r.failed;
		// A Mixed summary being collapsed again stays mixed (its counts still say how many were ok and how many failed).
		const bool m = r.verb == Verb::Mixed;
		if (r.ok > 0) { if (okVerb == Verb::Notice) okVerb = r.verb; else if (okVerb != r.verb) okMixed = true; if (m) okMixed = true; }
		if (r.failed > 0) { if (failVerb == Verb::Notice) failVerb = r.verb; else if (failVerb != r.verb) failMixed = true; if (m) failMixed = true; }
	}
	t.detail = "see Downloads";
	if (t.failed == 0) {
		t.tone = Tone::Success;
		t.verb = okMixed ? Verb::Mixed : okVerb;
		t.title = std::to_string(t.ok) + " apps " + (okMixed ? "finished" : pastTense(okVerb));
	} else if (t.ok == 0) {
		t.tone = Tone::Failure;
		t.verb = failMixed ? Verb::Mixed : failVerb;
		t.title = std::to_string(t.failed) + " apps " + (failMixed ? "didn't finish" : std::string("couldn't be ") + pastTense(failVerb));
	} else {
		t.tone = Tone::Failure;
		t.verb = Verb::Mixed;
		t.title = std::to_string(t.ok) + " finished, " + std::to_string(t.failed) + " failed";
	}
	return t;
}

void Toasts::push(Toast t) {
	if (t.verb == Verb::Notice) {
		if (pending_.size() >= 2 * kMaxPending) return; // a notice is never merged and is rare; this only stops a runaway
		pending_.push_back(std::move(t));
		if (phase_ == Phase::Idle) t_ = 0;
		return;
	}
	pending_.push_back(std::move(t));
	if (phase_ == Phase::Idle) t_ = 0; // a new arrival restarts the settle wait of an idle model
	if (pending_.size() <= kMaxPending) return;
	// Too many waiting: every waiting result becomes one summary, in the place of the first of them. Notices keep their order.
	std::deque<Toast> results, out;
	size_t at = 0;
	bool placed = false;
	for (Toast& p : pending_) {
		if (p.verb == Verb::Notice) { out.push_back(std::move(p)); continue; }
		if (!placed) { at = out.size(); placed = true; }
		results.push_back(std::move(p));
	}
	out.insert(out.begin() + (std::ptrdiff_t)at, summarize(results));
	pending_ = std::move(out);
}

bool Toasts::addResult(install::JobId id, install::JobKind kind, bool failed, const std::string& name, const std::string& version,
                       const std::string& device, const std::string& slug, const std::string& dir, const std::string& replaced) {
	if (!seen_.insert(id).second) return false;
	if (seen_.size() > 512) seen_.erase(seen_.begin()); // ids only grow; the oldest can never come back
	push(resultToast(kind, failed, name, version, device, slug, dir, replaced));
	return true;
}

void Toasts::startNext() {
	cur_ = std::move(pending_.front());
	pending_.pop_front();
	phase_ = Phase::Showing;
	t_ = 0;
	waited_ = 0;
	sound_ = cur_.silent ? Sound::None : soundFor(cur_.tone);
	if (cur_.held && sound_ != Sound::None) {
		// One sound for everything that arrived under the dialog: this one speaks for the rest (a failure among them wins).
		for (Toast& p : pending_) {
			if (!p.held) continue;
			if (soundFor(p.tone) == Sound::Error) sound_ = Sound::Error;
			p.silent = true;
		}
	}
	shown_++;
}

void Toasts::update(float dt, bool paused, bool musicDialog) {
	if (musicDialog) {
		// What is queued on the frame it opens was there before it; only what turns up afterwards arrived under it.
		for (Toast& p : pending_) {
			if (!musicDialog_) p.early = true;
			else if (!p.early) p.held = true;
		}
	} else {
		if (musicDialog_) sinceDialog_ = 0; // it closed: its closing sound started on the last frame
		if (dt > 0) sinceDialog_ += dt;
	}
	musicDialog_ = musicDialog;
	if (paused || dt <= 0) return;
	switch (phase_) {
	case Phase::Idle:
		if (pending_.empty()) { t_ = 0; waited_ = 0; break; }
		t_ += dt;
		waited_ += dt;
		if (t_ >= kSettleSec || waited_ >= kSettleMaxSec) startNext();
		break;
	case Phase::Showing:
		t_ += dt;
		if (t_ >= kShowSec) { phase_ = Phase::Gap; t_ = 0; cur_ = Toast{}; }
		break;
	case Phase::Gap:
		t_ += dt;
		if (t_ >= kGapSec) {
			if (!pending_.empty()) startNext();
			else { phase_ = Phase::Idle; t_ = 0; waited_ = 0; }
		}
		break;
	}
}

float Toasts::presence() const {
	if (phase_ != Phase::Showing) return 0;
	return std::clamp(std::min(t_ / kInSec, (kShowSec - t_) / kOutSec), 0.0f, 1.0f);
}

Sound Toasts::takeSound() {
	if (sinceDialog_ < kSoundAfterDialogSec) return Sound::None; // still owed
	const Sound s = sound_;
	sound_ = Sound::None;
	return s;
}

void Toasts::clear() {
	pending_.clear();
	phase_ = Phase::Idle;
	t_ = 0;
	waited_ = 0;
	cur_ = Toast{};
	sound_ = Sound::None;
}

} // namespace toasts
