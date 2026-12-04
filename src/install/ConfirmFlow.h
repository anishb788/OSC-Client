// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The pure decisions behind App's job questions (Increment 10), host-tested in install_test. No SDL, no App.
#include <cstddef>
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

// A Refresh's LoadingScreen counts as a transition for the question: while the stack is that one recorded screen alone, the question waits for the
// rebuilt Home (otherwise raising it would stop the hand-over). `top`/`recorded` are compared, never dereferenced.
inline bool refreshLoadingHolds(size_t stackSize, const void* top, const void* recorded) { return stackSize == 1 && recorded != nullptr && top == recorded; }

// May a Refresh start while this dialog state holds? A job's own question (ownerJob != 0) does not block it: the reset drops the dialog and answers nothing,
// and the question is raised again on the rebuilt Home. A dialog the user opened (ownerJob == 0) still refuses it. (A user's own Refresh press cannot meet
// a job question, the dialog is modal; the autorefresh dev hook can.)
inline bool refreshAllowedWithDialog(bool dialogOpen, JobId ownerJob) { return !dialogOpen || ownerJob != 0; }

// A job-question dialog ignores Confirm and clicks until `armAtMs` (wrap-safe); 0 = armed from the start.
inline bool confirmArmed(uint32_t now, uint32_t armAtMs) { return armAtMs == 0 || static_cast<int32_t>(now - armAtMs) >= 0; }

// Delete's scope dialog (Increment 12 review M1): it arms later than the other questions, and ignores POINTER clicks until the pointer has moved
// since the dialog's first drawn frame (a click that opened it, or a held A, then cannot land on one of its stacked buttons).
constexpr uint32_t kScopeArmMs = 800;
constexpr float kPointerMovedPx = 8.0f;
// The pointer counts as moved when it was not aimed at the screen when the dialog opened and is now, or when it is now more than kPointerMovedPx
// (Manhattan distance, layout pixels) from where it was.
inline bool pointerMovedSince(bool armValid, float armX, float armY, bool valid, float x, float y) {
	if (!valid) return false;
	if (!armValid) return true;
	const float dx = x > armX ? x - armX : armX - x, dy = y > armY ? y - armY : armY - y;
	return dx + dy >= kPointerMovedPx;
}
// A choice made by a click is let through unless the dialog wants the pointer to move first, no move has happened, and the choice came from the pointer
// (pointer mode with a pointer on the screen). D-pad and keyboard choices are governed by the arming delay alone.
inline bool pointerChoiceAllowed(bool needPointerMove, bool pointerMoved, bool pointerMode, bool pointerValid) {
	return !needPointerMove || pointerMoved || !pointerMode || !pointerValid;
}

} // namespace install
