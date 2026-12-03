// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The runner for JobKind::Delete (M3 Increment 12): adapts runDelete (Uninstall.h) to the job system. Worker thread only.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/FileUtil.h"
#include "install/Jobs.h"

namespace install {

struct DeleteRunnerConfig {
	std::vector<std::string> removeRoots; // platform::storageRoots()
	FileOps fileOps;                      // tests
	// Dev / test hooks (compiled into the runner only with OPENSHOP_INSTALLER_TESTHOOKS, see TestHooks.h): a pause after each removal step, and a
	// stop (like a power cut: the job ends at once, the record stays) after step N (0 = off, N >= 1 stops after the Nth removal).
	uint32_t stepDelayMs = 0;
	uint32_t abortAfterStep = 0;
	bool exitOnAbort = false;             // the dev option: really leave the process (std::_Exit) at the stop point
};

Runner makeDeleteRunner(DeleteRunnerConfig cfg);

} // namespace install
