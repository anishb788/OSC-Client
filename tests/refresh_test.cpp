// SPDX-License-Identifier: GPL-3.0-or-later
// Host test for M3 Increment 13b: a catalog Refresh never cancels or corrupts M3 work. It plays App's frame loop with the pieces App owns (Jobs, the
// installed index, the FreshBox, the confirmation decision, Downloads' rows, the Refresh chip) and replaces the catalog TEN times while sleep jobs
// download, extract, finish and fail, a queued job's slug is dropped from the catalog, a question is pending and a stale fact is in the box.
//
// What the sanitizer guards here (SAN=1, ASan): every catalog generation is a fresh heap object and the old one is destroyed at each Refresh. The
// Sim keeps a DELIBERATE holder of entry pointers and a string_view into a catalog field (the exact thing App's screens must never keep past a reset); the
// test clears it at every Refresh before the old catalog dies and re-fills it from the new one. If the holder were NOT cleared, the next frame would read
// freed memory and ASan would report a heap-use-after-free. REFRESH_TEST_DANGLE=1 does exactly that on purpose (never run by default; run it with SAN=1 and
// expect an ASan report and a non-zero exit) to prove the harness would catch such a bug. Nothing in Jobs / InstalledIndex / FreshBox / the rows holds
// such a pointer, which is what the ordinary run shows (and what the grep audit of the increment states).
// Waits are STATE-based (pump frames until the expected state, 20 s deadline), never counts of frames or milliseconds, so a loaded machine only makes
// the test slower. tools/refresh_survival_check.sh runs the real app (with a job question pending too).
#include <SDL_timer.h>

#include <atomic>
#include <cstdlib>
#include <functional>
#include <string_view>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "Check.h"
#include "catalog/MockRefresh.h"
#include "install/ConfirmFlow.h"
#include "install/FreshApps.h"
#include "install/InstalledIndex.h"
#include "install/Jobs.h"
#include "install/ProgressText.h"
#include "install/Rules.h"

namespace fs = std::filesystem;
using namespace install;

namespace {
struct Temp {
	std::string path;
	Temp() {
		char t[] = "/tmp/openshop-refresh-XXXXXX";
		path = mkdtemp(t);
	}
	~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};

// A catalog generation: heap objects that die when the next one replaces them. `drop` slugs are missing, `bump` slugs carry a newer version.
std::unique_ptr<Catalog> makeCatalog(const std::set<std::string>& drop, const std::string& bump = {}) {
	auto c = std::make_unique<Catalog>();
	for (const char* s : {"a0", "a1", "a2", "a3", "a4", "a5"}) {
		if (drop.count(s)) continue;
		AppEntry a;
		a.slug = s;
		a.name = std::string("App ") + s;
		a.version = std::string(s) == bump ? "2.0" : "1.0";
		a.archiveUrl = std::string("http://hbb1.oscwii.org/api/contents/") + s + "/" + s + ".zip";
		a.archiveMd5 = "0123456789abcdef0123456789abcdef";
		a.archiveSize = 1000;
		a.uncompressedSize = 2000;
		a.category = "games";
		c->apps.push_back(std::move(a));
	}
	c->finalize();
	return c;
}

CatalogRefs refsOf(const Catalog& c) {
	CatalogRefs r;
	for (const AppEntry& a : c.apps) r[foldKey(a.slug)] = {a.slug, a.version, a.installable()};
	return r;
}

ScanResult scanOf(unsigned epoch) {
	ScanResult r;
	r.epoch = epoch;
	r.device = "sd";
	r.listed = true;
	for (const char* s : {"a0", "a1", "a4"}) {
		ScanApp a;
		a.dir = s;
		a.manifestSlug = s;
		a.version = std::string(s) == "a1" ? "0.9" : "1.0";
		a.hasMeta = true;
		r.apps.push_back(a);
	}
	ScanApp hand;
	hand.dir = "handmade";
	hand.version = "3";
	hand.hasMeta = true;
	r.apps.push_back(hand);
	return r;
}

// App's per-frame work that touches M3 state, in App::run's order.
struct Sim {
	Temp t;
	Jobs jobs;
	InstalledIndex index;
	std::shared_ptr<FreshBox> fresh = std::make_shared<FreshBox>();
	std::unique_ptr<Catalog> cat;
	CatalogRefs refs;
	uint32_t generation = 1;
	bool dialogOpen = false;
	JobId dialogOwner = 0;
	std::atomic<int> confirmAnswered{0}; // 1 yes seen by the runner
	// The deliberate holder (see the header comment): borrowed views into the CURRENT catalog, cleared at each Refresh, read every frame.
	std::vector<const AppEntry*> held;
	std::string_view heldSlug;
	const bool dangle = std::getenv("REFRESH_TEST_DANGLE") != nullptr; // opt-in negative mode: keep the holder across the swap (ASan must report)
	size_t heldBytes = 0;
	std::vector<JobId> everSeen;         // every job id that was ever in the line or the history

	Sim() {
		Jobs::Config c;
		c.removeRoots = {t.path};
		CHECK(jobs.start(c));
		cat = makeCatalog({});
		holdCurrent();
		refs = refsOf(*cat);
		index.beginScan(1);
		CHECK(index.applyScan(scanOf(1), 1, refs));
		fresh->setGeneration(generation);
		// The Install runner pauses for a question, like Installer after validation.
		jobs.setRunner(JobKind::Install, [this](const JobSpec&, RunCtx& ctx) {
			ConfirmRequest r;
			r.undeclared = {"gxgeo"};
			ctx.cell.requestConfirmation(r);
			ctx.cell.setStage(Stage::Confirming);
			for (;;) {
				if (ctx.cell.cancelled()) return TaskOutcome{JobState::Cancelled, {}};
				const ProgressCell::Answer a = ctx.cell.confirmAnswer();
				if (a == ProgressCell::Answer::No) return TaskOutcome{JobState::Cancelled, {}};
				if (a == ProgressCell::Answer::Yes) { confirmAnswered = 1; return TaskOutcome{}; }
				SDL_Delay(2);
			}
		});
	}
	~Sim() {
		jobs.beginShutdown();
		jobs.shutdown();
	}

	JobId addSleep(const std::string& slug, uint32_t ms, bool fail = false) {
		JobSpec s;
		s.slug = slug;
		s.name = "App " + slug;
		s.sleepMs = ms;
		s.sleepStages = true;
		s.sleepFail = fail;
		s.targetRoot = t.path;
		return jobs.add(JobKind::Sleep, s);
	}

	void holdCurrent() {
		held.clear();
		for (const AppEntry& a : cat->apps) held.push_back(&a);
		heldSlug = cat->apps.empty() ? std::string_view() : std::string_view(cat->apps.front().slug);
	}
	void frame() {
		for (const AppEntry* a : held) heldBytes += a->slug.size() + a->name.size(); // a dangling holder would read freed memory right here
		heldBytes += heldSlug.size();
		jobs.update();
		for (const JobView& v : jobs.snapshot().line) note(v.id);
		for (const JobView& v : jobs.snapshot().history) note(v.id);
		// index re-matches on a generation change are done by refresh(); here: the confirmation the way App::pollConfirmation does it
		const ConfirmDecision d = decideConfirmation(jobs.snapshot(), dialogOpen, dialogOwner, transitioning);
		if (d.action == ConfirmAction::Raise) {
			dialogOpen = true;
			dialogOwner = d.id;
			raises++;
			lastRaised = d.id;
		} else if (d.action == ConfirmAction::Close) {
			dialogOpen = false;
			dialogOwner = 0;
		}
		SDL_Delay(2);
	}
	void note(JobId id) {
		for (JobId x : everSeen)
			if (x == id) return;
		everSeen.push_back(id);
	}
	void frames(int n) { for (int i = 0; i < n; i++) frame(); }
	// Frames until `done()` holds; false when the 20 s deadline passes first (the caller CHECKs it).
	bool pumpUntil(const std::function<bool()>& done, uint32_t deadlineMs = 20000) {
		const uint32_t t0 = SDL_GetTicks();
		while (!done()) {
			if (SDL_GetTicks() - t0 > deadlineMs) return false;
			frame();
		}
		return true;
	}
	const JobView* viewOf(JobId id) const { // line first, then history; null when the id is unknown
		for (const JobView& v : jobs.snapshot().line)
			if (v.id == id) return &v;
		for (const JobView& v : jobs.snapshot().history)
			if (v.id == id) return &v;
		return nullptr;
	}
	bool inHistory(JobId id, JobState st) const {
		for (const JobView& v : jobs.snapshot().history)
			if (v.id == id && v.state == st) return true;
		return false;
	}

	bool transitioning = false;
	int raises = 0;
	JobId lastRaised = 0;

	// App::refreshCatalog() + LoadingScreen + the swap, in miniature: the screens (and a job's open dialog) are dropped, the catalog is replaced by a
	// new heap object, the index re-matches. NOTHING of Jobs is touched.
	void refresh(std::unique_ptr<Catalog> next) {
		transitioning = true;
		if (dialogOpen && dialogOwner) { dialogOpen = false; dialogOwner = 0; } // dropped by resetTo, nothing answered
		frames(3);                                                              // the LoadingScreen is up: a pending question must NOT be raised now
		if (!dangle) { held.clear(); heldSlug = {}; }                           // the screens (the only holders in App) die with the reset, before the old catalog
		cat = std::move(next);                                                  // the old catalog is freed here
		if (!dangle) holdCurrent();                                             // dangle mode: the holder still points into the freed catalog, the next frame reads it
		generation++;
		fresh->setGeneration(generation);
		refs = refsOf(*cat);
		index.rematch(refs);
		transitioning = false;                                                  // Home is up
	}
};
} // namespace

// The stage a Refresh meets the running job in, as an order (queued or checking < Downloading < Verifying < Extracting < Finalizing < finished). The raw
// stage is used, not the state: a started job reads "Installing" for its first, journal-checking moments.
static int rankOf(const JobView* v) {
	if (!v) return 0;
	if (isFinished(v->state)) return 5;
	switch (v->stageId) {
	case Stage::Downloading: return 1;
	case Stage::Verifying: return 2;
	case Stage::Extracting: return 3;
	case Stage::Finalizing: return 4;
	default: return 0; // Waiting, Checking, Confirming...
	}
}

static void testManyRefreshes() {
	Sim s;
	const JobId run = s.addSleep("a0", 6000);      // runs through Downloading (to 2.4 s), Verifying, Extracting, Finalizing: long enough to be met in each state
	const JobId q1 = s.addSleep("a1", 120);        // queued behind it
	const JobId q2 = s.addSleep("a2", 120);        // queued; its slug leaves the catalog at Refresh 4
	const JobId bad = s.addSleep("a3", 120, true); // fails; its slug leaves too
	JobSpec ask;
	ask.slug = "a5";
	ask.name = "App a5";
	const JobId asker = s.jobs.add(JobKind::Install, ask); // pauses for the question, last in line
	CHECK(run && q1 && q2 && bad && asker);
	s.frames(10);
	CHECK(s.jobs.snapshot().line.size() >= 4);

	int refreshedIn[6] = {0, 0, 0, 0, 0, 0}; // by rankOf: the state of the running job when a Refresh met it
	int droppedRows = 0, retryDisabledRows = 0, queuedRowsKept = 0, questionRefreshes = 0;
	int n = 0;
	// One Refresh with everything App's frame does around it; `meets` is the job whose state it is counted under.
	auto refreshNow = [&](JobId meets) {
		n++;
		const std::string chip = refreshChipText(s.jobs.snapshot());
		bool downloading = false;
		for (const JobView& v : s.jobs.snapshot().line) downloading = downloading || (!v.internal && v.state == JobState::Downloading);
		CHECK(chip.empty() != downloading); // the chip shows exactly while a download runs
		refreshedIn[rankOf(s.viewOf(meets))]++;

		// A stale fact: stored before this Refresh, so it belongs to the catalog that is about to be replaced.
		FreshApp f;
		f.slug = "a1";
		f.version = "9.9";
		f.archiveUrl = "http://hbb1.oscwii.org/api/contents/a1/a1.zip";
		f.archiveMd5 = "ffffffffffffffffffffffffffffffff";
		f.archiveSize = 4321;
		f.uncompressedSize = 8765;
		s.fresh->put(f);
		const uint32_t factGen = s.fresh->take().at(0).generation;
		CHECK(factGen == s.generation);
		s.fresh->put(f);

		const std::set<JobId> idsBefore(s.everSeen.begin(), s.everSeen.end());
		const size_t historyBefore = s.jobs.snapshot().history.size();
		std::set<std::string> drop;
		if (n >= 4 && n <= 9) drop = {"a2", "a3"}; // Refreshes 4 to 9: the queued app and the failed app are gone; 10 brings them back
		s.refresh(makeCatalog(drop, n % 2 ? "a1" : ""));

		// The pending fact was fetched against the replaced catalog: dropped by the same path App uses, the new entry is what the new catalog says.
		const std::string md5Before = s.cat->find("a1")->archiveMd5;
		for (const FreshApp& g : s.fresh->take()) CHECK(applyFreshApp(*s.cat, g, s.generation).decision == FreshDecision::DropReplaced);
		CHECK(s.cat->find("a1")->archiveMd5 == md5Before);
		// A fact stored under the new generation is applied by slug to the NEW catalog, once; a slug the catalog lacks is dropped.
		s.fresh->put(f);
		for (const FreshApp& g : s.fresh->take()) {
			CHECK(g.generation == s.generation);
			CHECK(applyFreshApp(*s.cat, g, s.generation).decision == FreshDecision::Apply);
			CHECK(applyFreshApp(*s.cat, g, s.generation).decision == FreshDecision::AlreadyCurrent);
		}
		CHECK(s.cat->find("a1")->archiveMd5 == f.archiveMd5 && s.cat->find("a1")->archiveSize == 4321);
		FreshApp gone = f;
		gone.slug = "nowhere";
		gone.generation = s.generation;
		CHECK(applyFreshApp(*s.cat, gone, s.generation).decision == FreshDecision::DropMissing);

		// Jobs, ids and history are exactly what they were; nothing was cancelled by the Refresh.
		for (const JobView& v : s.jobs.snapshot().line) CHECK(v.state != JobState::Cancelled);
		CHECK(s.jobs.snapshot().history.size() >= historyBefore);
		for (JobId id : idsBefore) CHECK(s.jobs.queue().find(id) != nullptr);

		// The index re-matched to the new generation: a1 is installed at 0.9, so it has an update; with the "bump" refreshes the catalog is at 2.0.
		const InstalledApp* a1 = s.index.find("a1");
		CHECK(a1 && a1->status == AppStatus::UpdateAvailable);
		const InstalledApp* a0 = s.index.find("a0");
		CHECK(a0 && a0->status == AppStatus::Installed && a0->catalogVersion == "1.0");
		const InstalledApp* orphan = s.index.findByDir("handmade");
		CHECK(orphan && orphan->status == AppStatus::NotInCatalog);

		// Downloads' rows re-resolve by slug: a dropped app's Retry is disabled, its queued row stays.
		DlContext ctx;
		ctx.inCatalog = [&s](const std::string& slug) { return s.cat->find(slug) != nullptr; };
		const std::vector<DlRow> rows = buildDownloadRows(s.jobs.snapshot(), ctx);
		for (const DlRow& r : rows) {
			if (r.slug == "a2" || r.slug == "a3") {
				const bool gone2 = s.cat->find(r.slug) == nullptr;
				if (gone2) droppedRows++;
				if (gone2 && r.id == q2 && rankOf(s.viewOf(q2)) == 0) queuedRowsKept++;
				if (r.action == DlAction::Retry) {
					CHECK(r.actionEnabled == !gone2);
					if (gone2) { CHECK(r.note == "No longer in the catalog"); retryDisabledRows++; }
				}
			}
		}
	};

	// Refreshes 1 to 6 meet the running job in each of its states: twice while it downloads, then checking, extracting (twice), finishing.
	// Each waits (state-based) until the job is AT LEAST that far, so a slow machine can only skip ahead, which the coverage checks below would show.
	const int targets[6] = {1, 1, 2, 3, 3, 4};
	for (int k = 0; k < 6; k++) {
		CHECK(s.pumpUntil([&] { return rankOf(s.viewOf(run)) >= targets[k]; }));
		if (k == 1 || k == 4) s.frames(5); // a second Refresh in the same state, a few frames later
		refreshNow(run);
	}
	CHECK(refreshedIn[1] >= 1 && refreshedIn[3] >= 1); // at least one Refresh met the download and one the extraction

	// Wait for the failure of the dropped job (it ran after the queued ones): its row is now a Failed row with a Retry the Refresh must grey out.
	CHECK(s.pumpUntil([&] { return s.inHistory(bad, JobState::Failed); }));
	CHECK(s.inHistory(run, JobState::Done) && s.inHistory(q1, JobState::Done) && s.inHistory(q2, JobState::Done));

	// The question: the asker pauses once the others are done. Raised once, then every Refresh drops it and it comes back for the same job.
	CHECK(s.pumpUntil([&] { return s.dialogOpen && s.dialogOwner == asker; }));
	CHECK(s.raises == 1 && s.lastRaised == asker);
	for (int k = 0; k < 4; k++) {
		refreshNow(asker);
		questionRefreshes++;
		CHECK(!s.dialogOpen);                       // dropped with the screens, nothing answered
		CHECK(s.confirmAnswered == 0);
		CHECK(s.pumpUntil([&] { return s.dialogOpen && s.dialogOwner == asker; })); // raised again on the rebuilt Home, for the same job
		CHECK(s.raises == 1 + questionRefreshes && s.lastRaised == asker);
	}
	CHECK(n == 10);
	CHECK(droppedRows > 0 && retryDisabledRows > 0 && queuedRowsKept > 0);

	// Answering lets the job go on; wait for the whole line to finish, then the tail checks (nothing was cancelled or lost).
	CHECK(s.confirmAnswered == 0);
	CHECK(s.jobs.answerConfirmation(asker, true));
	CHECK(s.pumpUntil([&] { return s.confirmAnswered == 1; }));
	CHECK(s.pumpUntil([&] { return !s.jobs.busy(); }));
	CHECK(s.pumpUntil([&] { return s.inHistory(asker, JobState::Done); }));
	for (JobId id : {run, q1, q2}) CHECK(s.inHistory(id, JobState::Done));
	CHECK(s.inHistory(bad, JobState::Failed));
	CHECK(s.jobs.snapshot().history.size() >= 5);
	for (const JobView& v : s.jobs.snapshot().history) CHECK(v.state != JobState::Cancelled);
	CHECK(s.heldBytes > 0); // the holder was read every frame, and was never dangling
}

// A Refresh that happens while a running job's own slug has left the catalog: its row stays, a job already running for it finishes.
static void testRunningAppDropped() {
	Sim s;
	const JobId run = s.addSleep("a2", 3000);
	CHECK(s.pumpUntil([&] { return rankOf(s.viewOf(run)) >= 1; })); // it is running
	std::set<std::string> drop = {"a2"};
	s.refresh(makeCatalog(drop));
	CHECK(s.cat->find("a2") == nullptr);
	const JobView* v = s.viewOf(run);
	CHECK(v && v->state != JobState::Cancelled);
	CHECK(s.pumpUntil([&] { return s.inHistory(run, JobState::Done); }));
	CHECK(s.pumpUntil([&] { return !s.jobs.busy(); }));
	// the finished job's row of a slug that is not in the catalog any more: no icon source, name copied, nothing resolves a pointer
	DlContext ctx;
	ctx.inCatalog = [&s](const std::string& slug) { return s.cat->find(slug) != nullptr; };
	bool row = false;
	for (const DlRow& r : buildDownloadRows(s.jobs.snapshot(), ctx)) row = row || (r.id == run && r.name == "App a2");
	CHECK(row);
}

// The chip on a dedicated slow job, stepped by state: it shows while (and only while) the job downloads.
static void testChipLive() {
	Sim s;
	const JobId run = s.addSleep("a0", 5000); // Downloading to 2 s, then Verifying (to 2.75 s)
	CHECK(s.pumpUntil([&] { return rankOf(s.viewOf(run)) == 1; }));
	JobState st = s.viewOf(run)->state;
	CHECK(st == JobState::Downloading);
	CHECK(refreshChipText(s.jobs.snapshot()) == "App a0 keeps downloading in the background");
	CHECK(s.pumpUntil([&] { return rankOf(s.viewOf(run)) >= 2; }));
	st = s.viewOf(run)->state;
	CHECK(st != JobState::Downloading);
	CHECK(refreshChipText(s.jobs.snapshot()).empty()); // checking / extracting: no chip
	CHECK(s.pumpUntil([&] { return !s.jobs.busy(); }));
	CHECK(refreshChipText(s.jobs.snapshot()).empty()); // finished: no chip
}

// The confirmation decision: a dialog raised for a job that is dropped comes back once the transition is over, and not while it runs.
static void testQuestionReRaised() {
	JobSnapshot snap;
	JobView v;
	v.id = 7;
	v.state = JobState::AwaitingConfirmation;
	v.confirmPending = true;
	snap.line = {v};
	CHECK(decideConfirmation(snap, false, 0, true).action == ConfirmAction::None);        // the Refresh's fade / LoadingScreen
	CHECK(decideConfirmation(snap, false, 0, false).action == ConfirmAction::Raise);      // the rebuilt Home
	CHECK(decideConfirmation(snap, false, 0, false).id == 7);
	CHECK(decideConfirmation(snap, true, 7, false).action == ConfirmAction::None);        // open: left alone
	CHECK(decideConfirmation(snap, true, 0, false).action == ConfirmAction::None);        // a user dialog is never touched
	snap.line[0].confirmPending = false;
	CHECK(decideConfirmation(snap, true, 7, false).action == ConfirmAction::Close);       // the question ended elsewhere
}

// The two small rules App's Refresh path relies on, as pure helpers (deleting either use in App leaves them untested, deleting the helper breaks the build):
// the LoadingScreen hold in pollConfirmation and the job-question exemption in refreshCatalog.
static void testRefreshRules() {
	int a = 0, b = 0;
	const void* home = &a;
	const void* loading = &b;
	// the hold: only while the recorded LoadingScreen is the ONLY screen
	CHECK(refreshLoadingHolds(1, loading, loading));
	CHECK(!refreshLoadingHolds(1, home, loading));    // Home is up
	CHECK(!refreshLoadingHolds(2, loading, loading)); // something above the stack's first screen
	CHECK(!refreshLoadingHolds(1, home, nullptr));    // no Refresh in flight
	CHECK(!refreshLoadingHolds(0, nullptr, nullptr));
	// and it really keeps the question back (the way pollConfirmation feeds decideConfirmation)
	JobSnapshot snap;
	JobView v;
	v.id = 9;
	v.state = JobState::AwaitingConfirmation;
	v.confirmPending = true;
	snap.line = {v};
	CHECK(decideConfirmation(snap, false, 0, refreshLoadingHolds(1, loading, loading)).action == ConfirmAction::None);
	CHECK(decideConfirmation(snap, false, 0, refreshLoadingHolds(1, home, loading)).action == ConfirmAction::Raise);
	// the exemption: no dialog, a job's question, but not a user's dialog
	CHECK(refreshAllowedWithDialog(false, 0));
	CHECK(refreshAllowedWithDialog(true, 9));
	CHECK(!refreshAllowedWithDialog(true, 0));
}

// The Refresh info chip: only while the running job downloads.
static void testChip() {
	JobSnapshot s;
	CHECK(refreshChipText(s).empty());
	JobView v;
	v.id = 1;
	v.slug = "cavex";
	v.name = "CavEX";
	v.state = JobState::Downloading;
	s.line = {v};
	CHECK(refreshChipText(s) == "CavEX keeps downloading in the background");
	s.line[0].state = JobState::Installing;
	CHECK(refreshChipText(s).empty()); // extracting: no chip
	s.line[0].state = JobState::Downloading;
	s.line[0].name.clear();
	CHECK(refreshChipText(s) == "cavex keeps downloading in the background");
	s.line[0].slug.clear();
	CHECK(refreshChipText(s) == "A download keeps downloading in the background");
	s.line[0].internal = true;
	CHECK(refreshChipText(s).empty());
	s.line[0].internal = false;
	JobView q;
	q.id = 2;
	q.state = JobState::Queued;
	q.name = "Other";
	s.line = {q}; // only queued jobs: nothing downloads yet
	CHECK(refreshChipText(s).empty());
}

// applyFreshApp (what App::pollFreshApps does): the decision AND the patch, by slug, on a catalog.
static void testApplyFresh() {
	std::unique_ptr<Catalog> c = makeCatalog({"a2"});
	FreshApp f;
	f.slug = "a1";
	f.version = "2.5";
	f.archiveUrl = "http://hbb1.oscwii.org/api/contents/a1/a1v2.zip";
	f.archiveMd5 = "11111111111111111111111111111111";
	f.archiveSize = 77;
	f.uncompressedSize = 88;
	f.generation = 5;
	FreshApplied r = applyFreshApp(*c, f, 6); // a Refresh replaced the catalog since
	CHECK(r.decision == FreshDecision::DropReplaced && c->find("a1")->archiveMd5 == "0123456789abcdef0123456789abcdef" && c->find("a1")->version == "1.0");
	r = applyFreshApp(*c, f, 5);
	CHECK(r.decision == FreshDecision::Apply && r.versionChanged && r.beforeMd5 == "0123456789abcdef0123456789abcdef" && r.beforeSize == 1000);
	const AppEntry* a = c->find("a1");
	CHECK(a->archiveMd5 == f.archiveMd5 && a->archiveSize == 77 && a->uncompressedSize == 88 && a->version == "2.5" && a->archiveUrl == f.archiveUrl);
	CHECK(applyFreshApp(*c, f, 5).decision == FreshDecision::AlreadyCurrent);
	f.version.clear(); // no version in the fact: the version stays, the rest still counts as the same
	CHECK(applyFreshApp(*c, f, 5).decision == FreshDecision::AlreadyCurrent);
	f.slug = "a2"; // dropped by the catalog
	CHECK(applyFreshApp(*c, f, 5).decision == FreshDecision::DropMissing);
	f.slug = "a3";
	f.archiveMd5 = "22222222222222222222222222222222";
	r = applyFreshApp(*c, f, 5);
	CHECK(r.decision == FreshDecision::Apply && !r.versionChanged && c->find("a3")->version == "1.0" && c->find("a3")->archiveMd5 == f.archiveMd5);
}

// The FreshBox stamps the generation, and decideFresh drops what a Refresh replaced.
static void testFreshGeneration() {
	FreshBox b;
	b.setGeneration(3);
	FreshApp f;
	f.slug = "x";
	f.archiveMd5 = "m";
	b.put(f);
	b.setGeneration(4);
	f.slug = "y";
	b.put(f);
	std::vector<FreshApp> v = b.take();
	CHECK(v.size() == 2 && v[0].generation == 3 && v[1].generation == 4);
	CHECK(decideFresh(3, 4, true, false) == FreshDecision::DropReplaced);
	CHECK(decideFresh(4, 4, true, false) == FreshDecision::Apply);
	CHECK(decideFresh(4, 4, true, true) == FreshDecision::AlreadyCurrent);
	CHECK(decideFresh(4, 4, false, false) == FreshDecision::DropMissing);
	CHECK(b.take().empty());
}

// The mock Refresh knobs: parsing, the range, and what they do to the catalog.
static void testMockKnobs() {
	MockRefreshKnob k = parseMockRefreshKnob("a1");
	CHECK(k.slug == "a1" && k.from == 1 && k.count == 0 && k.active(1) && k.active(50) && !k.active(0));
	k = parseMockRefreshKnob("a1:3");
	CHECK(k.from == 3 && !k.active(2) && k.active(3) && k.active(9));
	k = parseMockRefreshKnob("a1:3:2");
	CHECK(k.from == 3 && k.count == 2 && !k.active(2) && k.active(3) && k.active(4) && !k.active(5));
	k = parseMockRefreshKnob("a1:x:y");
	CHECK(k.slug == "a1" && k.from == 1 && k.count == 0);
	CHECK(!parseMockRefreshKnob("").set() && !parseMockRefreshKnob("").active(1));
	std::unique_ptr<Catalog> c = makeCatalog({});
	const MockRefreshKnob drop = parseMockRefreshKnob("a2:2:1"), bump = parseMockRefreshKnob("a1");
	CHECK(applyMockRefresh(*c, drop, bump, 0) == false && c->find("a2") && c->find("a1")->version == "1.0"); // start-up: untouched
	CHECK(applyMockRefresh(*c, drop, bump, 1) && c->find("a2") && c->find("a1")->version == "1.0+r1");
	CHECK(applyMockRefresh(*c, drop, bump, 2) && !c->find("a2") && c->apps.size() == 5);
	c = makeCatalog({});
	CHECK(applyMockRefresh(*c, drop, bump, 3) && c->find("a2")); // the drop range ended: it is back
}

int main() {
	testQuestionReRaised();
	testChip();
	testRefreshRules();
	testFreshGeneration();
	testApplyFresh();
	testMockKnobs();
	testChipLive();
	testRunningAppDropped();
	testManyRefreshes();
	return checkReport("refresh_test");
}
