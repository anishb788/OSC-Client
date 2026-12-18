// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// ui/ToastFeed (M3 Increment 13 review M3 / L6): App::pollJobToasts as a pure function of the snapshot, so it is host-tested (toasts_test): one toast per
// Done / Failed user job not announced yet, oldest first; while `suppress` (the Downloads screen is on top and lists the result itself) the results
// are only marked as announced: no toast, no sound.
#include <string>
#include <vector>

#include "install/Jobs.h"
#include "ui/Toasts.h"

namespace toasts {

// Returns the ids that were announced as toasts (not the suppressed ones). `fallbackDevice` is the apps device id for a job that has none.
inline std::vector<install::JobId> feedJobResults(Toasts& t, const install::JobSnapshot& snap, bool suppress, const std::string& fallbackDevice) {
	std::vector<install::JobId> shown;
	for (auto it = snap.history.rbegin(); it != snap.history.rend(); ++it) {
		const install::JobView& v = *it;
		if (v.internal || (v.state != install::JobState::Done && v.state != install::JobState::Failed)) continue;
		if (suppress) {
			t.markSeen(v.id);
			continue;
		}
		const std::string dev = v.device.empty() ? fallbackDevice : v.device;
		if (t.addResult(v.id, v.kind, v.state == install::JobState::Failed, v.name, v.version, dev, v.slug, v.dir, install::replacedLine(v.replaced))) shown.push_back(v.id);
	}
	return shown;
}

} // namespace toasts
