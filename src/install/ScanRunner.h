// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The Scan job (M3 Increment 11): the install worker runs scanDevice() (InstalledIndex.h) and leaves the result in a ScanMailbox; App
// takes it on the main thread once per frame (after Jobs::update()) and applies it to the InstalledIndex, or drops it when the apps
// device changed meanwhile (its epoch no longer matches).
//
// THREADING. The Scan job is an internal job in the FIFO like Cleanup, so it never runs together with an Install or Delete (they wait for
// it, it waits for them). The worker writes the mailbox, the main thread reads it, one SDL mutex between them; the result is MOVED in and
// out (no copy of the app list). Latest wins: a second result replaces an unread first one (only the newest scan matters).
#include <memory>

#include "install/InstalledIndex.h"
#include "install/Jobs.h"

struct SDL_mutex;

namespace install {

class ScanMailbox {
public:
	ScanMailbox();
	~ScanMailbox();
	ScanMailbox(const ScanMailbox&) = delete;
	ScanMailbox& operator=(const ScanMailbox&) = delete;
	void put(ScanResult&& r);       // worker
	bool take(ScanResult& out);     // main thread; false when there is nothing
	bool pending() const;           // main thread, approximate

private:
	SDL_mutex* m_;
	bool full_ = false;
	ScanResult r_;
};

// The runner for JobKind::Scan. Reads only spec.targetRoot / spec.device (the apps device the job was queued for) and stamps the result
// with spec.scanEpoch. Polls the job's cancel flag between folders; a cancelled scan puts nothing in the mailbox. Never writes.
// `ops` and `nowMs` are for tests (nowMs defaults to SDL_GetTicks).
Runner makeScanRunner(std::shared_ptr<ScanMailbox> box, const FileOps& ops = {}, std::function<uint32_t()> nowMs = {});

} // namespace install
