// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The pure decisions behind App's job questions (Increment 10), host-tested in install_test. No SDL, no App.
#include <cstdint>

#include "install/Jobs.h"

namespace install {

enum class ConfirmAction : uint8_t {
	None,  // leave things as they are (nothing to ask, or the open dialog is still right)
	Raise, // open the question of `id` (also the "re-raise": the dialog was dropped by resetTo or a Refresh while the job keeps waiting)
	Close, // the open dialog is a job question whose job has no open question any more
};
struct ConfirmDecision {
	ConfirmAction action = ConfirmAction::None;
	JobId id = 0;
};

// `dialogOpen`: any dialog is open. `dialogOwner`: the job that dialog was raised for (0 = a user-opened one, which is never touched).
// `transitioning`: a screen fade is running. Raises only when nothing else is open and no transition runs; the oldest waiting
// job's question first (the snapshot's line order). Never raises for an internal job.
inline ConfirmDecision decideConfirmation(const JobSnapshot& snap, bool dialogOpen, JobId dialogOwner, bool transitioning) {
	auto pending = [&](JobId id) {
		for (const JobView& v : snap.line)
			if (v.id == id && v.confirmPending) return true;
		return false;
	};
	if (dialogOpen) {
		if (dialogOwner != 0 && !pending(dialogOwner)) return {ConfirmAction::Close, dialogOwner};
		return {};
	}
	if (transitioning) return {};
	for (const JobView& v : snap.line)
		if (!v.internal && v.confirmPending) return {ConfirmAction::Raise, v.id};
	return {};
}

// A job-question dialog ignores Confirm and clicks until `armAtMs` (wrap-safe); 0 = armed from the start.
inline bool confirmArmed(uint32_t now, uint32_t armAtMs) { return armAtMs == 0 || static_cast<int32_t>(now - armAtMs) >= 0; }

} // namespace install
