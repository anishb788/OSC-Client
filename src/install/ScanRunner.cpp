// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/ScanRunner.h"

#include "core/PerfPhase.h"

#include <SDL_mutex.h>
#include <SDL_timer.h>

namespace install {

ScanMailbox::ScanMailbox() : m_(SDL_CreateMutex()) {}
ScanMailbox::~ScanMailbox() {
	if (m_) SDL_DestroyMutex(m_);
}

void ScanMailbox::put(ScanResult&& r) {
	SDL_LockMutex(m_);
	r_ = std::move(r);
	full_ = true;
	SDL_UnlockMutex(m_);
}

bool ScanMailbox::take(ScanResult& out) {
	perfphase::LockWait wait("scan mailbox");
	SDL_LockMutex(m_);
	wait.acquired();
	const bool had = full_;
	if (had) {
		out = std::move(r_);
		r_ = ScanResult();
		full_ = false;
	}
	SDL_UnlockMutex(m_);
	return had;
}

bool ScanMailbox::pending() const {
	SDL_LockMutex(m_);
	const bool p = full_;
	SDL_UnlockMutex(m_);
	return p;
}

Runner makeScanRunner(std::shared_ptr<ScanMailbox> box, const FileOps& ops, std::function<uint32_t()> nowMs) {
	if (!nowMs) nowMs = [] { return (uint32_t)SDL_GetTicks(); };
	return [box, ops, nowMs](const JobSpec& spec, RunCtx& ctx) {
		ctx.cell.setStage(Stage::Scanning);
		ScanOptions opt;
		opt.ops = ops;
		opt.nowMs = nowMs;
		ProgressCell* cell = &ctx.cell;
		opt.cancelled = [cell] { return cell->cancelled(); };
		ScanResult r = scanDevice(spec.targetRoot, spec.device, opt);
		r.epoch = spec.scanEpoch;
		r.refresh = spec.scanRefresh;
		if (r.cancelled || cell->cancelled()) return TaskOutcome{JobState::Cancelled, {}};
		box->put(std::move(r));
		return TaskOutcome{};
	};
}

} // namespace install
