// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for the Install runner (M3 Increment 8): the download through the real net worker against loopback servers (no network
// needed), MD5 verification, retry rules, redirect refusal, cancel, space and network pre-flight at job start, a real ENOSPC
// (/dev/full) and the claim and journal contract, all inside real install::Jobs on real SDL threads (no SDL_Init).
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL_timer.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cerrno>
#include <cstring>

#include "Check.h"
#include "LoopbackServer.h"
#include "ZipFixtures.h"
#include "catalog/CatalogCache.h"
#include "catalog/OscApi.h"
#include "install/Installer.h"
#include "install/Journal.h"
#include "install/Md5Sink.h"
#include "install/Manifest.h"
#include "install/ZipExtract.h"
#include "install/Messages.h"
#include "install/Recovery.h"
#include "net/NetState.h"
#include "net/Worker.h"
#include "third_party/md5/md5.h"

namespace fs = std::filesystem;
using namespace install;

struct Temp {
	std::string path;
	Temp() {
		char t[] = "/tmp/openshop-inst-XXXXXX";
		path = mkdtemp(t);
	}
	~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};
static bool there(const std::string& p) { std::error_code ec; return fs::symlink_status(p, ec).type() != fs::file_type::not_found; }
static uint32_t now() { return SDL_GetTicks(); }

static std::string md5OfBody(const std::string& body) {
	MD5_CTX c;
	MD5_Init(&c);
	MD5_Update(&c, body.data(), body.size());
	unsigned char d[16];
	MD5_Final(d, &c);
	return md5Hex(d);
}

// Calls update() until `pred` holds or the timeout passes.
static bool pump(Jobs& j, const std::function<bool()>& pred, uint32_t timeoutMs = 15000) {
	const uint32_t t0 = now();
	for (;;) {
		j.update();
		if (pred()) return true;
		if (now() - t0 > timeoutMs) return false;
		SDL_Delay(2);
	}
}

struct Outcome {
	JobState state = JobState::Queued;
	std::string error;
	bool cardMaybeChanged = false;
	std::string dir; // JobView::dir
	std::vector<ReplaceTarget> replaced; // JobView::replaced (Increment 19)
	bool found = false;
};

// Fault injection for the full-pipeline tests (plain function pointers: ZipOptions and FileOps hold no closures).
static std::atomic<int64_t> g_failWriteAfter{-1}; // zip extraction: fwrite fails once this many more bytes were written (-1: never)
static std::atomic<bool> g_failCommitRename{false}; // renames into apps/fullapp (not inside staging) fail
static size_t hookWrite(const void* p, size_t size, size_t n, std::FILE* f) {
	const int64_t left = g_failWriteAfter.load();
	if (left >= 0) {
		const int64_t want = static_cast<int64_t>(size * n);
		if (want > left) { errno = ENOSPC; return 0; }
		g_failWriteAfter = left - want;
	}
	return std::fwrite(p, size, n, f);
}
// A rename that touches the installed app folder or the outside folder (not staging, not the journal): the first g_outsideRenamesLeft of
// them work and every later one fails, rollback included (-1: unlimited). One left over a kApp install = the app folder moves, the next
// step fails and the undo fails too.
static std::atomic<int> g_outsideRenamesLeft{-1};
static bool outsideStaging(const char* p) {
	return (std::strstr(p, "/apps/fullapp") || std::strstr(p, "/config") || std::strstr(p, "/apps/wiimc") || std::strstr(p, "/apps/oldmc") ||
	        std::strstr(p, "/installed/oldmc.json")) && !std::strstr(p, "/staging/");
}
static int hookRename(const char* from, const char* to) {
	if (g_failCommitRename && std::strstr(to, "/apps/fullapp") && !std::strstr(to, "/staging/")) { errno = EIO; return -1; }
	if (g_outsideRenamesLeft >= 0 && (outsideStaging(from) || outsideStaging(to))) {
		if (g_outsideRenamesLeft == 0) { errno = EIO; return -1; }
		g_outsideRenamesLeft--;
	}
	return std::rename(from, to);
}
// Round 2, L5: the next g_zipRemoveFailures removals of a download.zip fail (the Rig installs this hook only when g_useRemoveHook is set at construction).
static std::atomic<int> g_zipRemoveFailures{0};
static std::atomic<bool> g_useRemoveHook{false};
static int hookRemove(const char* p) {
	const size_t n = std::strlen(p);
	if (n >= 13 && std::strcmp(p + n - 13, "/download.zip") == 0 && g_zipRemoveFailures > 0) {
		g_zipRemoveFailures--;
		errno = EIO;
		return -1;
	}
	return std::remove(p);
}
// The listing of apps/OpenShop/installed can be made to fail (the folder is there, but cannot be read).
static std::atomic<bool> g_failListInstalled{false};
static bool hookList(const std::string& dir, std::vector<std::string>& names) {
	if (g_failListInstalled && dir.size() >= 10 && dir.compare(dir.size() - 10, 10, "/installed") == 0) return false;
	std::error_code ec;
	fs::directory_iterator it(dir, ec), end;
	if (ec) return false;
	for (; it != end; it.increment(ec)) {
		if (ec) return false;
		names.push_back(it->path().filename().string());
	}
	return true;
}

// One harness: a root, a net worker, Jobs with the Install runner. The preflight is relaxed to loopback URLs the way a test may.
static std::atomic<uint32_t> g_rigCommitDelayMs{0}; // Installer::Config::devCommitDelayMs for the next Rig (Increment 16)

struct Rig {
	Temp tmp;
	std::string root;
	net::Worker worker{net::defaultTransportFactory(), /*lowPriority=*/false};
	Jobs jobs;
	std::unique_ptr<Installer> inst;
	std::vector<std::string> verified; // zip paths seen by onVerified (existence and size are checked inside the hook)
	std::vector<uint64_t> verifiedSizes;
	std::function<void(const std::string&)> before;
	std::optional<uint64_t> freeBytes; // when set, the injected free space
	std::vector<uint64_t> freeSeq;     // when not empty: the next injected answers, one per call (the last one repeats)
	std::function<void(const std::string&)> onBeforeExtract, onBeforeCommit;
	// Increment 10: how run() answers a question (AwaitingConfirmation). Unset = the test expected no question, so asking fails it (and the
	// job is declined, so the run still ends). `asked` is the last request seen, `asks` how many questions came, `whilePaused` runs on the
	// main thread at the moment the question is open (the worker is parked in its wait).
	std::optional<bool> answer;
	std::vector<bool> answerSeq;           // when not empty: the answer to question N (0-based); a question past its end is answered No
	ConfirmRequest asked;
	std::vector<ConfirmRequest> allAsked;  // every question, in order (Increment 19: ONE per replaced app)
	int asks = 0;
	std::function<void(const JobView&)> whilePaused;

	// `full` = the whole pipeline (extract and commit); otherwise the job stops after the verify (downloads of bodies that are not archives).
	// The stale-catalog refresh (user decision 2026-12-03): `catalogBase` ("" = off) is the loopback "shop", `cacheDir` the SD cache the net job updates, `mapTo` the
	// URL every refreshed archive URL is mapped to (the refreshed catalog always names the shop's own host).
	std::shared_ptr<FreshBox> fresh = std::make_shared<FreshBox>();
	std::string mapTo;
	explicit Rig(bool relaxed = true, bool startWorker = true, uint32_t retryDelayMs = 20, bool full = false, const std::string& catalogBase = {},
	             const std::string& cacheDir = {}) {
		root = tmp.path;
		net::setNetState(net::NetState::Unknown, now());
		if (startWorker) CHECK(worker.start());
		Jobs::Config jc;
		jc.removeRoots = {root};
		CHECK(jobs.start(jc));
		Installer::Config ic;
		ic.worker = &worker;
		ic.removeRoots = {root};
		ic.retryDelayMs = retryDelayMs;
		ic.cancelWaitMs = 2000;
		if (relaxed) {
			ic.preflight.refusal = [](const JobSpec&) { return InstallRefusal::None; };
			ic.preflight.urlAllowed = [](const std::string& u) { return u.rfind("http://127.0.0.1:", 0) == 0; };
		}
		ic.verifyOnly = !full;
		ic.devCommitDelayMs = g_rigCommitDelayMs;
		if (g_useRemoveHook) ic.fileOps.remove = &hookRemove;
		ic.catalogBaseUrl = catalogBase;
		ic.catalogCacheDir = cacheDir;
		ic.fresh = fresh;
		ic.freshUrlMap = [this](const std::string& u) { return mapTo.empty() ? u : mapTo; };
		if (full) {
			ic.zipWriteFn = &hookWrite;
			ic.fileOps.rename = &hookRename;
			ic.fileOps.list = &hookList;
			ic.beforeExtract = [this](const std::string& d) { if (onBeforeExtract) onBeforeExtract(d); };
			ic.beforeCommit = [this](const std::string& d) { if (onBeforeCommit) onBeforeCommit(d); };
		}
		ic.preflight.freeSpace = [this](const std::string& r) -> std::optional<uint64_t> {
			if (!freeSeq.empty()) {
				const uint64_t v = freeSeq.front();
				if (freeSeq.size() > 1) freeSeq.erase(freeSeq.begin());
				return v;
			}
			if (freeBytes) return freeBytes;
			return freeSpace(r);
		};
		ic.beforeDownload = [this](const std::string& d) { if (before) before(d); };
		ic.onVerified = [this](const std::string& z) {
			verified.push_back(z);
			std::error_code ec;
			verifiedSizes.push_back(fs::file_size(z, ec));
		};
		inst = std::make_unique<Installer>(std::move(ic));
		jobs.setRunner(JobKind::Install, inst->runner());
		jobs.setRunner(JobKind::Update, inst->runner(JobKind::Update));
	}
	~Rig() {
		jobs.shutdown();
		worker.stop();
		worker.discardResults();
	}
	JobSpec spec(const std::string& url, const std::string& body, uint64_t size = 0) const {
		JobSpec s;
		s.slug = "testapp";
		s.name = "Test app";
		s.url = url;
		s.md5 = md5OfBody(body);
		s.archiveSize = size ? size : body.size();
		s.uncompressedSize = s.archiveSize * 2;
		s.targetRoot = root;
		s.device = "sd";
		return s;
	}
	bool anyStaging() const {
		const std::string d = root + "/apps/OpenShop/staging";
		if (!there(d)) return false;
		return !fs::is_empty(d);
	}
	bool journal() const { return there(root + "/apps/OpenShop/installed/.journal"); }
	Outcome run(const JobSpec& s, uint32_t timeoutMs = 15000) {
		Outcome o;
		const JobId id = jobs.add(JobKind::Install, s);
		CHECK(id != 0);
		CHECK(pump(jobs, [&] {
			for (const JobView& v : jobs.snapshot().line)
				if (v.id == id && v.confirmPending) {
					asked = v.confirm;
					allAsked.push_back(v.confirm);
					const int nth = asks;
					asks++;
					CHECK(v.state == JobState::AwaitingConfirmation && v.stageId == Stage::Confirming && std::string(v.stage) == "Waiting for your OK");
					if (whilePaused) whilePaused(v);
					CHECK(answer.has_value() || !answerSeq.empty());
					const bool yes = !answerSeq.empty() ? (size_t)nth < answerSeq.size() && answerSeq[(size_t)nth] : answer.value_or(false);
					CHECK(jobs.answerConfirmation(v.id, yes));
					CHECK(!jobs.answerConfirmation(v.id, true)); // a second answer is refused
				}
			return jobs.queue().activeCount() == 0;
		}, timeoutMs));
		for (const JobView& v : jobs.snapshot().history)
			if (v.id == id) {
				o.state = v.state;
				o.error = v.error;
				o.cardMaybeChanged = v.cardMaybeChanged;
				o.dir = v.dir;
				o.replaced = v.replaced;
				o.found = true;
			}
		return o;
	}
};

static const std::string kDamaged = "The download was damaged. Please try again.";
static const std::string kListingMismatch = "The shop's file doesn't match its listing right now. Try again later.";

static void testSuccess() {
	LoopbackServer srv;
	Rig rig;
	const std::string body = patternBody(300000);
	const Outcome o = rig.run(rig.spec(srv.url("/len/300000"), body));
	CHECK(o.found && o.state == JobState::Done && o.error.empty() && !o.cardMaybeChanged);
	CHECK(rig.verified.size() == 1);
	CHECK(rig.verifiedSizes.size() == 1 && rig.verifiedSizes[0] == 300000); // the committed download.zip, complete, when it was verified
	CHECK(!rig.anyStaging());   // the job's staging is gone afterwards
	CHECK(!rig.journal());      // and so is its start journal: the next job is not blocked
	CHECK(srv.requests().size() == 1);
	CHECK(net::netState(now()) == net::NetState::Up);
	// The request carries the app's User-Agent (OSC API guidelines) and no other identity.
	const std::string req = srv.requests()[0];
	CHECK(req.find("User-Agent: OpenShop/") != std::string::npos);
}

static void testBadMd5AndSizes() {
	LoopbackServer srv;
	Rig rig;
	const std::string body = patternBody(100000);
	JobSpec s = rig.spec(srv.url("/len/100000"), body);
	s.md5[0] = s.md5[0] == '0' ? '1' : '0';       // a hash the file can't match (what OPENSHOP_TEST_BAD_MD5 does)
	Outcome o = rig.run(s);
	CHECK(o.state == JobState::Failed && o.error == kDamaged);
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(rig.verified.empty());

	// Content-Length differs from the catalog's size -> TooLarge at the headers, no retry, nothing written.
	const size_t before = srv.requests().size();
	o = rig.run(rig.spec(srv.url("/len/100000"), body, 100001));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::TooLarge));
	CHECK(srv.requests().size() == before + 1);
	CHECK(!rig.anyStaging() && !rig.journal());

	// A chunked body (no Content-Length) one byte longer than the catalog says -> TooLarge at the first byte past the size.
	o = rig.run(rig.spec(srv.url("/chunked/100000/4096"), body, 99999));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::TooLarge));
	CHECK(!rig.anyStaging() && !rig.journal());

	// A chunked body that ends SHORT of the catalog's size ends "ok" at the transfer layer; verify calls it damaged.
	o = rig.run(rig.spec(srv.url("/chunked/100000/4096"), body, 100010));
	CHECK(o.state == JobState::Failed && o.error == kDamaged);
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(rig.verified.empty());

	// Right size, right bytes: still fine after all those failures (no journal or staging left to block it).
	o = rig.run(rig.spec(srv.url("/len/100000"), body));
	CHECK(o.state == JobState::Done);
	CHECK(rig.verified.size() == 1);
}

// ---- the stale catalog (user decision 2026-12-03): a mismatch asks the shop's current catalog before it says "damaged" -------------------------

// One app of /api/v4/contents, in the shape the real API has (what oscapi::parseContents reads). The archive URL is the shop's own host: the job
// maps it to the loopback server (Config::freshUrlMap).
static std::string contentsJson(const std::string& slug, const std::string& md5, uint64_t size, uint64_t uncompressed = 200000, const char* version = "2.0") {
	return std::string("[{\"slug\":\"") + slug + "\",\"name\":\"Test app\",\"author\":\"a\",\"authors\":[],\"category\":\"utilities\",\"contributors\":[],"
	       "\"description\":{\"short\":\"s\",\"long\":\"l\"},\"downloads\":1,\"assets\":{\"meta\":{\"url\":\"https://hbb1.oscwii.org/unzipped_apps/" + slug +
	       "/apps/" + slug + "/meta.xml\"},\"icon\":{\"url\":\"https://hbb1.oscwii.org/api/contents/" + slug + "/icon.png\",\"size\":10},\"archive\":{\"url\":\"https://hbb1.oscwii.org/api/contents/" +
	       slug + "/" + slug + ".zip\",\"hash\":\"" + md5 + "\",\"size\":" + std::to_string(size) + "},\"binary\":{\"url\":\"https://hbb1.oscwii.org/unzipped_apps/" + slug +
	       "/apps/" + slug + "/boot.dol\",\"hash\":\"d41f21924dd7a7d359721bbc53a782b0\",\"size\":100}},\"flags\":[],\"package_type\":\"dol\",\"peripherals\":[],\"release_date\":1644364800,"
	       "\"subdirectories\":[\"/apps/" + slug + "\"],\"supported_platforms\":[\"wii\"],\"uncompressed_size\":" + std::to_string(uncompressed) + ",\"version\":\"" + version + "\"}]";
}

static std::string flipDigit(std::string h) {
	h[0] = h[0] == '0' ? '1' : '0';
	return h;
}

static void testStaleCatalog() {
	const std::string body = patternBody(100000);
	const std::string good = md5OfBody(body);
	{ // the catalog changed: the job downloads again with the shop's current hash and ends Done; the new facts reach App
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", contentsJson("testapp", good, 100000));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good); // the catalog this job was queued from was out of date
		s.version = "1.0";       // ... and so was its version (the shop says 2.0 now)
		const Outcome o = rig.run(s);
		CHECK(o.found && o.state == JobState::Done && o.error.empty() && !o.cardMaybeChanged);
		// M1 (round 2): the job's own result carries the refreshed version, so JobView (and the toasts, the index) name what is on the card.
		CHECK(rig.jobs.snapshot().history.size() == 1 && rig.jobs.snapshot().history[0].version == "2.0" && rig.jobs.snapshot().history[0].archiveSize == 100000);
		CHECK(srv.requests().size() == 2 && cat.requests().size() == 1); // downloaded twice, the catalog asked once
		CHECK(rig.verified.size() == 1 && rig.verifiedSizes[0] == 100000); // only the second download was verified
		CHECK(!rig.anyStaging() && !rig.journal());
		const std::vector<FreshApp> f = rig.fresh->take();
		CHECK(f.size() == 1 && f[0].slug == "testapp" && f[0].archiveMd5 == good && f[0].archiveSize == 100000 && f[0].version == "2.0" &&
		      f[0].archiveUrl == srv.url("/len/100000") && f[0].uncompressedSize == 200000);
		CHECK(rig.fresh->take().empty());
		const std::string req = cat.requests()[0];
		CHECK(req.find("GET /api/v4/contents ") != std::string::npos && req.find("User-Agent: OpenShop/") != std::string::npos);
	}
	{ // the file on the server is another size than the catalog said (TooLarge at the headers): the same road
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", contentsJson("testapp", good, 100000));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body, 100001);
		s.version = "2.0"; // the same version: stays, and the corrected size shows
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Done && srv.requests().size() == 2 && cat.requests().size() == 1 && rig.fresh->take().size() == 1);
		CHECK(rig.jobs.snapshot().history[0].version == "2.0" && rig.jobs.snapshot().history[0].archiveSize == 100000);
	}
	{ // unchanged (the shop says what the job already had; user decision 2026-12-05): ListingMismatch, not "damaged"; nothing for App; no second download
		LoopbackServer srv, cat;
		const std::string wrong = flipDigit(good);
		cat.addRoute("/api/v4/contents", contentsJson("testapp", wrong, 100000));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = wrong;
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed && o.error == kListingMismatch && !o.cardMaybeChanged);
		CHECK(srv.requests().size() == 1 && cat.requests().size() == 1 && rig.fresh->take().empty() && rig.verified.empty());
		CHECK(!rig.anyStaging() && !rig.journal());
		CHECK(rig.jobs.snapshot().history[0].summary == "shop file doesn't match its listing");
		CHECK(rig.jobs.snapshot().history[0].version.empty()); // a failed job keeps what it was queued with
	}
	{ // the refreshed URL is not on the allowlist (the job checks it again, here): "damaged", and no download from it
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", contentsJson("testapp", good, 100000));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = "http://evil.example/api/contents/testapp/x.zip"; // what the (test) map makes of it; the rig's allowlist accepts only loopback
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed && o.error == kDamaged && srv.requests().size() == 1 && cat.requests().size() == 1 && rig.fresh->take().empty());
	}
	{ // the second download does not match either: "damaged", exactly one refresh and one retry, no loop, nothing handed on
		LoopbackServer srv, cat;
		const std::string alsoWrong = std::string(32, 'a');
		cat.addRoute("/api/v4/contents", contentsJson("testapp", alsoWrong, 100000));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed && o.error == kDamaged);
		CHECK(srv.requests().size() == 2 && cat.requests().size() == 1 && rig.fresh->take().empty() && rig.verified.empty());
		CHECK(!rig.anyStaging() && !rig.journal());
	}
	{ // the catalog cannot be fetched (503) or has no entry for the app: "damaged"
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", "busy", 503);
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		CHECK(rig.run(s).error == kDamaged && srv.requests().size() == 1 && cat.requests().size() == 1);
		LoopbackServer cat2;
		cat2.addRoute("/api/v4/contents", contentsJson("someotherapp", good, 100000));
		Rig rig2(true, true, 20, false, cat2.url("/api/v4"));
		rig2.mapTo = srv.url("/len/100000");
		CHECK(rig2.run(s).error == kDamaged && rig2.fresh->take().empty());
		LoopbackServer cat3;
		cat3.addRoute("/api/v4/contents", "<html>not json</html>");
		Rig rig3(true, true, 20, false, cat3.url("/api/v4"));
		CHECK(rig3.run(s).error == kDamaged);
	}
	{ // no catalog address (a build or test that does not refresh), the dev badmd5 flag, and an unreachable shop: "damaged" with no refresh or no wait
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", contentsJson("testapp", good, 100000));
		Rig plain(true, true, 20, false); // no catalogBaseUrl
		JobSpec s = plain.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		CHECK(plain.run(s).error == kDamaged && cat.requests().empty());
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		s.noRefresh = true; // OPENSHOP_TEST_BAD_MD5: the hash was spoiled on purpose and must stay "damaged"
		CHECK(rig.run(s).error == kDamaged && cat.requests().empty() && rig.fresh->take().empty());
		const JobSpec flipped = makeInstallSpec(AppEntry{}, "root", "sd", true);
		CHECK(flipped.noRefresh && !makeInstallSpec(AppEntry{}, "root", "sd", false).noRefresh);
		Rig down(true, true, 20, false, "http://127.0.0.1:1/api/v4"); // nothing listens there
		s.noRefresh = false;
		CHECK(down.run(s).error == kDamaged);
	}
	{ // the new facts do not fit the device (the new archive is much larger): the real reason, not "damaged"
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", contentsJson("testapp", good, 100000, 900ull << 20));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		rig.freeSeq = {1ull << 40, 8ull << 20}; // the job's own start check passes, the refreshed facts need far more than is left
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed && o.error.find("Not enough space") == 0 && srv.requests().size() == 1 && rig.fresh->take().empty());
	}
	{ // a cancel while the shop is being asked ends the job as Cancelled
		LoopbackServer srv, cat;
		cat.addStallRoute("/api/v4/contents");
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		const JobId id = rig.jobs.add(JobKind::Install, s);
		CHECK(id != 0);
		CHECK(pump(rig.jobs, [&] { return !cat.requests().empty(); }));
		CHECK(rig.jobs.cancel(id));
		CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }));
		CHECK(rig.jobs.snapshot().history.empty() && !rig.anyStaging() && !rig.journal());
	}
	{ // the SD cache learns it too: contents replaced, fetch time and app version kept; an unchanged answer leaves it alone
		LoopbackServer srv, cat;
		Temp cacheTmp;
		const std::string oldJson = contentsJson("testapp", flipDigit(good), 100000, 200000, "1.0");
		const std::string newJson = contentsJson("testapp", good, 100000);
		cat.addRoute("/api/v4/contents", newJson);
		const std::string base = cat.url("/api/v4");
		const std::string dir = cacheTmp.path + "/cache";
		{
			catcache::Cache c(dir);
			catcache::Bodies b;
			b.information = "[]";
			b.contents = oldJson;
			CHECK(c.write(b, base, "1.2.3", 1700000000));
		}
		Rig rig(true, true, 20, false, base, dir);
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		CHECK(rig.run(s).state == JobState::Done);
		// The cache is written by a net-worker job after the verify (round 2, L3): wait for generation 2.
		const uint32_t t0 = now();
		for (;;) {
			catcache::Cache cw(dir);
			catcache::Meta mw;
			if ((cw.readMeta(mw) == catcache::Cache::Status::Ok && mw.generation == 2) || now() - t0 > 10000) break;
			SDL_Delay(5);
		}
		catcache::Cache c(dir);
		catcache::Meta m;
		catcache::Bodies b;
		CHECK(c.readMeta(m) == catcache::Cache::Status::Ok && m.fetchedAt == 1700000000 && m.appVersion == "1.2.3" && m.baseUrl == base && m.generation == 2);
		CHECK(c.readBodies(m, b) == catcache::Cache::Status::Ok && b.contents && *b.contents == newJson && b.information && *b.information == "[]");
		// a job whose download matches never asks the shop, so the cache is not touched either
		const size_t asked = cat.requests().size();
		CHECK(rig.run(rig.spec(srv.url("/len/100000"), body)).state == JobState::Done && cat.requests().size() == asked);
		catcache::Cache c3(dir);
		catcache::Meta m3;
		CHECK(c3.readMeta(m3) == catcache::Cache::Status::Ok && m3.generation == 2);
	}
	{ // round 2, L3: a second mismatch (the shop's new facts did not hold up) leaves the SD cache alone
		LoopbackServer srv, cat;
		Temp cacheTmp;
		const std::string oldJson = contentsJson("testapp", flipDigit(good), 100000, 200000, "1.0");
		cat.addRoute("/api/v4/contents", contentsJson("testapp", std::string(32, 'a'), 100000));
		const std::string base = cat.url("/api/v4");
		const std::string dir = cacheTmp.path + "/cache";
		{
			catcache::Cache c(dir);
			catcache::Bodies b;
			b.information = "[]";
			b.contents = oldJson;
			CHECK(c.write(b, base, "1.2.3", 1700000000));
		}
		Rig rig(true, true, 20, false, base, dir);
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body);
		s.md5 = flipDigit(good);
		CHECK(rig.run(s).error == kDamaged && cat.requests().size() == 1);
		SDL_Delay(200); // a (wrongly) posted cache write would have run by now
		catcache::Cache c(dir);
		catcache::Meta m;
		catcache::Bodies b;
		CHECK(c.readMeta(m) == catcache::Cache::Status::Ok && m.generation == 1);
		CHECK(c.readBodies(m, b) == catcache::Cache::Status::Ok && b.contents && *b.contents == oldJson);
	}
	{ // round 2, L5: the damaged first-round file cannot be deleted (twice): no second download, WriteFailed; deleted on the second try: goes on
		LoopbackServer srv, cat;
		cat.addRoute("/api/v4/contents", contentsJson("testapp", good, 100000));
		g_useRemoveHook = true;
		{
			Rig rig(true, true, 20, false, cat.url("/api/v4"));
			rig.mapTo = srv.url("/len/100000");
			JobSpec s = rig.spec(srv.url("/len/100000"), body);
			s.md5 = flipDigit(good);
			g_zipRemoveFailures = 1000;
			const Outcome o = rig.run(s);
			g_zipRemoveFailures = 0;
			CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::WriteFailed, Device::Sd));
			CHECK(srv.requests().size() == 1 && cat.requests().size() == 1 && rig.fresh->take().empty() && rig.verified.empty());
		}
		{
			Rig rig(true, true, 20, false, cat.url("/api/v4"));
			rig.mapTo = srv.url("/len/100000");
			JobSpec s = rig.spec(srv.url("/len/100000"), body);
			s.md5 = flipDigit(good);
			g_zipRemoveFailures = 1; // only the first delete fails; the retry before round two works
			const Outcome o = rig.run(s);
			g_zipRemoveFailures = 0;
			CHECK(o.state == JobState::Done && srv.requests().size() == 3 && rig.fresh->take().size() == 1 && rig.verified.size() == 1);
		}
		g_useRemoveHook = false;
	}
}

static void testRedirectNeverFollowed() {
	LoopbackServer a, b;
	Rig rig;
	const std::string body = patternBody(5000);
	// A answers 302 to B (another http host). The download must fail with Redirects and B must never be contacted.
	a.addRawRoute("/api/x.zip", "HTTP/1.1 302 Found\r\nLocation: " + b.url("/len/5000") + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	const Outcome o = rig.run(rig.spec(a.url("/api/x.zip"), body));
	CHECK(o.state == JobState::Failed && o.error == "The shop's server sent an unexpected answer.");
	CHECK(a.requests().size() == 1);   // Redirects does not retry
	CHECK(b.requests().empty());       // the second host was never contacted
	CHECK(!rig.anyStaging() && !rig.journal());
	// The same for a redirect to https: nothing is followed and no TLS is attempted.
	a.addRawRoute("/api/y.zip", "HTTP/1.1 301 Moved\r\nLocation: https://example.org/y.zip\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	const Outcome o2 = rig.run(rig.spec(a.url("/api/y.zip"), body));
	CHECK(o2.state == JobState::Failed && o2.error == "The shop's server sent an unexpected answer.");
}

static void testRetryRules() {
	LoopbackServer srv;
	Rig rig;
	const std::string body = patternBody(2000);
	srv.addRoute("/e503", "busy", 503);
	srv.addRoute("/e404", "gone", 404);
	// 5xx: one automatic retry from zero, then the failure with the status.
	Outcome o = rig.run(rig.spec(srv.url("/e503"), body));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::HttpStatus, 503));
	CHECK(srv.requests().size() == 2);
	// 4xx: no retry.
	o = rig.run(rig.spec(srv.url("/e404"), body));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::HttpStatus, 404));
	CHECK(srv.requests().size() == 3);
	CHECK(!rig.anyStaging() && !rig.journal());

	// Connection refused: Connect is retryable, so two attempts, then the failure.
	int deadPort = 0;
	{
		LoopbackServer gone;
		deadPort = gone.port();
	}
	const uint32_t t0 = now();
	o = rig.run(rig.spec("http://127.0.0.1:" + std::to_string(deadPort) + "/len/2000", body));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::Connect));
	CHECK(now() - t0 < 8000);
	CHECK(!rig.anyStaging() && !rig.journal());

	// The pure table.
	CHECK(isRetryable(HttpError::NoNetwork, 0) && isRetryable(HttpError::Dns, 0) && isRetryable(HttpError::Connect, 0) &&
	      isRetryable(HttpError::Timeout, 0) && isRetryable(HttpError::HttpStatus, 500) && isRetryable(HttpError::HttpStatus, 599));
	CHECK(!isRetryable(HttpError::HttpStatus, 404) && !isRetryable(HttpError::HttpStatus, 302) && !isRetryable(HttpError::Io, 0) &&
	      !isRetryable(HttpError::TooLarge, 0) && !isRetryable(HttpError::Redirects, 0) && !isRetryable(HttpError::Cancelled, 0) &&
	      !isRetryable(HttpError::Parse, 0) && !isRetryable(HttpError::TlsRequired, 0));
}

static void testPreflightAtStart() {
	LoopbackServer srv;
	const std::string body = patternBody(3000);
	{
		// A non-OSC URL is refused before anything is submitted or created (AC 24): the real allowlist, no overrides.
		Rig rig(/*relaxed=*/false);
		const Outcome o = rig.run(rig.spec(srv.url("/len/3000"), body));
		CHECK(o.state == JobState::Failed && !o.error.empty());
		CHECK(srv.requests().empty());
		CHECK(!there(rig.root + "/apps"));   // nothing was created on the device
		// The queue-time check says the same.
		const PreflightResult pr = queueTimeCheck(rig.spec(srv.url("/len/3000"), body), Device::Sd, now());
		CHECK(!pr.ok());
	}
	{
		Rig rig;
		// Too little free space: refused before the download, with the amount needed.
		const JobSpec s = rig.spec(srv.url("/len/3000"), body);
		rig.freeBytes = 1000;
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed);
		CHECK(o.error == installErrorText(InstallError::NoSpace, Device::Sd, spaceNeeded(3000, 6000), 1000));
		CHECK(o.error.find("MB") != std::string::npos && o.error.find("SD card") != std::string::npos);
		CHECK(srv.requests().empty());
		CHECK(!there(rig.root + "/apps"));
		rig.freeBytes = spaceNeeded(3000, 6000); // exactly enough passes
		CHECK(rig.run(s).state == JobState::Done);
		rig.freeBytes.reset();
	}
	{
		// A network that is known to be down fails at job start, with no request.
		Rig rig;
		const size_t before = srv.requests().size();
		// The rig resets the state at construction; set Down now (within the 10 s the state holds).
		net::setNetState(net::NetState::Down, now());
		const Outcome o = rig.run(rig.spec(srv.url("/len/3000"), body));
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::NetworkDown));
		CHECK(srv.requests().size() == before);
		net::setNetState(net::NetState::Unknown, now());
		CHECK(rig.run(rig.spec(srv.url("/len/3000"), body)).state == JobState::Done);
	}
	{
		// No apps device: the job refuses with the plain text.
		Rig rig;
		JobSpec s = rig.spec(srv.url("/len/3000"), body);
		s.targetRoot.clear();
		s.device = "none";
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed && o.error == "No SD card or USB drive found.");
	}
}

// A real ENOSPC: the tmp file is a symlink to /dev/full, so the first flush of the 64 KB buffer fails with ENOSPC.
static void testEnospc() {
	if (!there("/dev/full")) {
		std::printf("installer_test: /dev/full missing, ENOSPC test skipped\n");
		return;
	}
	LoopbackServer srv;
	Rig rig;
	const std::string body = patternBody(400000);
	rig.before = [](const std::string& stage) {
		std::error_code ec;
		fs::create_symlink("/dev/full", stage + "/download.zip.tmp", ec);
	};
	const Outcome o = rig.run(rig.spec(srv.url("/len/400000"), body));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::Io));
	CHECK(srv.requests().size() == 1);   // Io is not retried
	CHECK(!rig.anyStaging() && !rig.journal());   // no .tmp (the symlink) and no staging left
	CHECK(rig.verified.empty());
	CHECK(fs::exists("/dev/full"));      // the symlink target was not touched
	rig.before = nullptr;
	CHECK(rig.run(rig.spec(srv.url("/len/400000"), body)).state == JobState::Done); // the next job works
}

// Cancel during the download: Cancelled, the staging and the journal are gone, and while it ran the claim and the journal held.
static void testCancelAndClaim() {
	LoopbackServer srv;
	Rig rig;
	srv.addStallRoute("/stall.zip", 100000);
	const JobSpec s = rig.spec(srv.url("/stall.zip"), patternBody(100000));
	const JobId id = rig.jobs.add(JobKind::Install, s);
	CHECK(id != 0);
	CHECK(pump(rig.jobs, [&] { return !rig.jobs.snapshot().line.empty() && rig.jobs.snapshot().line[0].state == JobState::Downloading; }));
	// While downloading: the staging dir and the start journal are on the card.
	CHECK(pump(rig.jobs, [&] { return rig.anyStaging() && rig.journal() && srv.requests().size() == 1; }));
	// A Cleanup job queued now waits behind the Install job (it is the running head of the FIFO) and cannot touch its staging.
	const JobId cl = rig.jobs.queueCleanup(rig.root, "sd");
	CHECK(cl != 0);
	for (int i = 0; i < 20; i++) {
		rig.jobs.update();
		SDL_Delay(10);
	}
	CHECK(rig.anyStaging() && rig.journal());
	const JobEntry* ce = rig.jobs.queue().find(cl);
	CHECK(ce && ce->state == JobState::Queued);
	// Cancel: the transfer is cancelled, the job ends Cancelled and cleans up.
	const uint32_t t0 = now();
	CHECK(rig.jobs.cancel(id));
	CHECK(rig.jobs.queue().find(id) && rig.jobs.queue().find(id)->state == JobState::Cancelled);
	CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }));
	CHECK(now() - t0 < 3000);
	CHECK(!rig.anyStaging() && !rig.journal());
	for (const JobView& v : rig.jobs.snapshot().history) CHECK(v.id != id); // no history entry for a cancelled job
	CHECK(rig.verified.empty());
}

// The net worker's Catalog class and icons keep working while the archive downloads, and the download's progress advances.
static void testOthersWhileDownloading() {
	LoopbackServer srv;
	Rig rig;
	const std::string body = patternBody(120000);
	const JobId id = rig.jobs.add(JobKind::Install, rig.spec(srv.url("/slow/120000/60000"), body));
	CHECK(id != 0);
	CHECK(pump(rig.jobs, [&] { return !rig.jobs.snapshot().line.empty() && rig.jobs.snapshot().line[0].state == JobState::Downloading; }));
	// A Catalog-class fetch submitted now must finish long before the ~2 s download does.
	std::atomic<bool> fetched{false};
	HttpRequest req;
	req.url = srv.url("/len/50");
	req.totalTimeoutMs = 5000;
	const net::JobId nid = rig.worker.submit(net::JobClass::Catalog, "test:catalog",
	    std::make_unique<net::HttpGetJob>(req, std::make_unique<MemorySink>(), [&fetched](HttpSink& s, const HttpResult& r, net::JobContext&) {
		    if (r.ok() && static_cast<MemorySink&>(s).body().size() == 50) fetched = true;
	    }));
	CHECK(nid != 0);
	std::vector<uint64_t> samples;
	const uint32_t t0 = now();
	bool fetchedBeforeEnd = false;
	pump(rig.jobs, [&] {
		const JobSnapshot& sn = rig.jobs.snapshot();
		if (!sn.line.empty() && sn.line[0].state == JobState::Downloading && sn.line[0].total == 120000) {
			if (samples.empty() || samples.back() != sn.line[0].done) samples.push_back(sn.line[0].done);
		}
		if (fetched && sn.line.size() == 1 && sn.line[0].state == JobState::Downloading) fetchedBeforeEnd = true;
		return rig.jobs.queue().activeCount() == 0;
	});
	CHECK(now() - t0 < 12000);
	CHECK(fetchedBeforeEnd);
	size_t distinct = 0;
	for (size_t i = 1; i < samples.size(); i++) distinct += samples[i] > samples[i - 1];
	CHECK(distinct >= 2);   // progress kept advancing
	bool rising = true;
	for (size_t i = 1; i < samples.size(); i++) rising = rising && samples[i] >= samples[i - 1];
	CHECK(rising);
	bool done = false;
	for (const JobView& v : rig.jobs.snapshot().history) done = done || (v.id == id && v.state == JobState::Done);
	CHECK(done);
}

// A net worker that is not running: submit() returns 0, the job fails at once (no retry, the NetState untouched) instead of hanging.
static void testWorkerNotRunning() {
	LoopbackServer srv;
	Rig rig(/*relaxed=*/true, /*startWorker=*/false);
	net::setNetState(net::NetState::Up, now());
	const Outcome o = rig.run(rig.spec(srv.url("/len/100"), patternBody(100)), 5000);
	CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::Unavailable));
	CHECK(o.error == "Downloads aren't available right now.");
	CHECK(srv.requests().empty());
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(net::netState(now()) == net::NetState::Up); // a rejected submit is not a network result
	net::setNetState(net::NetState::Unknown, now());
}

// App::shutdown's order while a download is stalled: beginShutdown, cancelAll, jobs.shutdown. Nothing is left behind.
static void testShutdownDuringDownload() {
	LoopbackServer srv;
	Rig rig;
	srv.addStallRoute("/stall.zip", 100000);
	const JobId id = rig.jobs.add(JobKind::Install, rig.spec(srv.url("/stall.zip"), patternBody(100000)));
	CHECK(id != 0);
	CHECK(pump(rig.jobs, [&] { return rig.anyStaging() && rig.journal() && srv.requests().size() == 1; }));
	const uint32_t t0 = now();
	rig.jobs.beginShutdown();
	rig.worker.cancelAll();
	rig.jobs.shutdown();
	CHECK(now() - t0 < 5000);
	CHECK(!rig.anyStaging() && !rig.journal());
}

// The net worker stops first (the "net job vanished" path): the job fails as unavailable and cleans up.
static void testWorkerStoppedDuringDownload() {
	LoopbackServer srv;
	Rig rig;
	srv.addStallRoute("/stall.zip", 100000);
	const JobId id = rig.jobs.add(JobKind::Install, rig.spec(srv.url("/stall.zip"), patternBody(100000)));
	CHECK(id != 0);
	CHECK(pump(rig.jobs, [&] { return rig.anyStaging() && rig.journal() && srv.requests().size() == 1; }));
	rig.worker.stop();
	CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }, 8000));
	// The stopped worker cancels the transfer, so the job ends Cancelled (no history entry); it must never end Done.
	for (const JobView& v : rig.jobs.snapshot().history) CHECK(v.id != id || v.state == JobState::Failed);
	CHECK(rig.verified.empty());
	CHECK(!rig.anyStaging() && !rig.journal());
}

// Bodies that do not match the size: a connection that closes early, and close-delimited short and long bodies.
static void testShortAndLongBodies() {
	LoopbackServer srv;
	Rig rig;
	const std::string b1000 = patternBody(1000);
	// Content-Length 1000, connection closes after 500: Io, no retry, nothing left.
	srv.addRawRoute("/short.zip", "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\nConnection: close\r\n\r\n" + patternBody(500));
	Outcome o = rig.run(rig.spec(srv.url("/short.zip"), b1000));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::Io));
	CHECK(srv.requests().size() == 1);
	CHECK(!rig.anyStaging() && !rig.journal());
	// No Content-Length, the connection closes after 500 of 1000: the transfer ends ok, verify calls it damaged.
	srv.addRawRoute("/nocl.zip", "HTTP/1.0 200 OK\r\nConnection: close\r\n\r\n" + patternBody(500));
	o = rig.run(rig.spec(srv.url("/nocl.zip"), b1000));
	CHECK(o.state == JobState::Failed && o.error == kDamaged);
	CHECK(!rig.anyStaging() && !rig.journal());
	// No Content-Length and 1001 bytes of 1000: TooLarge at the first byte past the size.
	srv.addRawRoute("/long.zip", "HTTP/1.0 200 OK\r\nConnection: close\r\n\r\n" + patternBody(1001));
	o = rig.run(rig.spec(srv.url("/long.zip"), b1000));
	CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::TooLarge));
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(rig.verified.empty());
}

// Cancel while the job waits out the retry delay: no second request, nothing left.
static void testCancelDuringRetryDelay() {
	LoopbackServer srv;
	Rig rig(/*relaxed=*/true, /*startWorker=*/true, /*retryDelayMs=*/3000);
	srv.addRoute("/e503", "busy", 503);
	const JobId id = rig.jobs.add(JobKind::Install, rig.spec(srv.url("/e503"), patternBody(10)));
	CHECK(id != 0);
	CHECK(pump(rig.jobs, [&] { return srv.requests().size() >= 1; }));
	SDL_Delay(100); // the runner is in the retry delay now
	const uint32_t t0 = now();
	CHECK(rig.jobs.cancel(id));
	CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }));
	CHECK(now() - t0 < 2500);
	CHECK(srv.requests().size() == 1);
	CHECK(!rig.anyStaging() && !rig.journal());
}


// ---- the full pipeline (Increment 8a): download, validate, extract, commit, manifest, staging removed -----------------------

static std::string fileText(const std::string& p) {
	std::string s;
	slurp(p, s);
	return s;
}

// Serves `zipBytes` at /app.zip and returns the spec for slug "fullapp" (a .dol package, hint "/config" unless given).
static JobSpec fullSpec(Rig& rig, LoopbackServer& srv, const std::string& zipBytes, std::vector<std::string> dirs = {"/config"}) {
	srv.addRawRoute("/app.zip", "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(zipBytes.size()) + "\r\nConnection: close\r\n\r\n" + zipBytes);
	JobSpec s = rig.spec(srv.url("/app.zip"), zipBytes);
	s.slug = "fullapp";
	s.packageType = static_cast<uint8_t>(PackageType::Dol);
	s.dirs = std::move(dirs);
	s.version = "1.2";
	return s;
}

static std::string buildZipBytes(const Temp& t, const std::vector<ZipEntrySpec>& e) {
	const std::string zp = t.path + "/../fixture-" + std::to_string(::getpid()) + ".zip";
	CHECK(buildZip(zp, e));
	std::string b;
	CHECK(slurp(zp, b));
	std::remove(zp.c_str());
	return b;
}

static const std::vector<ZipEntrySpec> kApp = {
    zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", patternBody(150000)), zfile("apps/fullapp/meta.xml", "<app/>"),
    zdir("apps/fullapp/data/"), zfile("apps/fullapp/data/a.bin", patternBody(70000), ZIP_CM_STORE), zdir("config/"), zdir("config/fullapp/"),
    zfile("config/fullapp/x.ini", "k=v\n"), zfile("readme.txt", "root file, skipped"), zfile("__MACOSX/apps/fullapp/._boot.dol", "junk")};

static void testFullInstall() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, /*full=*/true);
	const std::string zb = buildZipBytes(scratch, kApp);
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(o.found && o.state == JobState::Done && o.error.empty());
	CHECK(o.dir == "fullapp"); // the job reports the folder it installed (the toast names it)
	const std::string app = rig.root + "/apps/fullapp";
	CHECK(fileText(app + "/boot.dol") == patternBody(150000));
	CHECK(fileText(app + "/data/a.bin") == patternBody(70000));
	CHECK(fileText(app + "/meta.xml") == "<app/>");
	CHECK(fileText(rig.root + "/config/fullapp/x.ini") == "k=v\n");
	CHECK(!there(rig.root + "/readme.txt") && !there(rig.root + "/__MACOSX"));        // skipped, never written
	CHECK(!rig.anyStaging() && !rig.journal());
	const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
	CHECK(ml.status == LoadStatus::Ok && ml.manifest.slug == "fullapp" && ml.manifest.version == "1.2" && ml.manifest.device == "sd");
	CHECK(ml.manifest.archiveMd5 == md5OfBody(zb) && ml.manifest.installedAt > 1600000000);
	CHECK(ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].path == "apps/fullapp" && ml.manifest.dirs[0].created && ml.manifest.dirs[0].files.size() == 3);
	CHECK(ml.manifest.files.size() == 1 && ml.manifest.files[0].path == "config/fullapp/x.ini" && !ml.manifest.files[0].preexisting);
	CHECK(!ml.manifest.createdDirs.empty());

	// A second install of the same app is an update: a user file is kept, shipped files replaced, the manifest still lists only the archive's.
	CHECK(spit(app + "/save.dat", "my save"));
	CHECK(spit(app + "/boot.dol", "stale"));
	const Outcome o2 = rig.run(fullSpec(rig, srv, zb));
	CHECK(o2.state == JobState::Done && o2.dir == "fullapp");
	CHECK(fileText(app + "/save.dat") == "my save" && fileText(app + "/boot.dol") == patternBody(150000));
	const ManifestLoad m2 = loadManifest(rig.root, "fullapp", "sd");
	CHECK(m2.status == LoadStatus::Ok && m2.manifest.dirs.size() == 1 && m2.manifest.dirs[0].files.size() == 3);
	CHECK(m2.manifest.dirs[0].created); // the old value is kept on update
	CHECK(!rig.anyStaging() && !rig.journal());
}

// ---- "Check downloads" off (M4 28a, JobSpec::checkMd5 = false) --------------------------------------------------------------------------------

// Runs `fn` with stderr (where LOG() writes) redirected to a file, and returns what was written.
template <typename Fn> static std::string loggedBy(Fn fn) {
	Temp t;
	const std::string path = t.path + "/log.txt";
	std::fflush(stderr);
	const int keep = dup(2);
	const int fd = open(path.c_str(), O_CREAT | O_WRONLY | O_APPEND, 0600);
	CHECK(keep >= 0 && fd >= 0);
	dup2(fd, 2);
	close(fd);
	fn();
	std::fflush(stderr);
	dup2(keep, 2);
	close(keep);
	const std::string out = fileText(path);
	std::fputs(out.c_str(), stderr); // failures printed meanwhile must not be lost
	return out;
}

static void testCheckDownloadsOff() {
	CHECK(JobSpec{}.checkMd5 && makeInstallSpec(AppEntry{}, "root", "sd", true).checkMd5); // on unless the queue says otherwise
	{ // a wrong MD5: installed, both digests logged, the catalog never asked, and the record holds the real digest
		LoopbackServer srv, cat;
		Temp scratch;
		Rig rig(true, true, 20, /*full=*/true, cat.url("/api/v4"));
		const std::string zb = buildZipBytes(scratch, kApp);
		cat.addRoute("/api/v4/contents", contentsJson("testapp", md5OfBody(zb), zb.size()));
		JobSpec s = fullSpec(rig, srv, zb);
		s.md5 = flipDigit(md5OfBody(zb));
		s.checkMd5 = false;
		Outcome o;
		const std::string log = loggedBy([&] { o = rig.run(s); });
		CHECK(o.found && o.state == JobState::Done && o.error.empty() && !o.cardMaybeChanged);
		CHECK(log.find("md5 " + md5OfBody(zb) + " differs from the listing's " + s.md5 + "; not compared (Check downloads is off)") != std::string::npos);
		CHECK(log.find("damaged") == std::string::npos);
		CHECK(cat.requests().empty() && srv.requests().size() == 1 && rig.fresh->take().empty());
		CHECK(fileText(rig.root + "/apps/fullapp/boot.dol") == patternBody(150000));
		const ManifestLoad ml = loadManifest(rig.root, s.slug, "sd");
		CHECK(ml.status == LoadStatus::Ok && ml.manifest.archiveMd5 == md5OfBody(zb) && ml.manifest.archiveMd5 != s.md5);
		CHECK(!rig.anyStaging() && !rig.journal());
		// dev badmd5 (noRefresh) installs too, and a matching digest says so.
		s.noRefresh = true;
		CHECK(rig.run(s).state == JobState::Done);
		s.md5 = md5OfBody(zb);
		const std::string same = loggedBy([&] { o = rig.run(s); });
		CHECK(o.state == JobState::Done && same.find("matches the listing's (Check downloads is off)") != std::string::npos);
	}
	{ // two jobs in line, each with the value it was queued with
		LoopbackServer srv;
		Rig rig;
		const std::string body = patternBody(100000);
		JobSpec off = rig.spec(srv.url("/len/100000"), body);
		off.md5 = flipDigit(off.md5);
		JobSpec on = off;
		on.slug = "otherapp";
		off.checkMd5 = false;
		const JobId a = rig.jobs.add(JobKind::Install, off), b = rig.jobs.add(JobKind::Install, on);
		CHECK(a != 0 && b != 0 && pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }, 15000));
		int seen = 0;
		for (const JobView& v : rig.jobs.snapshot().history) {
			if (v.id == a) { seen++; CHECK(v.state == JobState::Done); }
			if (v.id == b) { seen++; CHECK(v.state == JobState::Failed && v.error == kDamaged); }
		}
		CHECK(seen == 2);
	}
	{ // the size checks are unchanged
		LoopbackServer srv;
		Rig rig;
		const std::string body = patternBody(100000);
		auto off = [&](JobSpec s) { s.checkMd5 = false; return rig.run(s); };
		Outcome o = off(rig.spec(srv.url("/len/100000"), body, 100001)); // Content-Length differs from the listing
		CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::TooLarge));
		o = off(rig.spec(srv.url("/chunked/100000/4096"), body, 99999)); // one byte too many
		CHECK(o.state == JobState::Failed && o.error == downloadErrorText(HttpError::TooLarge));
		o = off(rig.spec(srv.url("/chunked/100000/4096"), body, 100010)); // short
		CHECK(o.state == JobState::Failed && o.error == kDamaged);
		CHECK(!rig.anyStaging() && !rig.journal() && rig.verified.empty());
	}
	{ // a size mismatch still asks the shop: unchanged listing -> ListingMismatch (a short body)
		LoopbackServer srv, cat;
		const std::string body = patternBody(100000);
		cat.addRoute("/api/v4/contents", contentsJson("testapp", md5OfBody(body), 100010));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/chunked/100000/4096");
		JobSpec s = rig.spec(srv.url("/chunked/100000/4096"), body, 100010);
		s.checkMd5 = false;
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Failed && o.error == kListingMismatch && cat.requests().size() == 1 && srv.requests().size() == 1);
	}
	{ // a changed listing -> a second download, whose size alone is compared
		LoopbackServer srv, cat;
		const std::string body = patternBody(100000);
		cat.addRoute("/api/v4/contents", contentsJson("testapp", std::string(32, 'a'), 100000));
		Rig rig(true, true, 20, false, cat.url("/api/v4"));
		rig.mapTo = srv.url("/len/100000");
		JobSpec s = rig.spec(srv.url("/len/100000"), body, 100001);
		s.checkMd5 = false;
		const Outcome o = rig.run(s);
		CHECK(o.state == JobState::Done && cat.requests().size() == 1 && srv.requests().size() == 2 && rig.verified.size() == 1);
	}
	{ // hostile archives are still refused, with the same answer as with the check on
		LoopbackServer srv;
		Temp scratch;
		Rig rig(true, true, 20, /*full=*/true);
		const std::vector<std::string> hostile = {
		    "apps/OpenShop/settings.ini",      // OpenShop's own folder
		    "../escaped-28a",                  // traversal out of the card
		    "apps/fullapp/../../escaped-28a",  // traversal from inside the app
		    "/escaped-28a",                    // an absolute path
		    "sd:/escaped-28a",                 // ... and with a device
		    "private/escaped-28a",             // a system root
		    "title/escaped-28a",
		};
		for (const std::string& name : hostile) {
			const std::string zb = buildZipBytes(scratch, {zfile("apps/fullapp/boot.dol", patternBody(100)), zfile(name, "x")});
			const Outcome checked = rig.run(fullSpec(rig, srv, zb));
			JobSpec s = fullSpec(rig, srv, zb);
			s.md5 = flipDigit(md5OfBody(zb));
			s.checkMd5 = false;
			Outcome o;
			const std::string log = loggedBy([&] { o = rig.run(s); });
			CHECK(log.find("not compared (Check downloads is off)") != std::string::npos); // it got past the MD5 and was refused as an archive
			CHECK(checked.state == JobState::Failed && o.state == JobState::Failed);
			CHECK(!o.error.empty() && o.error != kDamaged && o.error == checked.error);
			CHECK(!there(rig.root + "/apps/fullapp") && !there(rig.root + "/apps/OpenShop/settings.ini"));
			CHECK(!there(rig.root + "/escaped-28a") && !there(rig.root + "/../escaped-28a") && !there(rig.root + "/private") && !there(rig.root + "/title"));
			CHECK(!rig.anyStaging() && !rig.journal());
		}
	}
}

// The reported folder is the archive's, not the slug: an app "fullapp" whose archive ships apps/Odd Name/ reports "Odd Name"; a failed
// job reports none.
static void testReportedDir() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/OddName/"), zfile("apps/OddName/boot.dol", patternBody(2000))});
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(o.found && o.state == JobState::Done && o.dir == "OddName");
	const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
	CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].path == "apps/OddName");
	JobSpec bad = fullSpec(rig, srv, zb);
	bad.md5[0] = bad.md5[0] == '0' ? '1' : '0';
	const Outcome f = rig.run(bad);
	CHECK(f.found && f.state == JobState::Failed && f.dir.empty());
}

// A hand-made apps/<slug>/ without a manifest, holding a save file: unpacked over, no question (user decision 2026-11-25).
static void testOwnFolderWithoutManifest() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	CHECK(makeDirs(rig.root + "/apps/FullApp"));
	CHECK(spit(rig.root + "/apps/FullApp/save.dat", "keep me"));
	CHECK(spit(rig.root + "/apps/FullApp/boot.dol", "old"));
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(o.state == JobState::Done && o.dir == "FullApp"); // the real on-disk casing
	CHECK(fileText(rig.root + "/apps/FullApp/save.dat") == "keep me" && fileText(rig.root + "/apps/FullApp/boot.dol") == patternBody(150000));
	const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
	CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].path == "apps/FullApp");
	CHECK(!ml.manifest.dirs[0].created && ml.manifest.dirs[0].adopted && ml.manifest.dirs[0].files.size() == 3); // only the archive's files
	for (const ManifestPath& f : ml.manifest.dirs[0].files) CHECK(f.path.find("save.dat") == std::string::npos);
	CHECK(!rig.anyStaging() && !rig.journal());
}

// An update through the whole pipeline whose archive swaps the boot file (user decision 2026-12-01): the hand install's boot.dol is replaced by the
// archive's boot.elf and is NOT carried over; the user's save stays; the manifest lists only what the archive wrote.
static void testUpdateSwapsBootFile() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.elf", patternBody(3000)),
	                                               zfile("apps/fullapp/meta.xml", "<app/>")});
	CHECK(makeDirs(rig.root + "/apps/fullapp"));
	CHECK(spit(rig.root + "/apps/fullapp/save.dat", "keep me"));
	CHECK(spit(rig.root + "/apps/fullapp/boot.dol", "old program"));
	CHECK(spit(rig.root + "/apps/fullapp/icon.png", "icon"));
	JobSpec elfSpec = fullSpec(rig, srv, zb);
	elfSpec.packageType = static_cast<uint8_t>(PackageType::Elf);
	const Outcome o = rig.run(elfSpec);
	CHECK(o.state == JobState::Done && o.dir == "fullapp");
	CHECK(fileText(rig.root + "/apps/fullapp/boot.elf") == patternBody(3000));
	CHECK(!there(rig.root + "/apps/fullapp/boot.dol")); // HBC must not find a stale program
	CHECK(fileText(rig.root + "/apps/fullapp/save.dat") == "keep me" && fileText(rig.root + "/apps/fullapp/icon.png") == "icon");
	const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
	CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].files.size() == 2);
	for (const ManifestPath& f : ml.manifest.dirs[0].files) CHECK(f.path.find("boot.dol") == std::string::npos);
	CHECK(!rig.anyStaging() && !rig.journal());
	// and back: the next version ships boot.dol again, so the boot.elf of the previous version is not kept
	const std::string zb2 = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", patternBody(2000)),
	                                                zfile("apps/fullapp/meta.xml", "<app/>")});
	const Outcome o2 = rig.run(fullSpec(rig, srv, zb2));
	CHECK(o2.state == JobState::Done);
	CHECK(fileText(rig.root + "/apps/fullapp/boot.dol") == patternBody(2000) && !there(rig.root + "/apps/fullapp/boot.elf"));
	CHECK(fileText(rig.root + "/apps/fullapp/save.dat") == "keep me");
}

// Refusals before anything is written: another app's folder, a foreign existing folder, undeclared folders, hostile layouts.
static void testRefusals() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	auto untouched = [&] { return !rig.anyStaging() && !rig.journal() && !there(rig.root + "/apps/fullapp") && !there(rig.root + "/config"); };

	// (1) an existing apps/<dir> that is not this app's and has no manifest: the job pauses (AwaitingConfirmation, Increment 10) with the
	// replace question. While it waits nothing outside staging has changed, and the claim and the journal are held.
	const std::string other = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/otherdir/"), zfile("apps/otherdir/boot.dol", "x"), zfile("apps/otherdir/new.txt", "n")});
	CHECK(makeDirs(rig.root + "/apps/OtherDir"));
	CHECK(spit(rig.root + "/apps/OtherDir/mine.txt", "mine"));
	CHECK(spit(rig.root + "/apps/OtherDir/boot.dol", "theirs"));
	rig.whilePaused = [&](const JobView&) {
		CHECK(rig.anyStaging() && rig.journal() && !there(rig.root + "/apps/fullapp") && !there(rig.root + "/apps/OpenShop/installed/fullapp.json"));
		CHECK(fileText(rig.root + "/apps/OtherDir/boot.dol") == "theirs" && !there(rig.root + "/apps/OtherDir/new.txt"));
	};
	rig.answer = false; // declined: nothing is written, staging and the journal are gone, the job leaves no history entry
	Outcome o = rig.run(fullSpec(rig, srv, other));
	CHECK(rig.asks == 1 && rig.asked.undeclared.empty() && rig.asked.replaceDirs.size() == 1 && rig.asked.replaceDirs[0] == "otherdir");
	CHECK(!o.found);
	CHECK(fileText(rig.root + "/apps/OtherDir/mine.txt") == "mine" && fileText(rig.root + "/apps/OtherDir/boot.dol") == "theirs" && !there(rig.root + "/apps/OtherDir/new.txt"));
	CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/apps/OpenShop/installed/fullapp.json") && !there(rig.root + "/apps/otherdir/new.txt"));
	rig.answer = true; // confirmed: the archive's files replace the folder's, its other files stay, the manifest says "not created, not adopted"
	o = rig.run(fullSpec(rig, srv, other));
	CHECK(rig.asks == 2 && o.found && o.state == JobState::Done && o.dir == "OtherDir");
	CHECK(fileText(rig.root + "/apps/OtherDir/mine.txt") == "mine" && fileText(rig.root + "/apps/OtherDir/boot.dol") == "x" &&
	      fileText(rig.root + "/apps/OtherDir/new.txt") == "n");
	{
		const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
		CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].path == "apps/OtherDir");
		CHECK(!ml.manifest.dirs[0].created && !ml.manifest.dirs[0].adopted && ml.manifest.dirs[0].files.size() == 2);
		for (const ManifestPath& f : ml.manifest.dirs[0].files) CHECK(f.path.find("mine.txt") == std::string::npos);
	}
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(removeManifest(rig.root, "fullapp"));
	{
		std::error_code ec;
		fs::remove_all(rig.root + "/apps/OtherDir", ec);
	}
	rig.answer.reset();
	rig.whilePaused = nullptr;
	rig.asks = 0;

	// (2) an app folder that another installed app's manifest owns.
	Manifest m;
	m.slug = "other";
	m.device = "sd";
	m.version = "1";
	m.dirs.push_back({});
	m.dirs[0].path = "apps/fullapp";
	m.dirs[0].created = true;
	m.dirs[0].files.push_back({"apps/fullapp/boot.dol", true});
	CHECK(saveManifest(rig.root, m));
	const std::string app = buildZipBytes(scratch, kApp);
	// Increment 19: the job asks (nobody was asked before queueing); declined, nothing is changed, the other app's record included.
	rig.answer = false;
	o = rig.run(fullSpec(rig, srv, app));
	CHECK(rig.asks == 1 && !o.found && rig.asked.replaceApps.size() == 1 && rig.asked.replaceApps[0].slug == "other" && rig.asked.undeclared.empty());
	CHECK(rig.asked.replaceApps[0].shared == std::vector<std::string>{"fullapp"});
	CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/apps/fullapp") && !there(rig.root + "/config"));
	CHECK(loadManifest(rig.root, "other", "sd").status == LoadStatus::Ok);
	rig.answer.reset();
	rig.asks = 0;
	CHECK(removeManifest(rig.root, "other"));

	// (3) undeclared folder (the hint lists only /config): the job pauses with the folder's real name before extracting anything.
	const std::string undeclared = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", "x"), zdir("extra/"), zfile("extra/y.txt", "y")});
	rig.whilePaused = [&](const JobView& v) {
		CHECK(v.confirm.undeclared.size() == 1 && v.confirm.undeclared[0] == "extra" && v.confirm.replaceDirs.empty());
		CHECK(rig.anyStaging() && rig.journal() && !there(rig.root + "/apps/fullapp") && !there(rig.root + "/extra") && !there(rig.root + "/config"));
	};
	rig.answer = false; // declined: nothing is written (AC 6, confirmation case)
	o = rig.run(fullSpec(rig, srv, undeclared));
	CHECK(rig.asks == 1 && !o.found && rig.asked.undeclared.size() == 1);
	CHECK(untouched() && !there(rig.root + "/extra"));
	rig.answer = true;  // confirmed: the folder is written like the declared ones
	o = rig.run(fullSpec(rig, srv, undeclared));
	CHECK(rig.asks == 2 && o.state == JobState::Done && fileText(rig.root + "/extra/y.txt") == "y" && fileText(rig.root + "/apps/fullapp/boot.dol") == "x");
	CHECK(!rig.anyStaging() && !rig.journal());
	{
		const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
		CHECK(ml.status == LoadStatus::Ok && ml.manifest.files.size() == 1 && ml.manifest.files[0].path == "extra/y.txt");
		// The confirmed folder did not exist before, so the manifest records it as created: Delete can remove it again.
		bool createdExtra = false;
		for (const ManifestPath& cd : ml.manifest.createdDirs) createdExtra = createdExtra || cd.path == "extra";
		CHECK(createdExtra);
	}
	{
		std::error_code ec;
		fs::remove_all(rig.root + "/apps/fullapp", ec);
		fs::remove_all(rig.root + "/extra", ec);
	}
	CHECK(removeManifest(rig.root, "fullapp"));
	rig.answer.reset();
	rig.whilePaused = nullptr;
	rig.asks = 0;
	// ... and with the hint listing the folder nothing is asked (the question channel is not used).
	o = rig.run(fullSpec(rig, srv, undeclared, {"/extra"}));
	CHECK(rig.asks == 0 && o.state == JobState::Done && fileText(rig.root + "/extra/y.txt") == "y" && fileText(rig.root + "/apps/fullapp/boot.dol") == "x");
	{
		std::error_code ec;
		fs::remove_all(rig.root + "/apps/fullapp", ec);
		fs::remove_all(rig.root + "/extra", ec);
		fs::remove_all(rig.root + "/config", ec);
	}
	CHECK(removeManifest(rig.root, "fullapp"));

	// (4) hostile or unusable archives: refused whole, nothing written.
	for (const std::vector<ZipEntrySpec>& bad : std::vector<std::vector<ZipEntrySpec>>{
	         {zfile("apps/fullapp/boot.dol", "x"), zfile("apps/OpenShop/evil", "x")},      // OpenShop's own folder
	         {zfile("apps/fullapp/boot.dol", "x"), zfile("private/x", "x")},                // a system root
	         {zfile("apps/fullapp/boot.dol", "x"), zfile("apps/fullapp/../../x", "x")},    // traversal
	         {zfile("apps/fullapp/readme.txt", "no boot file")},                            // nothing to launch
	         {zfile("apps/fullapp/boot.dol", "x"), zfile("apps/fullapp/a\\b.txt", "x")}}) { // a backslash
		o = rig.run(fullSpec(rig, srv, buildZipBytes(scratch, bad)));
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::UnsupportedArchive));
		CHECK(untouched());
	}
	// Not an archive at all (the checksum matches, the content is junk).
	o = rig.run(fullSpec(rig, srv, patternBody(5000)));
	CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::UnreadableArchive));
	CHECK(untouched());
}

// The post-download space check uses the zip's own declared total: pre-flight says yes, the re-check after the download says no.
static void testSpaceAfterDownload() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	JobSpec s = fullSpec(rig, srv, zb);
	const uint64_t declared = 150000 + 6 + 70000 + 4;
	// declared + 1 MB + one cluster (the default 32 KB: the injected free space carries no cluster size) per written entry: apps/,
	// apps/fullapp/, boot.dol, meta.xml, data/, a.bin, config/, config/fullapp/, x.ini = 9 (the root file and __MACOSX are skipped).
	const uint64_t need = declared + 1024 * 1024 + 9 * kDefaultClusterBytes;
	rig.freeSeq = {spaceNeeded(s.archiveSize, s.uncompressedSize), need - 1};
	Outcome o = rig.run(s);
	CHECK(o.state == JobState::Failed);
	CHECK(o.error == installErrorText(InstallError::NoSpace, Device::Sd, need, need - 1));
	CHECK(srv.requests().size() == 1);   // the download did happen: this is the post-download check
	CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/apps/fullapp"));
	rig.freeSeq = {spaceNeeded(s.archiveSize, s.uncompressedSize), need}; // exactly enough
	CHECK(rig.run(s).state == JobState::Done);
}

// ENOSPC in the middle of the extraction: clean failure, staging gone, an existing version untouched.
static void testEnospcMidExtract() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done);
	const std::string app = rig.root + "/apps/fullapp";
	CHECK(spit(app + "/boot.dol", "launchable old version"));
	CHECK(spit(app + "/save.dat", "save"));
	g_failWriteAfter = 100000;   // fails inside boot.dol
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	g_failWriteAfter = -1;
	CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::WriteFailed, Device::Sd));
	CHECK(fileText(app + "/boot.dol") == "launchable old version" && fileText(app + "/save.dat") == "save");
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done);   // the next job works
	CHECK(fileText(app + "/boot.dol") == patternBody(150000));
}

// Cancel during the extraction and at the commit hand-over: no staging, no journal, the existing version untouched and launchable.
static void testCancelExtractAndHandOver() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done);
	const std::string app = rig.root + "/apps/fullapp";
	CHECK(spit(app + "/boot.dol", "launchable old version"));

	std::atomic<bool> inHook{false}, release{false};
	auto hold = [&](const std::string&) {
		inHook = true;
		const uint32_t t0 = now();
		while (!release && now() - t0 < 10000) SDL_Delay(2);
	};
	for (int phase = 0; phase < 2; phase++) {
		inHook = false;
		release = false;
		(phase == 0 ? rig.onBeforeExtract : rig.onBeforeCommit) = hold;
		const JobId id = rig.jobs.add(JobKind::Install, fullSpec(rig, srv, zb));
		CHECK(id != 0);
		CHECK(pump(rig.jobs, [&] { return inHook.load(); }));
		CHECK(rig.anyStaging() && rig.journal());     // staging and the start journal exist while it works
		CHECK(rig.jobs.cancel(id));                   // refused only once the commit began
		release = true;
		CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }));
		for (const JobView& v : rig.jobs.snapshot().history) CHECK(v.id != id); // cancelled: no history entry
		CHECK(!rig.anyStaging() && !rig.journal());
		CHECK(fileText(app + "/boot.dol") == "launchable old version");
		(phase == 0 ? rig.onBeforeExtract : rig.onBeforeCommit) = nullptr;
	}
}

// Increment 16: leaving DURING a real commit. The commit is paused inside (after its journal is written, before the first rename), the exit begins
// (queued jobs dropped, the net transfers cancelled, the install worker asked to stop) and is polled the way the main loop does; the commit is waited for
// and finished: the app folder ends fully new, the journal and staging are gone, and the job is Done (never cut, never Cancelled).
static void testExitDuringRealCommit() {
	LoopbackServer srv;
	Temp scratch;
	const std::string zb = buildZipBytes(scratch, kApp);
	g_rigCommitDelayMs = 1500;
	Rig slow(true, true, 20, true);
	g_rigCommitDelayMs = 0;
	CHECK(slow.run(fullSpec(slow, srv, zb)).state == JobState::Done); // a first install (it pauses too); the next one is an update
	const std::string app2 = slow.root + "/apps/fullapp";
	CHECK(spit(app2 + "/boot.dol", "launchable old version"));
	const JobId id = slow.jobs.add(JobKind::Install, fullSpec(slow, srv, zb));
	const JobId queued = slow.jobs.add(JobKind::Install, fullSpec(slow, srv, zb)); // waits behind it: must be dropped
	CHECK(id != 0 && queued != 0);
	CHECK(pump(slow.jobs, [&] { return !slow.jobs.snapshot().line.empty() && slow.jobs.snapshot().line[0].id == id && slow.jobs.snapshot().line[0].inCommit; }));
	CHECK(slow.jobs.committingNow() && slow.journal()); // the commit journal is on the card
	const uint32_t t0 = now();
	slow.jobs.beginShutdown();
	slow.worker.cancelAll();
	Jobs::StopState st = Jobs::StopState::Waiting;
	int waited = 0;
	while (st == Jobs::StopState::Waiting && now() - t0 < 20000) {
		st = slow.jobs.pollShutdown();
		if (st == Jobs::StopState::Waiting) {
			waited++;
			SDL_Delay(5);
		}
	}
	std::printf("  exit during a real commit (1500 ms pause inside): waited %u ms, %d poll(s)\n", now() - t0, waited);
	CHECK(st == Jobs::StopState::Stopped && !slow.jobs.detachedWorker());
	CHECK(now() - t0 > 500); // it waited for the commit
	CHECK(fileText(app2 + "/boot.dol") == patternBody(150000) && fileText(app2 + "/data/a.bin") == patternBody(70000)); // fully new
	CHECK(!slow.anyStaging() && !slow.journal());
	CHECK(fileText(slow.root + "/apps/OpenShop/installed/fullapp.json").find("\"fullapp\"") != std::string::npos);
	bool sawDone = false, sawQueued = false;
	for (const JobEntry& e : slow.jobs.queue().history()) { // (the snapshot is no longer rebuilt once the exit began)
		if (e.id == id) sawDone = e.state == JobState::Done;
		if (e.id == queued) sawQueued = true;
	}
	CHECK(sawDone && !sawQueued); // the running one finished, the queued one is not in the history (dropped)
}

// A commit step that fails is rolled back by the commit itself: the job fails, nothing changed, staging and journal are gone.
static void testCommitFailureRollsBack() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	g_failCommitRename = true;
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	g_failCommitRename = false;
	CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::CommitFailed, Device::Sd) && !o.cardMaybeChanged);
	CHECK(!there(rig.root + "/apps/fullapp") && !there(rig.root + "/config") && !there(rig.root + "/apps/OpenShop/installed/fullapp.json"));
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done);
}

// Install on the USB device: the manifest lives on that device's root, and the other root is never touched.
static void testUsbDevice() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);   // rig.root plays the usb drive
	Temp sd;
	const std::string zb = buildZipBytes(scratch, kApp);
	JobSpec s = fullSpec(rig, srv, zb);
	s.device = "usb";
	const Outcome o = rig.run(s);
	CHECK(o.state == JobState::Done);
	CHECK(there(rig.root + "/apps/OpenShop/installed/fullapp.json") && there(rig.root + "/apps/fullapp/boot.dol"));
	CHECK(loadManifest(rig.root, "fullapp", "usb").status == LoadStatus::Ok);
	CHECK(loadManifest(rig.root, "fullapp", "sd").status == LoadStatus::Corrupt); // a record for the other device is foreign
	CHECK(fs::is_empty(sd.path));   // the other root: nothing changed
}

// ---- review fixes of Increment 8a (2026-11-27) -------------------------------------------------------------------------------

// The user deleted apps/<dir> (and the outside folder) by hand; the manifest is still there. A reinstall is an update of what is not
// there any more: it must work, not fail on the missing folder.
static void testReinstallAfterUserDeletedFolder() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done);
	std::error_code ec;
	fs::remove_all(rig.root + "/apps/fullapp", ec);
	fs::remove_all(rig.root + "/config", ec);
	CHECK(loadManifest(rig.root, "fullapp", "sd").status == LoadStatus::Ok);
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(o.state == JobState::Done && o.error.empty());
	CHECK(fileText(rig.root + "/apps/fullapp/boot.dol") == patternBody(150000) && fileText(rig.root + "/config/fullapp/x.ini") == "k=v\n");
	const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
	CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].files.size() == 3);
	CHECK(!rig.anyStaging() && !rig.journal());
}

// An archive with two app folders, one of them somebody else's: asks once for the foreign one. Declined: neither folder is touched or
// created. Confirmed: both are installed, the foreign folder keeps its other files.
static void testMultiDirWithForeignFolder() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", "n"), zdir("apps/foreign/"),
	                                                zfile("apps/foreign/boot.dol", "n"), zfile("apps/foreign/new.txt", "n")});
	CHECK(makeDirs(rig.root + "/apps/foreign"));
	CHECK(spit(rig.root + "/apps/foreign/boot.dol", "theirs"));
	CHECK(spit(rig.root + "/apps/foreign/save.dat", "theirs too"));
	rig.answer = false;
	Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(rig.asks == 1 && rig.asked.replaceDirs.size() == 1 && rig.asked.replaceDirs[0] == "foreign" && !o.found);
	CHECK(!there(rig.root + "/apps/fullapp"));                                            // the good folder was not created either
	CHECK(fileText(rig.root + "/apps/foreign/boot.dol") == "theirs" && !there(rig.root + "/apps/foreign/new.txt"));
	CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/apps/OpenShop/installed/fullapp.json"));
	rig.answer = true;
	o = rig.run(fullSpec(rig, srv, zb));
	CHECK(rig.asks == 2 && o.state == JobState::Done);
	CHECK(fileText(rig.root + "/apps/fullapp/boot.dol") == "n" && fileText(rig.root + "/apps/foreign/boot.dol") == "n" &&
	      fileText(rig.root + "/apps/foreign/new.txt") == "n" && fileText(rig.root + "/apps/foreign/save.dat") == "theirs too");
	const ManifestLoad ml = loadManifest(rig.root, "fullapp", "sd");
	CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 2);
	for (const ManifestDir& d : ml.manifest.dirs) {
		if (d.path == "apps/foreign") CHECK(!d.created && !d.adopted && d.files.size() == 2);
		else CHECK(d.path == "apps/fullapp" && d.created);
	}
	CHECK(!rig.anyStaging() && !rig.journal());
}

// Both questions at once (an undeclared folder and a foreign app folder): ONE request, one answer.
static void testBothQuestions() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", "n"), zdir("apps/foreign/"),
	                                                zfile("apps/foreign/boot.dol", "n"), zdir("extra/"), zfile("extra/y.txt", "y")});
	CHECK(makeDirs(rig.root + "/apps/foreign"));
	CHECK(spit(rig.root + "/apps/foreign/boot.dol", "theirs"));
	rig.answer = true;
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(rig.asks == 1 && rig.asked.replaceDirs.size() == 1 && rig.asked.undeclared.size() == 1 && o.state == JobState::Done);
	CHECK(fileText(rig.root + "/apps/foreign/boot.dol") == "n" && fileText(rig.root + "/extra/y.txt") == "y" && fileText(rig.root + "/apps/fullapp/boot.dol") == "n");
}

// The paused job and everything around it: the job is the running head (a Cleanup job waits, the claim and journal hold), a cancel (the
// user's, or the shutdown's) ends the wait cleanly, an unanswered question never blocks the main thread, and a dropped dialog does not answer.
static void testPausedJob() {
	LoopbackServer srv;
	Temp scratch;
	const std::string zb = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", "n"), zdir("extra/"), zfile("extra/y.txt", "y")});
	for (int how = 0; how < 3; how++) { // 0: Jobs::cancel, 1: shutdown, 2: left waiting while Cleanup and a second job queue behind it
		Rig rig(true, true, 20, true);
		const JobId id = rig.jobs.add(JobKind::Install, fullSpec(rig, srv, zb));
		CHECK(id != 0);
		CHECK(pump(rig.jobs, [&] {
			for (const JobView& v : rig.jobs.snapshot().line)
				if (v.id == id && v.confirmPending) return true;
			return false;
		}));
		CHECK(rig.anyStaging() && rig.journal() && !there(rig.root + "/extra") && !there(rig.root + "/apps/fullapp"));
		// The main thread keeps running: update() is cheap and never waits on the worker, and the state stays put until somebody answers.
		const uint32_t t0 = now();
		for (int i = 0; i < 40; i++) {
			rig.jobs.update();
			SDL_Delay(5);
		}
		CHECK(now() - t0 < 2000);
		const JobEntry* e = rig.jobs.queue().find(id);
		CHECK(e && e->running && e->state == JobState::AwaitingConfirmation && !e->cell->inCommit() && rig.jobs.busy());
		CHECK(rig.jobs.snapshot().line[0].state == JobState::AwaitingConfirmation && rig.jobs.snapshot().line[0].position == 0);
		// While it waits a Cleanup job (and a second install) queue behind it and never touch its staging.
		const JobId cl = rig.jobs.queueCleanup(rig.root, "sd");
		CHECK(cl != 0);
		for (int i = 0; i < 20; i++) {
			rig.jobs.update();
			SDL_Delay(10);
		}
		CHECK(rig.anyStaging() && rig.journal());
		const JobEntry* ce = rig.jobs.queue().find(cl);
		CHECK(ce && ce->state == JobState::Queued);
		if (how == 0) {
			CHECK(rig.jobs.cancel(id)); // Cancelled at once; the worker ends the wait within one poll and scrubs
			CHECK(!rig.jobs.answerConfirmation(id, true)); // no question to answer any more
			CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }));
			CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/extra") && !there(rig.root + "/apps/fullapp"));
			for (const JobView& v : rig.jobs.snapshot().history) CHECK(v.id != id);
		} else if (how == 1) {
			const uint32_t s0 = now();
			rig.jobs.beginShutdown();
			rig.worker.cancelAll();
			rig.jobs.shutdown();
			CHECK(now() - s0 < 3000);
			CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/extra") && !there(rig.root + "/apps/fullapp"));
			CHECK(!there(rig.root + "/apps/OpenShop/installed/fullapp.json"));
		} else {
			// A dialog that was dropped (resetTo, Refresh) answers nothing: the snapshot still shows the open question, so App raises it again.
			for (int i = 0; i < 10; i++) {
				rig.jobs.update();
				bool open = false;
				for (const JobView& v : rig.jobs.snapshot().line) open = open || (v.id == id && v.confirmPending);
				CHECK(open);
				SDL_Delay(5);
			}
			CHECK(rig.jobs.answerConfirmation(id, true)); // answered yes later: the job carries on, Cleanup runs after it
			CHECK(pump(rig.jobs, [&] { return rig.jobs.queue().activeCount() == 0; }));
			CHECK(fileText(rig.root + "/extra/y.txt") == "y" && fileText(rig.root + "/apps/fullapp/boot.dol") == "n");
			CHECK(!rig.anyStaging() && !rig.journal());
		}
	}
}

// A FILE where an outside folder must go: the commit refuses at plan time (nothing changed). The job fails as an unsupported layout, its
// staging and start journal are scrubbed, and the next job works.
static void testPlanTimeRefusalScrubs() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	CHECK(spit(rig.root + "/config", "i am a file, not a folder"));
	Outcome o = rig.run(fullSpec(rig, srv, zb));
	CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::UnsupportedArchive));
	CHECK(!rig.anyStaging() && !rig.journal());
	CHECK(!there(rig.root + "/apps/fullapp") && !there(rig.root + "/apps/OpenShop/installed/fullapp.json"));
	CHECK(fileText(rig.root + "/config") == "i am a file, not a folder");
	CHECK(std::remove((rig.root + "/config").c_str()) == 0);
	CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done); // the journal did not block it
	CHECK(fileText(rig.root + "/config/fullapp/x.ini") == "k=v\n");
}

// Records that cannot be read: nothing is replaced on the strength of a folder's NAME alone while another app's record is unreadable,
// and an installed/ folder that is there but cannot be listed is not "no apps".
static void testRecordsUnreadable() {
	LoopbackServer srv;
	Temp scratch;
	const std::string zb = buildZipBytes(scratch, kApp);
	const std::string unreadable = installErrorText(InstallError::RecordsUnreadable, Device::Sd);
	{
		// (a) another app's record is corrupt and apps/fullapp exists, with no record of ours: the name rule must not fire.
		Rig rig(true, true, 20, true);
		CHECK(makeDirs(rig.root + "/apps/OpenShop/installed"));
		CHECK(makeDirs(rig.root + "/apps/fullapp"));
		CHECK(spit(rig.root + "/apps/fullapp/boot.dol", "another app's"));
		CHECK(spit(rig.root + "/apps/OpenShop/installed/other.json", "{ garbage"));
		// (Increment 10) The owner cannot be ruled out, so the folder is treated as foreign: the replace question, never a silent adoption.
		rig.answer = false;
		Outcome o = rig.run(fullSpec(rig, srv, zb));
		// It is named like the app, so it is the "can't tell" variant (unsureDirs), not a claim that it belongs to another app.
		CHECK(rig.asks == 1 && rig.asked.replaceDirs.empty() && rig.asked.unsureDirs.size() == 1 && rig.asked.unsureDirs[0] == "fullapp" && !o.found);
		CHECK(fileText(rig.root + "/apps/fullapp/boot.dol") == "another app's");
		CHECK(!rig.anyStaging() && !rig.journal() && !there(rig.root + "/config") && !there(rig.root + "/apps/OpenShop/installed/fullapp.json"));
		// (b) the same card, apps/fullapp absent: nobody's folder is at stake, a new install goes ahead.
		std::error_code ec;
		fs::remove_all(rig.root + "/apps/fullapp", ec);
		rig.answer.reset();
		rig.asks = 0;
		o = rig.run(fullSpec(rig, srv, zb));
		CHECK(rig.asks == 0 && o.state == JobState::Done && fileText(rig.root + "/apps/fullapp/boot.dol") == patternBody(150000));
		// (c) our own record now exists and lists the folder: updating it is fine although the other record is still corrupt.
		CHECK(spit(rig.root + "/apps/fullapp/save.dat", "save"));
		o = rig.run(fullSpec(rig, srv, zb));
		CHECK(o.state == JobState::Done && fileText(rig.root + "/apps/fullapp/save.dat") == "save");
	}
	{
		// (d) only OUR OWN record is corrupt: it is "no manifest", the name rule applies, the reinstall repairs it.
		Rig rig(true, true, 20, true);
		CHECK(makeDirs(rig.root + "/apps/OpenShop/installed"));
		CHECK(makeDirs(rig.root + "/apps/fullapp"));
		CHECK(spit(rig.root + "/apps/fullapp/save.dat", "save"));
		CHECK(spit(rig.root + "/apps/OpenShop/installed/fullapp.json", "{ garbage"));
		const Outcome o = rig.run(fullSpec(rig, srv, zb));
		CHECK(o.state == JobState::Done && fileText(rig.root + "/apps/fullapp/save.dat") == "save");
		CHECK(loadManifest(rig.root, "fullapp", "sd").status == LoadStatus::Ok);
	}
	{
		// (e) installed/ is there but cannot be listed.
		Rig rig(true, true, 20, true);
		g_failListInstalled = true;
		const Outcome o = rig.run(fullSpec(rig, srv, zb));
		g_failListInstalled = false;
		CHECK(o.state == JobState::Failed && o.error == unreadable);
		CHECK(!there(rig.root + "/apps/fullapp") && !rig.anyStaging() && !rig.journal());
		CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done); // listable again
	}
}

// Shutdown (App::shutdown's order: beginShutdown, then jobs.shutdown) while the job is extracting and in the hand-over window: it ends
// Cancelled, the commit never starts, nothing is left, and the installed version is untouched.
static void testShutdownDuringExtractAndHandOver() {
	LoopbackServer srv;
	Temp scratch;
	const std::string zb = buildZipBytes(scratch, kApp);
	for (int phase = 0; phase < 2; phase++) {
		Rig rig(true, true, 20, true);
		CHECK(rig.run(fullSpec(rig, srv, zb)).state == JobState::Done);
		const std::string app = rig.root + "/apps/fullapp";
		CHECK(spit(app + "/boot.dol", "launchable old version"));
		std::atomic<bool> inHook{false}, release{false};
		auto hold = [&](const std::string&) {
			inHook = true;
			const uint32_t t0 = now();
			while (!release && now() - t0 < 10000) SDL_Delay(2);
		};
		(phase == 0 ? rig.onBeforeExtract : rig.onBeforeCommit) = hold;
		const JobId id = rig.jobs.add(JobKind::Install, fullSpec(rig, srv, zb));
		CHECK(id != 0);
		CHECK(pump(rig.jobs, [&] { return inHook.load(); }));
		CHECK(rig.anyStaging() && rig.journal());
		const uint32_t t0 = now();
		rig.jobs.beginShutdown(); // cancels the job (the commit has not begun)
		release = true;
		rig.worker.cancelAll();
		rig.jobs.shutdown();
		CHECK(now() - t0 < 5000);
		CHECK(!rig.anyStaging() && !rig.journal());
		CHECK(fileText(app + "/boot.dol") == "launchable old version");
		CHECK(fileText(rig.root + "/apps/OpenShop/installed/fullapp.json").find("\"fullapp\"") != std::string::npos); // the record is the old one, intact
		for (const JobView& v : rig.jobs.snapshot().history) CHECK(v.id != id || v.state == JobState::Cancelled);
	}
}

// A commit step fails and so does its undo: the job ends Interrupted, the journal stays, and the NEXT job is refused with the restart text
// (Increment 9's "Try again" shows the same text).
static void testInterruptedLeavesJournal() {
	LoopbackServer srv;
	Temp scratch;
	Rig rig(true, true, 20, true);
	const std::string zb = buildZipBytes(scratch, kApp);
	g_outsideRenamesLeft = 1; // the app folder moves into place, then everything fails: the next step and the undo
	const Outcome o = rig.run(fullSpec(rig, srv, zb));
	g_outsideRenamesLeft = -1;
	CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::Interrupted, Device::Sd));
	CHECK(o.cardMaybeChanged); // the UI reads this, not the words, to leave out "Nothing was changed"
	CHECK(o.error == "The install was interrupted. OpenShop finishes or undoes it the next time it starts.");
	CHECK(rig.journal());                                   // left for recovery
	const std::string restart = journalBlocker(rig.root, "sd");
	CHECK(restart.find("Restart OpenShop") != std::string::npos);
	const Outcome o2 = rig.run(fullSpec(rig, srv, zb));     // a job queued meanwhile is refused with that text, and changes nothing
	CHECK(o2.state == JobState::Failed && o2.error == restart && o2.cardMaybeChanged);
	CHECK(rig.journal());
}

// ---- REPLACE (Increment 19): an install that needs another installed app's folder ----------------------------------------------------------------
// "oldmc" (Old MC) was installed by a real job: apps/wiimc and apps/oldmc-data, config/oldmc/x.ini, its record; the user saved into both folders. "third" is an
// unrelated app. The new app "newss" ships apps/wiimc (the old app's folder) and config/newss/n.ini.
struct ReplaceFixture {
	Rig rig;
	LoopbackServer srv;
	Temp scratch;
	std::string oldZip, newZip;
	ReplaceFixture() : rig(true, true, 20, true) {
		oldZip = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/wiimc/"), zfile("apps/wiimc/boot.dol", "old-mc"), zdir("apps/oldmc-data/"), zfile("apps/oldmc-data/d.bin", "dd"),
		                                 zdir("config/"), zdir("config/oldmc/"), zfile("config/oldmc/x.ini", "old=1\n")});
		newZip = buildZipBytes(scratch, {zdir("apps/"), zdir("apps/wiimc/"), zfile("apps/wiimc/boot.dol", patternBody(20000)), zfile("apps/wiimc/new.txt", "n"),
		                                 zdir("config/"), zdir("config/newss/"), zfile("config/newss/n.ini", "new=1\n")});
	}
	JobSpec specOf(const std::string& slug, const std::string& zip) {
		JobSpec s = fullSpec(rig, srv, zip);
		s.slug = slug;
		s.name = slug == "oldmc" ? "Old MC" : "New SS";
		return s;
	}
	void installOld() {
		CHECK(rig.run(specOf("oldmc", oldZip)).state == JobState::Done);
		CHECK(spit(rig.root + "/apps/wiimc/saves.sav", "wiimc save"));
		CHECK(makeDirs(rig.root + "/apps/oldmc-data/saves"));
		CHECK(spit(rig.root + "/apps/oldmc-data/saves/a.sav", "data save"));
		// an unrelated app with its own record
		Manifest t;
		t.slug = "third";
		t.device = "sd";
		t.version = "3";
		t.dirs.push_back({});
		t.dirs[0].path = "apps/Third";
		t.dirs[0].created = true;
		t.dirs[0].files.push_back({"apps/Third/boot.dol", true});
		CHECK(makeDirs(rig.root + "/apps/Third"));
		CHECK(spit(rig.root + "/apps/Third/boot.dol", "third"));
		CHECK(saveManifest(rig.root, t));
	}
	JobSpec replaceSpec() {
		JobSpec s = specOf("newss", newZip);
		s.replaces = {{"oldmc", "Old MC"}};
		return s;
	}
	// Everything on the device that a replace may touch, as text (the old app, the third, the new one, the records). Staging and the journal are checked apart.
	std::string state() const {
		std::string out;
		for (const char* p : {"/apps/wiimc/boot.dol", "/apps/wiimc/saves.sav", "/apps/wiimc/new.txt", "/apps/oldmc-data/d.bin", "/apps/oldmc-data/saves/a.sav", "/config/oldmc/x.ini",
		                      "/config/newss/n.ini", "/apps/Third/boot.dol", "/apps/OpenShop/installed/oldmc.json", "/apps/OpenShop/installed/third.json",
		                      "/apps/OpenShop/installed/newss.json"})
			out += std::string(p) + "=" + (there(rig.root + p) ? std::to_string(fileText(rig.root + p).size()) : std::string("-")) + ";";
		for (const char* d : {"/config/oldmc", "/config/newss", "/apps/oldmc-data", "/apps/wiimc"}) out += std::string(d) + (there(rig.root + d) ? "/" : "-") + ";";
		return out;
	}
	bool isOld() const {
		return fileText(rig.root + "/apps/wiimc/boot.dol") == "old-mc" && fileText(rig.root + "/apps/wiimc/saves.sav") == "wiimc save" && !there(rig.root + "/apps/wiimc/new.txt") &&
		       fileText(rig.root + "/apps/oldmc-data/d.bin") == "dd" && fileText(rig.root + "/apps/oldmc-data/saves/a.sav") == "data save" &&
		       fileText(rig.root + "/config/oldmc/x.ini") == "old=1\n" && !there(rig.root + "/config/newss") && !there(rig.root + "/apps/OpenShop/installed/newss.json") &&
		       loadManifest(rig.root, "oldmc", "sd").status == LoadStatus::Ok && thirdOk();
	}
	// (An EMPTY config/oldmc may remain after a roll-forward by recovery: removing the empty folders an old record created outside apps/ is a best-effort step of
	// the job after its commit, not part of the journal. Nothing but an empty folder is left; the job's own success removes it, see testReplaceOtherApp.)
	bool isNew() const {
		const ManifestLoad ml = loadManifest(rig.root, "newss", "sd");
		return fileText(rig.root + "/apps/wiimc/boot.dol") == patternBody(20000) && fileText(rig.root + "/apps/wiimc/new.txt") == "n" && !there(rig.root + "/apps/wiimc/saves.sav") &&
		       !there(rig.root + "/apps/oldmc-data") && !there(rig.root + "/config/oldmc/x.ini") && fileText(rig.root + "/config/newss/n.ini") == "new=1\n" &&
		       !there(rig.root + "/apps/OpenShop/installed/oldmc.json") && !there(rig.root + "/apps/OpenShop/installed/oldmc.json.bak") && ml.status == LoadStatus::Ok && thirdOk();
	}
	bool thirdOk() const { return fileText(rig.root + "/apps/Third/boot.dol") == "third" && loadManifest(rig.root, "third", "sd").status == LoadStatus::Ok; }
};

static void testReplaceOtherApp() {
	// (1) the old app is not among the ones agreed to before queueing: the job asks
	{
		ReplaceFixture f;
		f.installOld();
		const std::string before = f.state();
		CHECK(f.isOld());
		// nobody was asked before queueing (the catalog hint missed the folder, the index was not ready, ...): the JOB asks, after the download and its checks and
		// before anything is extracted or removed. Declined, nothing changes.
		f.rig.answer = false;
		f.rig.whilePaused = [&](const JobView& v) {
			CHECK(v.confirm.replaceApps.size() == 1 && v.confirm.undeclared.empty() && v.confirm.replaceDirs.empty() && v.confirm.unsureDirs.empty());
			CHECK(f.state() == before && f.isOld()); // nothing has been touched while the question is open
			CHECK(f.rig.anyStaging() && f.rig.journal() && !there(f.rig.root + "/apps/OpenShop/staging/" + std::to_string(v.id) + "/root")); // downloaded, not extracted
		};
		Outcome o = f.rig.run(f.specOf("newss", f.newZip));
		f.rig.whilePaused = nullptr;
		CHECK(f.rig.asks == 1 && !o.found);
		CHECK(f.rig.asked.replaceApps.size() == 1 && f.rig.asked.replaceApps[0].slug == "oldmc" && f.rig.asked.replaceApps[0].shared == std::vector<std::string>{"wiimc"} &&
		      f.rig.asked.replaceCount == 1 && f.rig.asked.replacePos == 0);
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		// the question's text (what App shows): the download is already checked, so it says so and does not promise it
		const ConfirmText ct = folderConfirmText(f.rig.asked, "New SS", Device::Sd, "sd");
		CHECK(ct.title == "Replace oldmc?" && ct.confirmLabel == "Replace");
		CHECK(ct.message.find("New SS has been downloaded and checked") != std::string::npos && ct.message.find("removed completely, including any saves or settings") != std::string::npos &&
		      ct.message.find("sd:/apps/wiimc") != std::string::npos && ct.message.find("oldmc-data") == std::string::npos && // the shared folder only
		      ct.footnote == "Installs to: SD card" &&
		      ct.message.find("If you cancel, nothing is removed.") != std::string::npos);
		CHECK(ct.message.find("After New SS") == std::string::npos && ct.message.find("If the download fails") == std::string::npos);
		// the user agreed to replace ANOTHER app than the owner: the question names the owner (and only it)
		JobSpec s = f.specOf("newss", f.newZip);
		s.replaces = {{"third", "Third"}};
		f.rig.asks = 0;
		o = f.rig.run(s);
		CHECK(f.rig.asks == 1 && !o.found && f.rig.asked.replaceApps.size() == 1 && f.rig.asked.replaceApps[0].slug == "oldmc");
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		f.rig.answer.reset(); // from here on a question fails the test: the user agreed to the owner
		f.rig.asks = 0;
		// a download that is bad is refused first, whatever was agreed to: the old app is untouched (bad MD5, then a stale listing that answers nothing)
		JobSpec bad = f.replaceSpec();
		bad.md5[0] = bad.md5[0] == '0' ? '1' : '0';
		bad.noRefresh = true;
		o = f.rig.run(bad);
		CHECK(o.state == JobState::Failed && o.error == kDamaged && o.replaced.empty());
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		// a body that is too short for the catalog's size
		JobSpec shortSpec = f.replaceSpec();
		shortSpec.archiveSize += 10;
		shortSpec.noRefresh = true;
		o = f.rig.run(shortSpec);
		CHECK(o.state == JobState::Failed && f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		// the download is not an archive at all (it matches its checksum): validation fails before anything is removed
		JobSpec junk = f.specOf("newss", patternBody(5000));
		junk.replaces = {{"oldmc", "Old MC"}};
		o = f.rig.run(junk);
		CHECK(o.state == JobState::Failed && f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		// and finally the real thing works on the very same card
		o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Done && o.error.empty() && o.dir == "wiimc");
		CHECK(o.replaced.size() == 1 && o.replaced[0].slug == "oldmc" && o.replaced[0].name == "Old MC");
		CHECK(f.isNew() && !f.isOld());
		CHECK(!f.rig.anyStaging() && !f.rig.journal() && !there(f.rig.root + "/apps/OpenShop/installed/.journal"));
		// the new record owns the folder (created by OpenShop: a later Delete removes it whole), lists what it wrote, and the old app's save is gone for good
		const ManifestLoad ml = loadManifest(f.rig.root, "newss", "sd");
		CHECK(ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].path == "apps/wiimc" && ml.manifest.dirs[0].created && ml.manifest.dirs[0].files.size() == 2);
		CHECK(ml.manifest.files.size() == 1 && ml.manifest.files[0].path == "config/newss/n.ini" && !ml.manifest.files[0].preexisting);
		CHECK(!there(f.rig.root + "/apps/wiimc/saves.sav") && !there(f.rig.root + "/apps/OpenShop/installed/oldmc.json"));
		CHECK(!there(f.rig.root + "/config/oldmc")); // the folder its record created is gone too (it was empty)
	}
	// (1b) Replace at job time (nobody asked before): the job replaces; the question lists what the card says
	{
		ReplaceFixture f;
		f.installOld();
		f.rig.answer = true;
		JobSpec s = f.specOf("newss", f.newZip);
		s.names = {{"third", "Third"}, {"oldmc", "Old MC"}}; // what the queue-time index knew: the question and the result use the name, not the slug
		const Outcome o = f.rig.run(s);
		CHECK(f.rig.asked.replaceApps.size() == 1 && f.rig.asked.replaceApps[0].name == "Old MC" && folderConfirmText(f.rig.asked, "New SS", Device::Sd, "sd").title == "Replace Old MC?");
		CHECK(f.rig.asks == 1 && o.state == JobState::Done && o.error.empty() && o.dir == "wiimc" && o.replaced.size() == 1 && o.replaced[0].slug == "oldmc" && o.replaced[0].name == "Old MC");
		CHECK(f.isNew() && !f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		CHECK(!there(f.rig.root + "/apps/wiimc/saves.sav") && !there(f.rig.root + "/apps/oldmc-data") && !there(f.rig.root + "/config/oldmc"));
	}
	// (1c) the card changes while the question is open: a claim appears that was not asked about -> FolderOwned and nothing changes; the old app going away -> a plain install
	{
		ReplaceFixture f;
		f.installOld();
		f.rig.answer = true;
		f.rig.whilePaused = [&](const JobView&) {
			Manifest t = loadManifest(f.rig.root, "third", "sd").manifest;
			t.dirs.push_back({"apps/WIIMC", true, false, {{"apps/WIIMC/plugin.dol"}}, {}, true});
			validateManifest(t);
			CHECK(saveManifest(f.rig.root, t));
		};
		const Outcome o = f.rig.run(f.specOf("newss", f.newZip));
		CHECK(f.rig.asks == 1 && o.state == JobState::Failed && o.error == installErrorText(InstallError::FolderOwned) && !f.rig.anyStaging() && !f.rig.journal());
		CHECK(f.isOld() && there(f.rig.root + "/apps/OpenShop/installed/oldmc.json"));
	}
	{
		ReplaceFixture f;
		f.installOld();
		f.rig.answer = true;
		f.rig.whilePaused = [&](const JobView&) {
			CHECK(removeManifest(f.rig.root, "oldmc"));
			std::error_code ec;
			fs::remove_all(f.rig.root + "/apps/wiimc", ec);
			fs::remove_all(f.rig.root + "/apps/oldmc-data", ec);
		};
		const Outcome o = f.rig.run(f.specOf("newss", f.newZip));
		CHECK(o.state == JobState::Done && o.replaced.empty() && fileText(f.rig.root + "/apps/wiimc/new.txt") == "n" && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (1d) an Update job (what Update all queues) asks as well: it never replaces silently and never fails with no way out
	{
		ReplaceFixture f;
		f.installOld();
		CHECK(f.rig.run(f.specOf("newss", buildZipBytes(f.scratch, {zdir("apps/"), zdir("apps/newss/"), zfile("apps/newss/boot.dol", "v1")}))).state == JobState::Done);
		const std::string before = f.state();
		int asked = 0;
		bool answered = false;
		const JobId id = f.rig.jobs.add(JobKind::Update, f.specOf("newss", f.newZip));
		CHECK(id != 0);
		CHECK(pump(f.rig.jobs, [&] {
			for (const JobView& v : f.rig.jobs.snapshot().line)
				if (v.id == id && v.confirmPending && !answered) {
					CHECK(v.kind == JobKind::Update && v.confirm.replaceApps.size() == 1 && v.confirm.replaceApps[0].slug == "oldmc");
					CHECK(f.rig.jobs.answerConfirmation(v.id, false));
					answered = true;
					asked++;
				}
			return f.rig.jobs.queue().activeCount() == 0;
		}));
		CHECK(asked == 1);
		CHECK(f.state() == before);
		CHECK(!f.rig.anyStaging() && !f.rig.journal());
		CHECK(fileText(f.rig.root + "/apps/wiimc/saves.sav") == "wiimc save" && loadManifest(f.rig.root, "oldmc", "sd").status == LoadStatus::Ok && f.thirdOk());
	}
	// (2) cancel during the download: nothing is touched
	{
		ReplaceFixture f;
		f.installOld();
		const std::string before = f.state();
		f.srv.addStallRoute("/stall.zip", 100000);
		JobSpec s = f.specOf("newss", f.newZip);
		s.url = f.srv.url("/stall.zip");
		s.md5 = md5OfBody(patternBody(100000));
		s.archiveSize = 100000;
		s.replaces = {{"oldmc", "Old MC"}};
		const JobId id = f.rig.jobs.add(JobKind::Install, s);
		CHECK(id != 0);
		CHECK(pump(f.rig.jobs, [&] { return !f.rig.jobs.snapshot().line.empty() && f.rig.jobs.snapshot().line[0].state == JobState::Downloading; }));
		CHECK(f.state() == before && f.isOld());
		CHECK(f.rig.jobs.cancel(id));
		CHECK(pump(f.rig.jobs, [&] { return f.rig.jobs.queue().activeCount() == 0; }));
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		for (const JobView& v : f.rig.jobs.snapshot().history) CHECK(v.id != id);
	}
	// (3) cancelled during the extraction, at the hand-over: nothing is touched
	{
		ReplaceFixture f;
		f.installOld();
		const std::string before = f.state();
		std::atomic<bool> inHook{false}, release{false};
		f.rig.onBeforeCommit = [&](const std::string&) {
			inHook = true;
			while (!release) SDL_Delay(2);
		};
		const JobId id = f.rig.jobs.add(JobKind::Install, f.replaceSpec());
		CHECK(pump(f.rig.jobs, [&] { return inHook.load(); }));
		CHECK(f.state() == before && f.isOld()); // the new app is in staging; the old one is still whole
		CHECK(f.rig.jobs.cancel(id));
		release = true;
		CHECK(pump(f.rig.jobs, [&] { return f.rig.jobs.queue().activeCount() == 0; }));
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		f.rig.onBeforeCommit = nullptr;
	}
	// (4) a THIRD app's record claims another folder of the old app: the old app cannot be removed completely, nothing changes
	for (int what = 0; what < 4; what++) {
		ReplaceFixture f;
		f.installOld();
		Manifest t = loadManifest(f.rig.root, "third", "sd").manifest;
		if (what == 0) t.dirs.push_back({"apps/oldmc-data", true, false, {{"apps/oldmc-data/d.bin"}}, {}, true}); // claims the folder
		if (what == 1) t.files.push_back({"config/oldmc/x.ini", false});                                          // claims the old app's file outside apps/
		if (what == 2) t.dirs[0].files.push_back({"apps/oldmc-data/saves/a.sav", true});                          // lists a file INSIDE the old app's folder
		if (what == 3) t.dirs.push_back({"apps/OLDMC-DATA", true, false, {{"apps/OLDMC-DATA/x.bin"}}, {}, true}); // claims the NON-shipped folder under another spelling
		validateManifest(t);
		CHECK(saveManifest(f.rig.root, t));
		const std::string before = f.state();
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::ReplaceShared, Device::Sd, 0, 0, "Old MC") && o.replaced.empty());
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (4b) a THIRD app's record claims the SHARED folder too: the question names both apps (the whole set, the agreed owner too); confirmed, both are removed completely
	{
		ReplaceFixture f;
		f.installOld();
		Manifest t = loadManifest(f.rig.root, "third", "sd").manifest;
		t.dirs.push_back({"apps/WIIMC", true, false, {{"apps/WIIMC/plugin.dol"}}, {}, true});
		validateManifest(t);
		CHECK(saveManifest(f.rig.root, t));
		CHECK(spit(f.rig.root + "/apps/wiimc/plugin.dol", "plug")); // the card is case-insensitive: this IS apps/WIIMC/plugin.dol
		f.rig.answer = false;
		Outcome o = f.rig.run(f.replaceSpec());
		CHECK(f.rig.asks == 1 && !o.found && f.rig.asked.replaceApps.size() == 1 && f.rig.asked.replaceCount == 2);
		CHECK(f.isOld() && !f.rig.anyStaging() && !f.rig.journal()); // declined at the first question: nothing changed, the second is never asked
		f.rig.answer = true;
		o = f.rig.run(f.replaceSpec());
		CHECK(f.rig.asks == 3 && o.state == JobState::Done && o.replaced.size() == 2); // one question per app
		CHECK(!there(f.rig.root + "/apps/Third") && !there(f.rig.root + "/apps/OpenShop/installed/third.json") && !there(f.rig.root + "/apps/OpenShop/installed/oldmc.json") &&
		      fileText(f.rig.root + "/apps/wiimc/new.txt") == "n" && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (5) an unreadable record anywhere: nothing is replaced (the owner of the folder cannot be ruled out, nor what else the old app shares)
	{
		ReplaceFixture f;
		f.installOld();
		CHECK(spit(f.rig.root + "/apps/OpenShop/installed/junk.json", "{ nope"));
		const std::string before = f.state();
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::RecordsUnreadable, Device::Sd) && o.replaced.empty());
		CHECK(f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		CHECK(fileText(f.rig.root + "/apps/OpenShop/installed/junk.json") == "{ nope");
	}
	// (5b) the old app's own record cannot be listed any more / was removed between the question and the job: nothing changes
	{
		ReplaceFixture f;
		f.installOld();
		f.rig.answer = false;
		CHECK(!f.rig.run(f.specOf("newss", f.newZip)).found); // (no agreement: the job asks, declined)
		f.rig.answer.reset();
		JobSpec s = f.replaceSpec();
		g_failListInstalled = true;
		const Outcome o = f.rig.run(s);
		g_failListInstalled = false;
		CHECK(o.state == JobState::Failed && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (6) a folder of the old app that is not one OpenShop created (a hand-made record): it cannot be removed as a whole
	{
		ReplaceFixture f;
		f.installOld();
		Manifest m = loadManifest(f.rig.root, "oldmc", "sd").manifest;
		m.dirs[0].created = false; // apps/wiimc "was there before the install"
		validateManifest(m);
		CHECK(saveManifest(f.rig.root, m));
		const std::string before = f.state();
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::ReplaceBlocked, Device::Sd, 0, 0, "Old MC") && f.state() == before && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (7) the folder is a symlink where the old app's folder should be: refused, and the link's target is never touched
	{
		ReplaceFixture f;
		f.installOld();
		const std::string target = f.scratch.path + "/linktarget";
		CHECK(makeDirs(target));
		CHECK(spit(target + "/keep.txt", "keep"));
		std::error_code ec;
		fs::remove_all(f.rig.root + "/apps/oldmc-data", ec);
		fs::create_directory_symlink(target, f.rig.root + "/apps/oldmc-data", ec);
		CHECK(!ec);
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::ReplaceBlocked, Device::Sd, 0, 0, "Old MC"));
		CHECK(fileText(target + "/keep.txt") == "keep" && fileText(f.rig.root + "/apps/wiimc/boot.dol") == "old-mc" && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (8) Update of an app that is installed, whose new version needs the other app's folder: the same replace, and its own old files in other folders stay
	{
		ReplaceFixture f;
		f.installOld();
		CHECK(f.rig.run(f.specOf("newss", buildZipBytes(f.scratch, {zdir("apps/"), zdir("apps/newss/"), zfile("apps/newss/boot.dol", "v1"), zfile("apps/newss/keep.txt", "k")}))).state == JobState::Done);
		CHECK(spit(f.rig.root + "/apps/newss/user.sav", "user"));
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Done && o.replaced.size() == 1);
		CHECK(f.isNew());
		CHECK(fileText(f.rig.root + "/apps/newss/user.sav") == "user" && fileText(f.rig.root + "/apps/newss/boot.dol") == "v1"); // its own update path is unchanged
		const ManifestLoad ml = loadManifest(f.rig.root, "newss", "sd");
		CHECK(ml.manifest.dirs.size() == 2); // apps/newss (updated) and apps/wiimc (replaced)
	}
}

// A rename that fails at every step through the removal and the commit (the rollback's renames fail as well, so recovery has to settle it): the card is
// always the old state or the new state, never a mix; a record never claims a folder that is gone; recovery is idempotent.
// variant 0: the plain run (recovery rolls FORWARD: the staged manifest is intact). 1: the old record is only a ".json.bak" (the parkRecord branch for it).
// 2: the staged manifest is made unusable before recovery, so recovery rolls BACK and the old app must come back whole.
static void testReplaceAbortEveryStep(int variant) {
	int done = 0, old = 0, recoveredNew = 0, recoveredOld = 0;
	for (int n = 0; n <= 40; n++) {
		ReplaceFixture f;
		f.installOld();
		if (variant == 1) CHECK(std::rename((f.rig.root + "/apps/OpenShop/installed/oldmc.json").c_str(), (f.rig.root + "/apps/OpenShop/installed/oldmc.json.bak").c_str()) == 0);
		g_outsideRenamesLeft = n;
		const Outcome o = f.rig.run(f.replaceSpec());
		g_outsideRenamesLeft = -1;
		if (o.state == JobState::Done) {
			CHECK(f.isNew() && !f.rig.journal() && o.replaced.size() == 1);
			done++;
			continue;
		}
		CHECK(o.state == JobState::Failed);
		if (!f.rig.journal()) { // refused or rolled back in process
			CHECK(f.isOld() && !f.rig.anyStaging());
			old++;
			continue;
		}
		// the rollback could not finish either: the journal waits for recovery (the next start)
		CHECK(o.cardMaybeChanged);
		if (variant == 2) { // the staged manifest is damaged: nothing says the new app is complete, so recovery must put the old app back
			int hit = 0;
			for (const auto& e : fs::directory_iterator(f.rig.root + "/apps/OpenShop/staging")) {
				if (!there(e.path().string() + "/manifest.json")) continue;
				CHECK(spit(e.path().string() + "/manifest.json", "{ damaged"));
				hit++;
			}
			(void)hit;
		}
		const std::vector<RecoveryRoot> roots = {{"sd", f.rig.root}};
		recover(roots);
		recover(roots); // idempotent
		CHECK(!f.rig.journal());
		const bool isOld = f.isOld(), isNew = f.isNew();
		CHECK(isOld != isNew);
		if (isNew) recoveredNew++;
		else recoveredOld++;
		if (variant == 2) CHECK(isOld && !isNew); // rolled back: the old app is whole again (record, both folders, the saves, its file outside apps/)
		CleanGuard g;
		g.device = "sd";
		CHECK(cleanStaging(f.rig.root, {f.rig.root}, g));
		CHECK(!f.rig.anyStaging());
		// whatever recovery decided, no record claims a folder that is gone and no folder of the old app is half there
		if (isNew) CHECK(!there(f.rig.root + "/apps/OpenShop/installed/oldmc.json"));
		else CHECK(loadManifest(f.rig.root, "oldmc", "sd").status == LoadStatus::Ok && there(f.rig.root + "/apps/oldmc-data"));
	}
	std::printf("  replace (variant %d), a rename fails at step n (0..40): %d done, %d put back in process, %d recovered to the new app, %d recovered to the old\n", variant, done, old,
	            recoveredNew, recoveredOld);
	CHECK(done > 0 && old + recoveredNew + recoveredOld >= 4);
	if (variant == 2) CHECK(recoveredOld > 0 && recoveredNew == 0);
	else CHECK(recoveredNew > 0);
}

// Adam's edge case, pinning today's behaviour (2026-12-18): after a replace, the record of the NEW app (it lists the shared folder) becomes unreadable. The old app may then
// look installed again (its folder is no longer covered by a readable record), but the job never overwrites that folder without a question.
static void testAfterReplaceRecordUnreadable() {
	ReplaceFixture f;
	f.installOld();
	f.rig.answer = true;
	CHECK(f.rig.run(f.replaceSpec()).state == JobState::Done && f.isNew());
	CHECK(spit(f.rig.root + "/apps/OpenShop/installed/newss.json", "{ nope")); // the replacing app's record is damaged
	CHECK(spit(f.rig.root + "/apps/OpenShop/installed/newss.json.bak", "{ nope"));
	f.rig.answer = false;
	f.rig.asks = 0;
	const std::string before = f.state();
	// downloading the OLD app again is never silent over that folder: the job asks "Replace the existing wiimc folder?"; declined, nothing changes
	const Outcome o = f.rig.run(f.specOf("oldmc", f.oldZip));
	CHECK(!(o.found && o.state == JobState::Done));
	CHECK(f.state() == before && fileText(f.rig.root + "/apps/wiimc/new.txt") == "n" && !f.rig.anyStaging() && !f.rig.journal());
	CHECK(f.rig.asks == 1 && f.rig.asked.replaceDirs == std::vector<std::string>{"wiimc"} && f.rig.asked.unsureDirs.empty() && f.rig.asked.replaceApps.empty()); // asked, not overwritten
}

// Increment 19 review: a shipped folder the user already deleted by hand, a replaced record that is only a ".bak" or has a ".tmp" next to it, two owners in one job.
static void testReplaceEdgeCases() {
	// (a) the old app's shipped folder is gone while its record is left: the replace just parks the record (it used to be refused with a false message)
	for (int asked = 0; asked < 2; asked++) {
		ReplaceFixture f;
		f.installOld();
		std::error_code ec;
		fs::remove_all(f.rig.root + "/apps/wiimc", ec);
		CHECK(!there(f.rig.root + "/apps/wiimc") && there(f.rig.root + "/apps/OpenShop/installed/oldmc.json"));
		JobSpec s = asked ? f.specOf("newss", f.newZip) : f.replaceSpec();
		if (asked) f.rig.answer = true;
		const Outcome o = f.rig.run(s);
		CHECK(f.rig.asks == asked);
		CHECK(o.state == JobState::Done && o.error.empty() && o.replaced.size() == 1 && o.replaced[0].slug == "oldmc");
		CHECK(f.isNew() && !f.rig.anyStaging() && !f.rig.journal());
	}
	// (b) the old record is only "oldmc.json.bak" (a cut during its save), or has a "oldmc.json.tmp" next to it: either way it is parked and nothing of it is left
	for (int what = 0; what < 2; what++) {
		ReplaceFixture f;
		f.installOld();
		const std::string rec = f.rig.root + "/apps/OpenShop/installed/oldmc.json";
		if (what == 0) CHECK(std::rename(rec.c_str(), (rec + ".bak").c_str()) == 0);
		else CHECK(spit(rec + ".tmp", "{ half a save"));
		CHECK(there(rec + (what == 0 ? ".bak" : ".tmp")));
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Done && o.replaced.size() == 1 && f.isNew() && !f.rig.anyStaging() && !f.rig.journal());
		CHECK(!there(rec) && !there(rec + ".bak") && !there(rec + ".tmp"));
	}
	// (c) two owners replaced in one job: both apps go, with every folder; the journal holds two parkOldDir ops and two parkRecord ops
	{
		auto twoOk = [](ReplaceFixture& f, bool wantNew) {
			const std::string r = f.rig.root;
			if (wantNew)
				return fileText(r + "/apps/wiimc/new.txt") == "n" && fileText(r + "/apps/second/boot.dol") == "newsecond" && !there(r + "/apps/secondextra") && !there(r + "/apps/oldmc-data") &&
				       !there(r + "/apps/OpenShop/installed/oldmc.json") && !there(r + "/apps/OpenShop/installed/oldb.json") && !there(r + "/apps/wiimc/saves.sav") &&
				       loadManifest(r, "newss", "sd").status == LoadStatus::Ok && f.thirdOk();
			return fileText(r + "/apps/wiimc/boot.dol") == "old-mc" && fileText(r + "/apps/wiimc/saves.sav") == "wiimc save" && fileText(r + "/apps/second/boot.dol") == "sec" &&
			       fileText(r + "/apps/secondextra/x.bin") == "xx" && fileText(r + "/apps/oldmc-data/d.bin") == "dd" && loadManifest(r, "oldmc", "sd").status == LoadStatus::Ok &&
			       loadManifest(r, "oldb", "sd").status == LoadStatus::Ok && !there(r + "/apps/OpenShop/installed/newss.json") && f.thirdOk();
		};
		auto fixture = [&](ReplaceFixture& f) {
			f.installOld();
			CHECK(f.rig.run(f.specOf("oldb", buildZipBytes(f.scratch, {zdir("apps/"), zdir("apps/second/"), zfile("apps/second/boot.dol", "sec"), zdir("apps/secondextra/"),
			                                                            zfile("apps/secondextra/x.bin", "xx")}))).state == JobState::Done);
		};
		const std::vector<ZipEntrySpec> two = {zdir("apps/"), zdir("apps/wiimc/"), zfile("apps/wiimc/boot.dol", patternBody(20000)), zfile("apps/wiimc/new.txt", "n"), zdir("apps/second/"),
		                                       zfile("apps/second/boot.dol", "newsecond"), zdir("config/"), zdir("config/newss/"), zfile("config/newss/n.ini", "new=1\n")};
		{
			ReplaceFixture f;
			fixture(f);
			CHECK(twoOk(f, false));
			JobSpec s = f.specOf("newss", buildZipBytes(f.scratch, two));
			s.replaces = {{"oldmc", "Old MC"}, {"oldb", "Old B"}};
			const Outcome o = f.rig.run(s);
			CHECK(o.state == JobState::Done && o.replaced.size() == 2 && twoOk(f, true) && !f.rig.anyStaging() && !f.rig.journal());
		}
		// the same with nobody asked before: ONE question PER app, in order (the owners are sorted by name), each with its own shared folder only
		{
			ReplaceFixture f;
			fixture(f);
			f.rig.answer = true;
			const Outcome o = f.rig.run(f.specOf("newss", buildZipBytes(f.scratch, two)));
			CHECK(f.rig.asks == 2 && f.rig.allAsked.size() == 2 && o.state == JobState::Done && o.replaced.size() == 2 && twoOk(f, true));
			CHECK(f.rig.allAsked[0].replaceApps.size() == 1 && f.rig.allAsked[1].replaceApps.size() == 1);
			CHECK(f.rig.allAsked[0].replaceApps[0].slug == "oldb" || f.rig.allAsked[0].replaceApps[0].slug == "oldmc");
			CHECK(f.rig.allAsked[0].replaceApps[0].slug != f.rig.allAsked[1].replaceApps[0].slug);
			CHECK(f.rig.allAsked[0].replacePos == 0 && f.rig.allAsked[0].replaceCount == 2 && f.rig.allAsked[1].replacePos == 1 && f.rig.allAsked[1].replaceCount == 2);
			for (const ConfirmRequest& q : f.rig.allAsked) {
				const ConfirmText ct = folderConfirmText(q, "New SS", Device::Sd, "sd");
				const std::string& slug = q.replaceApps[0].slug;
				CHECK(ct.title == "Replace " + slug + "?" && ct.footnote == "Installs to: SD card (" + std::to_string(q.replacePos + 1) + " of 2)");
				CHECK(ct.message.find(slug == "oldmc" ? "(sd:/apps/wiimc)" : "(sd:/apps/second)") != std::string::npos);
				CHECK(ct.message.find("oldmc-data") == std::string::npos && ct.message.find("secondextra") == std::string::npos); // shared folders only
				CHECK(ct.message.find("...") == std::string::npos && ct.message.find("Replace 2 apps") == std::string::npos && replaceTextFits(ct));
			}
		}
		// No on the SECOND question: nothing is removed, no third question
		{
			ReplaceFixture f;
			fixture(f);
			f.rig.answerSeq = {true, false};
			const Outcome o = f.rig.run(f.specOf("newss", buildZipBytes(f.scratch, two)));
			CHECK(f.rig.asks == 2 && !o.found && twoOk(f, false) && !f.rig.anyStaging() && !f.rig.journal());
		}
		// No on the first: the second is never asked
		{
			ReplaceFixture f;
			fixture(f);
			f.rig.answerSeq = {false, true};
			const Outcome o = f.rig.run(f.specOf("newss", buildZipBytes(f.scratch, two)));
			CHECK(f.rig.asks == 1 && !o.found && twoOk(f, false) && !f.rig.anyStaging() && !f.rig.journal());
		}
		// A question that would not fit the dialog in full is not asked at all: the job ends with nothing changed and a plain message
		{
			ReplaceFixture f;
			fixture(f);
			f.rig.answer = true;
			JobSpec s = f.specOf("newss", buildZipBytes(f.scratch, two));
			s.name = std::string(400, 'N');
			const Outcome o = f.rig.run(s);
			CHECK(f.rig.asks == 0 && o.state == JobState::Failed && o.error == installErrorText(InstallError::ReplaceTooLong) && o.replaced.empty());
			CHECK(o.error.find("Nothing was changed.") != std::string::npos && twoOk(f, false) && !f.rig.anyStaging() && !f.rig.journal());
		}
		// THREE owners: three questions in order; yes to all removes all three, a No on the third removes nothing
		{
			ReplaceFixture f;
			fixture(f);
			CHECK(f.rig.run(f.specOf("oldc", buildZipBytes(f.scratch, {zdir("apps/"), zdir("apps/thirdc/"), zfile("apps/thirdc/boot.dol", "thc")}))).state == JobState::Done);
			const std::vector<ZipEntrySpec> three = {zdir("apps/"), zdir("apps/wiimc/"), zfile("apps/wiimc/boot.dol", patternBody(20000)), zfile("apps/wiimc/new.txt", "n"), zdir("apps/second/"),
			                                         zfile("apps/second/boot.dol", "newsecond"), zdir("apps/thirdc/"), zfile("apps/thirdc/boot.dol", "newthird"), zdir("config/"),
			                                         zdir("config/newss/"), zfile("config/newss/n.ini", "new=1\n")};
			const std::string zip3 = buildZipBytes(f.scratch, three);
			f.rig.answerSeq = {true, true, false};
			Outcome o = f.rig.run(f.specOf("newss", zip3));
			CHECK(f.rig.asks == 3 && !o.found && twoOk(f, false) && fileText(f.rig.root + "/apps/thirdc/boot.dol") == "thc" && !f.rig.anyStaging() && !f.rig.journal());
			CHECK(there(f.rig.root + "/apps/OpenShop/installed/oldc.json"));
			f.rig.answerSeq.clear();
			f.rig.answer = true;
			f.rig.asks = 0;
			f.rig.allAsked.clear();
			o = f.rig.run(f.specOf("newss", zip3));
			CHECK(f.rig.asks == 3 && o.state == JobState::Done && o.replaced.size() == 3 && twoOk(f, true));
			CHECK(!there(f.rig.root + "/apps/OpenShop/installed/oldc.json") && fileText(f.rig.root + "/apps/thirdc/boot.dol") == "newthird");
			for (size_t i = 0; i < 3; i++) CHECK(f.rig.allAsked[i].replacePos == i && f.rig.allAsked[i].replaceCount == 3 && f.rig.allAsked[i].replaceApps.size() == 1);
			CHECK(f.rig.allAsked[0].replaceApps[0].slug < f.rig.allAsked[1].replaceApps[0].slug && f.rig.allAsked[1].replaceApps[0].slug < f.rig.allAsked[2].replaceApps[0].slug); // ordered by name (the slug is the name here)
		}
		// the journal of a cut commit holds both old apps' moves; recovery settles it to all new or all old
		int journals = 0, rolledForward = 0, rolledBack = 0;
		for (int n = 0; n <= 60; n++) {
			ReplaceFixture f;
			fixture(f);
			JobSpec s = f.specOf("newss", buildZipBytes(f.scratch, two));
			s.replaces = {{"oldmc", "Old MC"}, {"oldb", "Old B"}};
			g_outsideRenamesLeft = n;
			const Outcome o = f.rig.run(s);
			g_outsideRenamesLeft = -1;
			if (o.state == JobState::Done) { CHECK(twoOk(f, true)); continue; }
			if (!f.rig.journal()) { CHECK(twoOk(f, false) && !f.rig.anyStaging()); continue; }
			const std::string jt = fileText(f.rig.root + "/apps/OpenShop/installed/.journal");
			size_t pod = 0, prc = 0;
			for (size_t at = jt.find("\"op\":\"parkOldDir\""); at != std::string::npos; at = jt.find("\"op\":\"parkOldDir\"", at + 1)) pod++;
			for (size_t at = jt.find("\"op\":\"parkRecord\""); at != std::string::npos; at = jt.find("\"op\":\"parkRecord\"", at + 1)) prc++;
			CHECK(pod == 2 && prc == 2); // oldmc-data and secondextra; the shared folders are parkDir + renameDir
			journals++;
			const std::vector<RecoveryRoot> roots = {{"sd", f.rig.root}};
			recover(roots);
			CHECK(!f.rig.journal() && (twoOk(f, true) != twoOk(f, false)));
			(twoOk(f, true) ? rolledForward : rolledBack)++;
		}
		CHECK(journals > 0);
		CHECK(rolledForward > 0 && rolledBack >= 0); // a legitimate multi-owner replace is recovered FORWARD (the plausibility guard does not refuse it)
	}
	// (d) an app that only keeps a file in the shipped folder (it does not list the folder), or names it by a short alias, is NOT replaceable: refused with nothing
	//     changed, nothing asked, whether or not the user agreed to replace the owner. The message names the app and the folder.
	for (int what = 0; what < 4; what++) {
		ReplaceFixture f;
		f.installOld();
		Manifest t = loadManifest(f.rig.root, "third", "sd").manifest;
		if (what == 0) t.dirs[0].files.push_back({"apps/wiimc/plugin.dol", true}); // a file inside the shared folder
		if (what == 1) t.files.push_back({"apps/WiiMC/other.dol", false});          // an outside file that lies inside it
		if (what == 2) t.dirs.push_back({"apps/WIIMC~1", true, false, {{"apps/WIIMC~1/x"}}, {}, true}); // the short alias of the folder
		if (what == 3) t.dirs[0].createdSubdirs.push_back({"apps/wiimc/cfg"});     // a subfolder of it
		validateManifest(t);
		CHECK(saveManifest(f.rig.root, t));
		const std::string before = f.state();
		const std::string text = "Third also keeps files in sd:/apps/wiimc. Delete Third first, then try again. Nothing was changed.";
		for (int agreed = 0; agreed < 2; agreed++) {
			JobSpec s = agreed ? f.replaceSpec() : f.specOf("newss", f.newZip);
			s.names = {{"third", "Third"}, {"oldmc", "Old MC"}};
			const Outcome o = f.rig.run(s);
			CHECK(o.state == JobState::Failed && o.error == text && o.replaced.empty());
			CHECK(f.rig.asks == 0 && f.state() == before && f.isOld() && !f.rig.anyStaging() && !f.rig.journal());
		}
		CHECK(installErrorSummary(InstallError::ReplaceFileOnly) == "another app keeps files in the folder");
	}
	// (e) the app being UPDATED and the app being replaced both list a folder: the old app cannot be removed completely without taking the updating app's files
	{
		ReplaceFixture f;
		f.installOld();
		CHECK(f.rig.run(f.specOf("newss", buildZipBytes(f.scratch, {zdir("apps/"), zdir("apps/newss/"), zfile("apps/newss/boot.dol", "v1")}))).state == JobState::Done);
		CHECK(spit(f.rig.root + "/apps/newss/user.sav", "user"));
		Manifest m = loadManifest(f.rig.root, "oldmc", "sd").manifest;
		m.dirs.push_back({"apps/newss", true, false, {{"apps/newss/boot.dol"}}, {}, true}); // the old app's record lists the updating app's folder too
		validateManifest(m);
		CHECK(saveManifest(f.rig.root, m));
		const std::string before = f.state();
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Failed && o.error == installErrorText(InstallError::ReplaceShared, Device::Sd, 0, 0, "Old MC") && o.replaced.empty());
		CHECK(f.state() == before && fileText(f.rig.root + "/apps/newss/user.sav") == "user" && fileText(f.rig.root + "/apps/newss/boot.dol") == "v1" && !f.rig.anyStaging() && !f.rig.journal());
		CHECK(f.rig.asks == 0 && loadManifest(f.rig.root, "oldmc", "sd").status == LoadStatus::Ok && loadManifest(f.rig.root, "newss", "sd").status == LoadStatus::Ok);
	}
	// (f) the old record spells the folder differently from the card ("apps/WiiMC" on record, "apps/wiimc" on disk): the card is case-insensitive, so it is NOT gone and is removed
	{
		ReplaceFixture f;
		f.installOld();
		Manifest m = loadManifest(f.rig.root, "oldmc", "sd").manifest;
		m.dirs[0].path = "apps/WiiMC";
		for (ManifestPath& p : m.dirs[0].files) p.path = "apps/WiiMC/" + p.path.substr(p.path.rfind('/') + 1);
		validateManifest(m);
		CHECK(saveManifest(f.rig.root, m));
		const Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Done && o.replaced.size() == 1 && f.isNew() && !f.rig.anyStaging() && !f.rig.journal());
		CHECK(!there(f.rig.root + "/apps/wiimc/saves.sav")); // the old save was removed with the folder, not left behind as a "gone" folder would
	}
	// (g) AFTER a replace the replacing app updates like any other app: no question (it owns the folder now), nothing is replaced, the user's own files in the folder
	//     are carried over, and its record stays the owner (the old app's record is gone for good, so nothing claims the folder but this app)
	{
		ReplaceFixture f;
		f.installOld();
		Outcome o = f.rig.run(f.replaceSpec());
		CHECK(o.state == JobState::Done && o.replaced.size() == 1 && f.isNew());
		CHECK(spit(f.rig.root + "/apps/wiimc/user.sav", "my own save")); // the archive does not ship it
		CHECK(spit(f.rig.root + "/apps/wiimc/settings.xml", "mine"));
		const std::string v2 = buildZipBytes(f.scratch, {zdir("apps/"), zdir("apps/wiimc/"), zfile("apps/wiimc/boot.dol", "new-v2"), zfile("apps/wiimc/new.txt", "n2"),
		                                                  zdir("config/"), zdir("config/newss/"), zfile("config/newss/n.ini", "new=2\n")});
		f.rig.answer.reset(); // a question here fails the test
		f.rig.asks = 0;
		int asked = 0;
		const JobId id = f.rig.jobs.add(JobKind::Update, f.specOf("newss", v2)); // what the Update button / Update all queues: no `replaces`
		CHECK(id != 0);
		CHECK(pump(f.rig.jobs, [&] {
			for (const JobView& v : f.rig.jobs.snapshot().line)
				if (v.id == id && v.confirmPending) asked++;
			return f.rig.jobs.queue().activeCount() == 0;
		}));
		CHECK(asked == 0 && f.rig.asks == 0);
		JobView done;
		for (const JobView& v : f.rig.jobs.snapshot().history)
			if (v.id == id) done = v;
		CHECK(done.id == id && done.state == JobState::Done && done.replaced.empty());
		CHECK(fileText(f.rig.root + "/apps/wiimc/boot.dol") == "new-v2" && fileText(f.rig.root + "/apps/wiimc/new.txt") == "n2");
		CHECK(fileText(f.rig.root + "/apps/wiimc/user.sav") == "my own save" && fileText(f.rig.root + "/apps/wiimc/settings.xml") == "mine");
		const ManifestLoad ml = loadManifest(f.rig.root, "newss", "sd");
		CHECK(ml.status == LoadStatus::Ok && ml.manifest.dirs.size() == 1 && ml.manifest.dirs[0].path == "apps/wiimc" && ml.manifest.dirs[0].created);
		CHECK(!there(f.rig.root + "/apps/OpenShop/installed/oldmc.json") && !f.rig.anyStaging() && !f.rig.journal() && f.thirdOk());
	}
}

// A zip of 3000 entries against 20 other installed apps of 300 files each: the ownership queries must not rebuild an index per entry
// (that was seconds; it is milliseconds). The bound is generous (a sanitizer build is several times slower).
static void testLargeArchiveWithManyOtherApps() {
	LoopbackServer srv;
	Temp scratch;
	std::vector<ZipEntrySpec> e = {zdir("apps/"), zdir("apps/fullapp/"), zfile("apps/fullapp/boot.dol", "x")};
	for (int i = 0; i < 3000; i++) e.push_back(zfile("apps/fullapp/d/f" + std::to_string(i) + ".txt", "abc"));
	const std::string zb = buildZipBytes(scratch, e);
	Rig rig(true, true, 20, true);
	for (int a = 0; a < 20; a++) {
		Manifest m;
		m.slug = "other" + std::to_string(a);
		m.device = "sd";
		m.version = "1";
		m.dirs.push_back({});
		m.dirs[0].path = "apps/other" + std::to_string(a);
		m.dirs[0].created = true;
		for (int f = 0; f < 300; f++) m.dirs[0].files.push_back({m.dirs[0].path + "/data/file_number_" + std::to_string(f) + ".bin", true});
		CHECK(saveManifest(rig.root, m));
	}
	const auto t0 = std::chrono::steady_clock::now();
	const Outcome o = rig.run(fullSpec(rig, srv, zb), 120000);
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
	std::printf("  3000-entry install with 20 other apps x 300 files: %lld ms\n", (long long)ms);
	CHECK(o.state == JobState::Done);
	CHECK(there(rig.root + "/apps/fullapp/d/f2999.txt"));
	CHECK(ms < 8000);
}

static void testSpecAndState() {
	AppEntry a;
	a.slug = "mame4wii";
	a.name = "MAME4Wii";
	a.version = "1.0";
	a.archiveUrl = "http://hbb1.oscwii.org/api/contents/mame4wii/mame4wii.zip";
	a.archiveMd5 = "e996304d3eb08046ff9aeb76996fa93a";
	a.archiveSize = 78687769;
	a.uncompressedSize = 1798841;
	a.packageType = PackageType::Dol;
	a.subdirectories = {"/mame", "/apps/mame4wii"};
	JobSpec s = makeInstallSpec(a, "sd:", "sd");
	CHECK(s.slug == "mame4wii" && s.url == a.archiveUrl && s.md5 == a.archiveMd5 && s.archiveSize == 78687769 &&
	      s.uncompressedSize == 1798841 && s.targetRoot == "sd:" && s.device == "sd" && s.dirs.size() == 2 &&
	      s.packageType == static_cast<uint8_t>(PackageType::Dol));
	CHECK(a.installable() && refusalOf(s) == InstallRefusal::None);
	const JobSpec bad = makeInstallSpec(a, "sd:", "sd", /*flipMd5=*/true);
	CHECK(bad.md5 != a.archiveMd5 && bad.md5.size() == 32 && bad.md5.substr(1) == a.archiveMd5.substr(1));
	// The queue-time check on the real entry never asks the card (statvfs took ~900 ms on a real Wii): the injected free-space query is not
	// called, even when it would say "full"; the job's own check at its start refuses (testPreflightAtStart / testEnospc).
	PreflightEnv env;
	int asked = 0;
	env.freeSpace = [&asked](const std::string&) -> std::optional<uint64_t> { asked++; return spaceNeeded(78687769, 1798841) - 1; };
	CHECK(queueTimeCheck(s, Device::Sd, now(), env).ok());
	CHECK(asked == 0);
	{ // the same query is used by the start check (preflight without skipSpace): there the card is asked and the refusal is NoSpace
		const PreflightResult st = preflight(s, Device::Sd, env);
		CHECK(asked == 1 && st.fail == PreflightFail::NoSpace);
	}
	// A foreign URL on the real allowlist is refused.
	s.url = "http://example.org/api/contents/mame4wii/mame4wii.zip";
	CHECK(!queueTimeCheck(s, Device::Sd, now(), env).ok());
}

int main() {
	testSpecAndState();
	testSuccess();
	testBadMd5AndSizes();
	testCheckDownloadsOff();
	testStaleCatalog();
	testRedirectNeverFollowed();
	testRetryRules();
	testPreflightAtStart();
	testEnospc();
	testCancelAndClaim();
	testOthersWhileDownloading();
	testWorkerNotRunning();
	testShutdownDuringDownload();
	testWorkerStoppedDuringDownload();
	testShortAndLongBodies();
	testCancelDuringRetryDelay();
	testFullInstall();
	testOwnFolderWithoutManifest();
	testUpdateSwapsBootFile();
	testReportedDir();
	testRefusals();
	testSpaceAfterDownload();
	testEnospcMidExtract();
	testCancelExtractAndHandOver();
	testCommitFailureRollsBack();
	testUsbDevice();
	testReinstallAfterUserDeletedFolder();
	testMultiDirWithForeignFolder();
	testBothQuestions();
	testPausedJob();
	testPlanTimeRefusalScrubs();
	testRecordsUnreadable();
	testShutdownDuringExtractAndHandOver();
	testExitDuringRealCommit();
	testInterruptedLeavesJournal();
	testLargeArchiveWithManyOtherApps();
	testReplaceOtherApp();
	testReplaceEdgeCases();
	testAfterReplaceRecordUnreadable();
	testReplaceAbortEveryStep(0);
	testReplaceAbortEveryStep(1);
	testReplaceAbortEveryStep(2);
	return checkReport("installer_test");
}
