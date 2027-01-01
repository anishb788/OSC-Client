// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/JobQueue.h"

#include "gfx/GlyphText.h"

#include <algorithm>

namespace install {

std::string replacedLine(const std::vector<ReplaceTarget>& replaced) {
	auto nm = [](const ReplaceTarget& r) {
		std::string s = glyphtext::shownDir(r.name.empty() ? r.slug : r.name);
		for (char& ch : s)
			if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f) ch = '?';
		if (s.size() > 24) {
			size_t cut = 21;
			while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;
			s = s.substr(0, cut) + "...";
		}
		return s;
	};
	if (replaced.empty()) return {};
	if (replaced.size() == 1) return "Replaced " + nm(replaced[0]);
	if (replaced.size() == 2) return "Replaced " + nm(replaced[0]) + " and " + nm(replaced[1]);
	return "Replaced " + std::to_string(replaced.size()) + " apps";
}

const char* kindName(JobKind k) {
	switch (k) {
	case JobKind::Install: return "Install";
	case JobKind::Update: return "Update";
	case JobKind::Delete: return "Delete";
	case JobKind::Cleanup: return "Cleanup";
	case JobKind::Scan: return "Scan";
	case JobKind::Sleep: return "Sleep";
	}
	return "?";
}

const char* stateName(JobState s) {
	switch (s) {
	case JobState::Queued: return "Queued";
	case JobState::Downloading: return "Downloading";
	case JobState::Verifying: return "Verifying";
	case JobState::Installing: return "Installing";
	case JobState::AwaitingConfirmation: return "AwaitingConfirmation";
	case JobState::Finalizing: return "Finalizing";
	case JobState::Done: return "Done";
	case JobState::Failed: return "Failed";
	case JobState::Cancelled: return "Cancelled";
	}
	return "?";
}

const char* stageLabel(Stage s) {
	switch (s) {
	case Stage::Waiting: return "Starting";
	case Stage::Checking: return "Checking";
	case Stage::Downloading: return "Downloading";
	case Stage::Verifying: return "Checking the download";
	case Stage::Extracting: return "Unpacking";
	case Stage::Committing: return "Installing";
	case Stage::Finalizing: return "Finishing";
	case Stage::Confirming: return "Waiting for your OK";
	case Stage::Cleaning: return "Cleaning up";
	case Stage::Scanning: return "Checking installed apps";
	case Stage::Sleeping: return "Working";
	case Stage::Deleting: return "Deleting";
	}
	return "?";
}

JobState stateForStage(Stage s) {
	switch (s) {
	case Stage::Downloading: return JobState::Downloading;
	case Stage::Verifying: return JobState::Verifying;
	case Stage::Finalizing: return JobState::Finalizing;
	case Stage::Confirming: return JobState::AwaitingConfirmation;
	case Stage::Waiting:
	case Stage::Checking:
	case Stage::Extracting:
	case Stage::Committing:
	case Stage::Cleaning:
	case Stage::Scanning:
	case Stage::Sleeping:
	case Stage::Deleting: return JobState::Installing;
	}
	return JobState::Installing;
}

JobId JobQueue::add(JobKind kind, JobSpec spec) {
	JobEntry e;
	e.id = nextId_++;
	if (nextId_ == 0) nextId_ = 1; // wrap (never reached in practice)
	e.kind = kind;
	e.spec = std::move(spec);
	e.cell = std::make_shared<ProgressCell>();
	line_.push_back(std::move(e));
	return line_.back().id;
}

const JobEntry* JobQueue::running() const {
	for (const JobEntry& e : line_)
		if (e.running) return &e;
	return nullptr;
}

const JobEntry* JobQueue::nextToStart() const {
	if (line_.empty() || running()) return nullptr;
	const JobEntry& h = line_.front();
	return h.state == JobState::Queued ? &h : nullptr;
}

bool JobQueue::markStarted(JobId id) {
	const JobEntry* n = nextToStart();
	if (!n || n->id != id) return false;
	JobEntry& e = line_.front();
	e.running = true;
	e.stage = Stage::Waiting;
	e.state = stateForStage(Stage::Waiting);
	return true;
}

void JobQueue::syncRunning() {
	for (JobEntry& e : line_) {
		if (!e.running) continue;
		e.stage = e.cell->stage(); // read once: the worker may move on at any moment, so state and the shown stage must come from the same read
		if (e.state != JobState::Cancelled) e.state = stateForStage(e.stage);
	}
}

void JobQueue::pushHistory(JobEntry e) {
	e.running = false;
	history_.push_front(std::move(e));
	while (history_.size() > kHistoryMax) history_.pop_back();
}

bool JobQueue::finish(JobId id, JobState outcome, const std::string& error, bool cardMaybeChanged, const std::string& dir,
                      const std::string& summary, const std::string& version, uint64_t archiveSize, const std::vector<ReplaceTarget>& replaced) {
	auto it = std::find_if(line_.begin(), line_.end(), [id](const JobEntry& e) { return e.id == id; });
	if (it == line_.end()) return false;
	JobEntry e = std::move(*it);
	line_.erase(it);
	if (e.state == JobState::Cancelled) outcome = JobState::Cancelled; // cancelled while running: stays cancelled
	if (outcome != JobState::Done && outcome != JobState::Failed) outcome = JobState::Cancelled;
	e.state = outcome;
	e.error = outcome == JobState::Failed ? error : std::string();
	e.summary = outcome == JobState::Failed ? summary : std::string();
	e.cardMaybeChanged = outcome == JobState::Failed && cardMaybeChanged;
	e.dir = outcome == JobState::Done ? dir : std::string();
	e.replaced = outcome == JobState::Done ? replaced : std::vector<ReplaceTarget>();
	if (outcome == JobState::Done) { // a stale-catalog refresh: what was installed is what the shop said at that moment (TaskOutcome::version)
		if (!version.empty()) e.spec.version = version;
		if (archiveSize != 0) e.spec.archiveSize = archiveSize;
	}
	if (outcome == JobState::Done && e.kind == JobKind::Delete) {
		// A later Delete of the same app that succeeded makes the earlier failure's row stale.
		history_.erase(std::remove_if(history_.begin(), history_.end(),
		                              [&e](const JobEntry& h) {
			                              if (h.kind != JobKind::Delete || h.state != JobState::Failed) return false;
			                              if (!e.spec.slug.empty() || !h.spec.slug.empty()) return !e.spec.slug.empty() && h.spec.slug == e.spec.slug;
			                              return !e.spec.deleteDir.empty() && h.spec.deleteDir == e.spec.deleteDir;
		                              }),
		               history_.end());
	}
	if (outcome != JobState::Cancelled && !isInternal(e.kind)) pushHistory(std::move(e));
	return true;
}

bool JobQueue::cancel(JobId id) {
	auto it = std::find_if(line_.begin(), line_.end(), [id](const JobEntry& e) { return e.id == id; });
	if (it == line_.end()) return false;
	if (!it->running) {
		line_.erase(it);
		return true;
	}
	if (it->state == JobState::Cancelled) return false;
	if (!it->cell->requestCancel()) return false; // committing, or its runner has already returned
	it->state = JobState::Cancelled;
	return true;
}

bool JobQueue::cancelAll() {
	bool stuck = false;
	for (auto it = line_.begin(); it != line_.end();) {
		if (!it->running) {
			it = line_.erase(it);
			continue;
		}
		if (it->state != JobState::Cancelled) {
			if (it->cell->requestCancel()) it->state = JobState::Cancelled;
			else stuck = true;
		}
		++it;
	}
	return stuck;
}

bool JobQueue::remove(JobId id) {
	auto it = std::find_if(line_.begin(), line_.end(), [id](const JobEntry& e) { return e.id == id; });
	if (it != line_.end()) {
		if (it->running) return false;
		line_.erase(it);
		return true;
	}
	auto h = std::find_if(history_.begin(), history_.end(), [id](const JobEntry& e) { return e.id == id; });
	if (h == history_.end()) return false;
	history_.erase(h);
	return true;
}

JobId JobQueue::retry(JobId id, JobSpec spec) {
	auto h = std::find_if(history_.begin(), history_.end(), [id](const JobEntry& e) { return e.id == id; });
	if (h == history_.end() || h->state != JobState::Failed) return 0;
	const JobKind kind = h->kind;
	history_.erase(h);
	return add(kind, std::move(spec));
}

void JobQueue::clearFinished() { history_.clear(); }

const JobEntry* JobQueue::find(JobId id) const {
	for (const JobEntry& e : line_)
		if (e.id == id) return &e;
	for (const JobEntry& e : history_)
		if (e.id == id) return &e;
	return nullptr;
}

size_t JobQueue::userActiveCount() const {
	size_t n = 0;
	for (const JobEntry& e : line_)
		if (!isInternal(e.kind)) n++;
	return n;
}

int JobQueue::position(JobId id) const {
	int i = 0;
	for (const JobEntry& e : line_) {
		if (isInternal(e.kind)) {
			if (e.id == id) return -1;
			continue;
		}
		if (e.id == id) return i;
		i++;
	}
	return -1;
}

JobId JobQueue::nextQueued() const {
	for (const JobEntry& e : line_)
		if (!e.running && e.state == JobState::Queued && !isInternal(e.kind)) return e.id;
	return 0;
}

bool JobQueue::busy() const {
	for (const JobEntry& e : line_)
		if (e.kind != JobKind::Cleanup && e.kind != JobKind::Scan) return true;
	return false;
}

} // namespace install
