// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/DeleteRunner.h"

#include <cstdlib>

#include <SDL_timer.h>

#include "core/Log.h"
#include "install/Messages.h"
#include "install/TestHooks.h"
#include "install/Uninstall.h"

namespace install {

Runner makeDeleteRunner(DeleteRunnerConfig cfg) {
	return [cfg](const JobSpec& s, RunCtx& ctx) -> TaskOutcome {
		ctx.cell.setStage(Stage::Deleting);
		if (ctx.cell.cancelled()) return {JobState::Cancelled, {}};
		DeleteRequest req;
		req.slug = s.slug;
		req.dir = s.deleteDir;
		req.deleteWhole = s.deleteWhole;
		req.scope = s.deleteScope;
		req.everythingDirs = s.deleteEverythingDirs;
		DeleteEnv env;
		env.root = s.targetRoot;
		env.device = s.device;
		env.removeRoots = cfg.removeRoots;
		env.ops = cfg.fileOps;
		env.enterCommit = [&ctx] { return ctx.cell.enterCommit(); };
		env.stop = ctx.shuttingDown; // review L2: the exit does not wait for a long whole-folder removal; the record stays, Delete can be run again
		env.progress = [&ctx](size_t done, size_t total) { ctx.cell.setProgress(done, total); };
#if OPENSHOP_INSTALLER_TESTHOOKS
		if (cfg.stepDelayMs || cfg.abortAfterStep) {
			const uint32_t delay = cfg.stepDelayMs, abortAt = cfg.abortAfterStep;
			const bool exitNow = cfg.exitOnAbort;
			env.afterStep = [delay, abortAt, exitNow](size_t step, const std::string& what) {
				LOG("delete: step %zu: %s", step + 1, what.c_str());
				if (abortAt && step + 1 >= abortAt) {
					LOG("delete: dev option deleteabort=%u: stopping after step %zu like a power cut", abortAt, step + 1);
					if (exitNow) std::_Exit(0);
					return true;
				}
				if (delay) SDL_Delay(delay);
				return false;
			};
		}
#endif
		const DeleteOutcome o = runDelete(req, env);
		const Device dev = parseDeviceId(s.device).value_or(Device::None);
		TaskOutcome t;
		switch (o.state) {
		case DeleteOutcome::State::Done:
			t.state = JobState::Done;
			t.dir = o.remainingDir; // a Delete reports the app folder it LEFT (user files kept); "" = nothing left
			break;
		case DeleteOutcome::State::Cancelled: t.state = JobState::Cancelled; break;
		case DeleteOutcome::State::Failed:
			t.state = JobState::Failed;
			t.error = deleteErrorText(o.error, dev, o.damage);
			t.summary = deleteErrorSummary(o.error);
			t.cardMaybeChanged = o.cardMaybeChanged || o.error == DeleteError::JournalPending; // like the job gate: the card is not in a settled state
			break;
		}
		return t;
	};
}

} // namespace install
