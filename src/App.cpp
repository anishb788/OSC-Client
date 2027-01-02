#include "App.h"
#include "gfx/GlyphText.h"
#include "core/I18n.h"
#include "core/DebugLog.h"
#include "core/ExitTest.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <set>

#include <sys/stat.h> // mkdir (the exit-test folder)
#include <unistd.h> // _exit (the detached-worker exit), fsync

#include <SDL_image.h>

#include "audio/Audio.h"
#include "catalog/InstallGuard.h"
#include "catalog/OscApi.h"
#include "catalog/RefreshPolicy.h"
#include "core/Log.h"
#include "core/NameRules.h"
#include "core/PerfPhase.h"
#include "core/Version.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "install/ConfirmFlow.h"
#include "install/DeleteRunner.h"
#include "install/Messages.h"
#include "install/Recovery.h"
#include "install/Rules.h"
#include "net/HttpWii.h"
#include "platform/Platform.h"
#include "screens/HomeMenu.h"
#ifdef OPENSHOP_DEBUGTOOLS
#include "platform/ClaimProbe.h"
#include "platform/CommitProbe.h"
#endif
#include "ui/DialogLayout.h"
#include "ui/Widgets.h"

#include <zip.h>

using textsize::Role;

#ifdef OPENSHOP_DEBUGTOOLS
static int gExitWatch = 0;           // exitwatch= from devstart (0 off, 1 write only when slow or stuck, 2 write every tick); set by init(), read by handOver(). Always 0 in exit-test mode.
static std::string gExitWatchPath;   // where the watchdog writes: <dataDir>/exitwatch.txt
static bool gExitProbe = false;      // exit-test mode: the screen-colour exit probe runs in handOver()
static int gExitProbeHold = 0;       // exitprobehold= (ms): sleep in the probe's BLUE stage

namespace {
std::string readTail(const std::string& path, size_t maxBytes, bool& exists) {
	std::string out;
	std::FILE* f = std::fopen(path.c_str(), "rb");
	exists = f != nullptr;
	if (!f) return out;
	if (std::fseek(f, 0, SEEK_END) == 0) {
		const long sz = std::ftell(f);
		if (sz > (long)maxBytes) std::fseek(f, sz - (long)maxBytes, SEEK_SET);
		else std::fseek(f, 0, SEEK_SET);
	}
	char buf[512];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && out.size() < maxBytes + sizeof buf) out.append(buf, n);
	std::fclose(f);
	return out;
}

struct ExitTestRun {
	bool active = false;     // a numbered run with its own files
	std::string logPath, label;
};

// Exit-test mode, step 1 of init (after debuglog::init, before the log file is opened): number this launch, persist the number (written and fsynced
// before anything else happens), and say what happened to the previous run. The number is the one after the counter
// but skips every number whose debug log already exists, so a missing, emptied or damaged counter.txt cannot make a run overwrite an earlier log (the
// counter and run-NNN files are only ever created, never truncated: the log and watch files are opened by name only after this check, and the
// counter only moves forward). Past run kMaxRuns, or when the counter cannot be written, it says so and the caller keeps the plain debuglog.txt.
ExitTestRun beginExitTest(const std::string& dataDir) {
	ExitTestRun r;
	const std::string dir = dataDir + "/exittest";
	::mkdir(dir.c_str(), 0777); // EEXIST is fine
	bool exists = false;
	const int prev = exittest::parseCounter(readTail(dir + "/counter.txt", 64, exists));
	const int run = exittest::firstFreeRun(prev, [&](int n) {
		std::FILE* t = std::fopen((dir + "/" + exittest::runFile(n, "debuglog")).c_str(), "rb");
		if (t) std::fclose(t);
		return t != nullptr;
	});
	if (run != prev + 1) LOG("exittest: counter.txt says %d (%s) but run-%03d-debuglog.txt and later files exist: this is run %d, nothing is overwritten", prev, exists ? "unreadable or damaged counts as 0" : "missing", prev + 1, run);
	if (!exittest::runAllowed(run)) {
		LOG("exittest: run %d is past the limit of %d runs: no new files, the log goes to the plain debuglog.txt", run, exittest::kMaxRuns);
		return r;
	}
	std::FILE* f = std::fopen((dir + "/counter.txt").c_str(), "wb");
	bool wrote = false;
	if (f) {
		wrote = std::fprintf(f, "%d\n", run) > 0;
		wrote = std::fflush(f) == 0 && wrote;
		const int fd = ::fileno(f);
		if (fd >= 0) (void)::fsync(fd);
		std::fclose(f);
	}
	if (!wrote) {
		LOG("exittest: the run counter in %s could not be written: no numbered files, the log goes to the plain debuglog.txt", dir.c_str());
		return r;
	}
	r.active = true;
	r.logPath = dir + "/" + exittest::runFile(run, "debuglog");
	r.label = exittest::label(run);
	LOG("exittest: %s (the screen-colour exit probe runs every run)", r.label.c_str());
	bool le = false;
	std::string lt;
	if (run > 1) lt = readTail(dir + "/" + exittest::runFile(run - 1, "debuglog"), 6000, le);
	LOG("%s", exittest::describePrevious(run - 1, le, lt).c_str());
	return r;
}
} // namespace
static std::string gExitTestLabel; // the on-screen label (empty = none); set by init(), drawn by run()
#endif

bool App::init(int argc, char** argv) {
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) {
		LOG("SDL_Init: %s", SDL_GetError());
		return false;
	}
	platform::init(argc, argv);
#ifdef OPENSHOP_DEBUGTOOLS
	debuglog::init(); // before the worker thread exists
	// The dev options are read this early so that exit-test mode can pick the log file (devstart only needs the data folder).
	opts = DevOptions::load(platform::dataDir());
	std::string logPath = platform::dataDir() + "/debuglog.txt";
	gExitWatch = opts.exitWatch;
	gExitWatchPath = platform::dataDir() + "/exitwatch.txt";
	if (opts.exitTest) {
		const ExitTestRun t = beginExitTest(platform::dataDir());
		if (t.active) {
			logPath = t.logPath;
			gExitWatch = 0; // the SD watchdog is blind when IOS stops answering; exit-test mode uses the screen-colour probe instead
			gExitProbe = true;
			gExitProbeHold = opts.exitProbeHold;
			gExitTestLabel = t.label;
		}
	}
	std::string logPathGaveUp; // logpath= with every numbered name taken: the log stays at the default path
	if (!opts.exitTest && !opts.logPath.empty()) {
		// logpath=: the kit's one results folder. A name that is already there is never overwritten: "<name>-2.txt", "-3", ... (the first free one);
		// when -2 to -99 are all taken the option gives up and the log goes to the default file (and says so once it is open).
		const std::string wanted = opts.logPath;
		const size_t dot = wanted.find_last_of('.');
		const size_t slash = wanted.find_last_of("/:");
		const bool hasExt = dot != std::string::npos && (slash == std::string::npos || dot > slash);
		const std::string stem = hasExt ? wanted.substr(0, dot) : wanted, ext = hasExt ? wanted.substr(dot) : std::string();
		auto exists = [](const std::string& path) {
			std::FILE* probe = std::fopen(path.c_str(), "rb");
			if (probe) std::fclose(probe);
			return probe != nullptr;
		};
		std::string candidate = wanted;
		for (int n = 2; exists(candidate) && n < 100; n++) candidate = stem + "-" + std::to_string(n) + ext;
		if (!exists(candidate)) logPath = candidate;
		else logPathGaveUp = wanted;
	}
	debuglog::openFile(logPath);
	perfphase::markMainThread();
	perfphase::enable(opts.perf); // the per-phase frame timing of perf=1 is a debug-build tool; a release build never turns it on
	if (opts.logMem) debuglog::setHold(true);
	if (!logPathGaveUp.empty()) LOG("[debug] logpath=%s and its -2 to -99 names all exist; not overwriting any of them, logging to %s", logPathGaveUp.c_str(), logPath.c_str());
	LOG("[debug] DEBUG BUILD (DEBUGTOOLS=1): every log line goes to the screen and to %s", logPath.c_str());
	if (opts.logMem) LOG("[debug] logmem=1: the log file is written only when a job window closes and at exit (lines are kept in memory until then)");
#endif
#ifndef OPENSHOP_DEBUGTOOLS
	opts = DevOptions::load(platform::dataDir());
#endif
	settings_ = Settings::load(platform::dataDir()); // also moves M3's appsdevice.ini into settings.ini
	// The language (M4 16): before anything lays out, measures or keeps a text, and before the worker threads exist. English unless
	// lang/<code>.ini is on the card.
	{
		std::string lang = platform::systemLanguage();
#ifdef OPENSHOP_DEBUGTOOLS
		if (!opts.lang.empty()) lang = opts.lang;
#else
		if (!opts.lang.empty()) LOG("Dev options: lang only works in the DEBUGTOOLS build; ignored");
#endif
		[[maybe_unused]] const i18n::LoadResult r = i18n::load(lang, platform::dataDir() + "/lang");
		// Debug log only, in the order of LoadResult::File.
		[[maybe_unused]] static constexpr const char* kFile[] = {"not there", "read", "too large (over 256 KB), ignored", "could not be read, ignored"};
		LOG("Language: %s; lang/%s.ini: %s, %d text(s) taken, %d unknown key(s), %d bad line(s), %d empty", lang.c_str(), lang.c_str(),
		    kFile[(int)r.file], r.applied, r.unknown, r.badLines, r.empty);
		for ([[maybe_unused]] const std::string& key : r.badButtons) LOG("Language: %s names other buttons than the English text; English used", key.c_str());
	}
	// "Text size" (M4 9): set once, here, before anything lays out or measures text. A change in Settings applies on the next start.
	textsize::setScale(settings_.largeText ? textsize::kLargeScale : 1.0f);
	if (!gfx.init(platform::widescreen(), 2)) return false;
	// Corner masks for every radius the UI reaches, hover growth, focus glow and shadow spread included (the largest
	// is the 54 px Download capsule's shadow, 27 + 2 + 6). Built here once so hovering never creates textures mid-frame.
	gfx.prewarmCircles(40);
	if (!text.init(gfx.renderer(), gfx.scaleX())) return false;
	// Characters the built-in font lacks (M4 15): the font file next to the app, opened only when a string needs it.
	text.setFallbackPath(platform::dataDir() + "/fonts/fallback.ttf");
	text.setGlyphs(&gfx); // button glyphs inside text (M5 H6b)
	audio::init(opts.bgmPath.empty() ? platform::dataDir() : opts.bgmPath, opts.audioBuf, opts.musicRam,
	            {settings_.musicOn, settings_.musicVolume, settings_.sfxVolume, settings_.musicTrack, settings_.playMode}); // after the dev options: audiobuf= (Increment 17)
#ifndef OPENSHOP_DEBUGTOOLS
	if (opts.quitAfterMs >= 0 || opts.closeAfterMs >= 0 || opts.resetAfterMs >= 0 || opts.powerOffAfterMs >= 0 || opts.exitCancelAtMs >= 0)
		LOG("Dev options: quitafter=, closeafter=, resetafter=, poweroffafter= and exitcancel= only work in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (!opts.replaceAnswer.empty()) LOG("Dev options: replaceanswer= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (!opts.logPath.empty()) LOG("Dev options: logpath= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (opts.logMem) LOG("Dev options: logmem= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (!opts.musicDemo.empty()) LOG("Dev options: musicdemo= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (opts.animDemo) LOG("Dev options: animdemo= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (opts.sfxDemo) LOG("Dev options: sfxdemo= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (opts.tiltSet) LOG("Dev options: tilt= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
	if (!opts.batteries.empty()) LOG("Dev options: batteries= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
#endif
#ifdef OPENSHOP_DEBUGTOOLS
	if (!opts.batteries.empty()) {
		forcedBatteries_ = battery::parseForced(opts.batteries);
		if (!forcedBatteries_) LOG("Dev options: batteries=%s is not four of 0..4 or '-', ignored", opts.batteries.c_str());
	}
#endif
	platform::initConsole(opts.console); // after the dev options: the console= override; logs what was detected
	// The app stays usable without it, but submit() then returns 0 and nothing network-related can run.
	if (!worker_.start()) LOG("ERROR: the net worker failed to start; every network job will be rejected (worker().running() is false)");
	if (!opts.nettest.empty() || !opts.nettestBg.empty()) {
		std::string script = opts.nettestBg.empty() ? opts.nettest : "bg:" + opts.nettestBg + (opts.nettest.empty() ? "" : "," + opts.nettest);
		net::nettestLogTo(platform::dataDir() + "/nettest.txt");
		netTest_ = std::make_unique<net::NetSelfTest>(worker_, script, opts.nettestQuit);
	}
	{
		IconCacheConfig ic;
		ic.enabled = !opts.mock; // the mock catalog has no real icons: placeholders, and no network or SD use
		ic.network = !opts.offline;
		ic.cacheDir = platform::dataDir() + "/cache";
		ic.urlBase = opts.iconBase;
		icons_ = std::make_unique<IconCache>(&worker_, gfx.renderer(), std::move(ic));
		ui.icons = icons_.get();
	}
	{
		const time_t built = (time_t)kBuildTime;
		char when[32] = "unknown";
		if (const tm* utc = gmtime(&built)) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S UTC", utc);
		LOG("%s %s, built %s, User-Agent: %s", kAppName, OPENSHOP_VERSION, when, userAgent());
	}
	LOG("libzip %s", zip_libzip_version()); // proves the archive library is linked (M3 installs use it)
	LOG("Dev options: %s", opts.describe().c_str());
	{
		install::AppsDeviceSetting::Mounts m;
		for (const auto& r : platform::storageRoots()) {
			if (r.id == install::deviceId(install::Device::Sd)) { m.sd = r.mounted; m.sdRoot = r.root; }
			else if (r.id == install::deviceId(install::Device::Usb)) { m.usb = r.mounted; m.usbRoot = r.root; }
		}
		std::optional<install::Device> ov;
		if (!opts.appsDevice.empty()) {
			ov = install::parseDeviceId(opts.appsDevice);
			if (!ov) LOG("Apps device: dev option appsdevice=%s is not sd or usb, ignored", opts.appsDevice.c_str());
		}
		appsDevice_.setBusy([this] { return jobs_.busy(); }); // any queued or running job but Cleanup (Increment 7)
		appsDevice_.init(settings_, m, ov, [this] { return saveSettings(); });
		if (opts.appsDeviceSwap)
			LOG("Apps device: appsdeviceswap=1 requested; it switches to the other device once, after the first scan (session only, not saved)");
	}
	{
		// Journal-driven recovery (M3 Increment 6): finish or undo an install that was interrupted by a power cut or a crash, on
		// EVERY mounted device (not only the one "Show apps on" picks). Renames and probes only (no bulk deletion: leftover
		// staging folders wait for Increment 7's Cleanup job), so it runs here, before any screen. A device that is not mounted
		// is skipped silently: its journal waits for a start where it is present. Nothing is logged for a device with nothing
		// to recover.
		std::vector<install::RecoveryRoot> mounted;
		for (const auto& r : platform::storageRoots())
			if (r.mounted) mounted.push_back({r.id, r.root});
		std::vector<install::RootRecovery> recovered = install::recover(mounted);
		for (const install::RootRecovery& rr : recovered)
			if (rr.outcome != install::RecoveryOutcome::Nothing)
				LOG("Recovery on %s: %s%s", rr.id.c_str(), install::describe(rr.outcome), rr.detail.empty() ? "" : (" (" + rr.detail + ")").c_str());

		// The job system (Increment 7): the install worker thread, then the first real job, Cleanup, per mounted root. Staging
		// cleanup is NOT done at start-up on the main thread (user decision 2026-11-27); it runs here on the worker. A root whose
		// recovery was LeftAlone or Failed keeps its journal and the parked old app behind it, so it gets no Cleanup job (and
		// cleanStaging's own guard would refuse it anyway).
		install::Jobs::Config jc;
		for (const auto& r : platform::storageRoots()) jc.removeRoots.push_back(r.root);
		jc.measureStack = opts.perf;
		jc.logProgress = opts.devJobs > 0 || opts.perf || !opts.installSlug.empty();
#ifdef OPENSHOP_DEBUGTOOLS
		if (opts.commitWaitMs > 0) jc.commitWaitMs = (uint32_t)opts.commitWaitMs; // dev: makes the detached-worker exit reachable (Increment 16 review)
#endif
		if (!jobs_.start(jc)) {
			LOG("Jobs: the install worker could not be started; installs will fail");
		} else {
			install::Installer::Config ic;
			ic.worker = &worker_;
			ic.removeRoots = jc.removeRoots;
			if (opts.stepMs > 0) ic.stepBudgetMs = (uint32_t)opts.stepMs; // dev: tune the extraction slice against frame time and music (Increment 17)
			// The stale-catalog refresh (user decision 2026-12-03): the same server and cache the catalog loader uses.
			ic.catalogBaseUrl = opts.apiBase.empty() ? oscapi::kBaseUrl : opts.apiBase;
			ic.catalogCacheDir = platform::dataDir() + "/cache";
			ic.fresh = fresh_;
#if OPENSHOP_INSTALLER_TESTHOOKS
			ic.devUndeclared = opts.undeclared; // DEBUGTOOLS builds only (Increment 10)
			ic.devCommitDelayMs = (uint32_t)std::max(0, opts.commitDelayMs); // DEBUGTOOLS builds only (Increment 16)
#else
			if (!opts.undeclared.empty()) LOG("Dev options: undeclared=%s only works in the DEBUGTOOLS build (./dev builds it by itself); ignored", opts.undeclared.c_str());
			if (opts.commitDelayMs > 0) LOG("Dev options: commitdelayms= only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
#endif
			installer_ = std::make_unique<install::Installer>(std::move(ic));
			jobs_.setRunner(install::JobKind::Install, installer_->runner(install::JobKind::Install)); // download, verify, extract, commit (Increments 8, 8a)
			jobs_.setRunner(install::JobKind::Update, installer_->runner(install::JobKind::Update));
			jobs_.setRunner(install::JobKind::Scan, install::makeScanRunner(scanBox_)); // the installed-apps scan (Increment 11)
			{
				install::DeleteRunnerConfig dc;
				dc.removeRoots = jc.removeRoots;
#if OPENSHOP_INSTALLER_TESTHOOKS
				dc.stepDelayMs = (uint32_t)opts.deleteStepMs; // DEBUGTOOLS builds only (Increment 12)
				dc.abortAfterStep = (uint32_t)opts.deleteAbortAfter;
				dc.exitOnAbort = true;
#else
				if (opts.deleteStepMs || opts.deleteAbortAfter || !opts.deleteSlug.empty())
					LOG("Dev options: delete=, deletestepms= and deleteabort= only work in the DEBUGTOOLS build (./dev builds it by itself); ignored");
#endif
				jobs_.setRunner(install::JobKind::Delete, install::makeDeleteRunner(std::move(dc))); // Delete (Increment 12)
			}
			for (size_t i = 0; i < mounted.size(); i++) {
				const install::RecoveryOutcome o = recovered[i].outcome;
				if (o == install::RecoveryOutcome::LeftAlone || o == install::RecoveryOutcome::Failed) {
					LOG("Cleanup: not queued for %s (recovery: %s)", mounted[i].id.c_str(), install::describe(o));
					continue;
				}
				jobs_.queueCleanup(mounted[i].root, mounted[i].id);
			}
			if (opts.devJobs > 0) {
				const uint32_t ms = opts.devJobMs >= 0 ? (uint32_t)opts.devJobMs : 3000u;
				LOG("Dev jobs: queueing %d Sleep job(s) of %u ms%s%s", opts.devJobs, ms, opts.devJobFail ? ", the last one fails" : "",
				    opts.devJobCommit ? ", second half counts as the commit phase" : "");
				if (!opts.devJobSlug.empty()) LOG("Dev jobs: the last one belongs to app '%s' and acts out an install", opts.devJobSlug.c_str());
				bool devAsk = false;
#if OPENSHOP_INSTALLER_TESTHOOKS
				devAsk = opts.devJobAsk; // DEBUGTOOLS builds only (Increment 13b)
#else
				if (opts.devJobAsk) LOG("Dev options: devjobask=1 only works in the DEBUGTOOLS build (./dev builds it by itself); ignored");
#endif
				jobs_.queueDevSleeps(opts.devJobs, ms, opts.devJobFail, opts.devJobCommit, appsRoot(), opts.devJobSlug, {}, opts.devJobFailKind, opts.devJobFailFirst, devAsk);
			}
		}
	}
	switch (opts.probeChoice()) { // one probe per launch
		case DevOptions::ProbeChoice::Heap: platform::heapProbe(); break;
		case DevOptions::ProbeChoice::Stack: platform::stackProbe(); break;
		case DevOptions::ProbeChoice::Commit:
#ifdef OPENSHOP_DEBUGTOOLS
			platform::commitProbe(opts.commitProbe, opts.commitProbeFiles, opts.commitProbeStackKb);
#else
			LOG("probe: commitprobe=%s was requested, but the commit probe only exists in DEBUGTOOLS builds (./dev run --commitprobe builds one)",
			    opts.commitProbe.c_str());
#endif
			break;
		case DevOptions::ProbeChoice::Claim:
#ifdef OPENSHOP_DEBUGTOOLS
			platform::claimProbe(jobs_); // queues three jobs and returns: the probe runs on the install worker, the UI keeps drawing
#else
			LOG("probe: claimprobe=1 was requested, but the claim probe only exists in DEBUGTOOLS builds (./dev run --claimprobe builds one)");
#endif
			break;
		case DevOptions::ProbeChoice::Conflict:
			LOG("probe: more than one of heapprobe, stackprobe, commitprobe and claimprobe was requested; they disturb each other, so NONE runs. Ask for one.");
			break;
		case DevOptions::ProbeChoice::None: break;
	}
	// A release must not behave differently because of a stray devstart file or environment variable, so say so loudly.
	// (Compile-time gating of these hooks is a later item; this is only the warning.)
	if (const std::string active = opts.active(); !active.empty())
		LOG("WARNING: DEV OPTIONS ACTIVE, this is not a normal launch: %s", active.c_str());
	// Only the failure is logged: a normal launch writes nothing to the SD card but the catalog and icon caches.
	if (!(IMG_Init(IMG_INIT_PNG) & IMG_INIT_PNG)) LOG("SDL2_image: IMG_Init(PNG) failed: %s", IMG_GetError());

	LoaderOptions startup = LoaderOptions::from(opts);
	startup.worker = &worker_;
	startup.cacheDir = platform::dataDir() + "/cache";
	auto loading = makeLoadingScreen(startup);
	loads.recordStartupScreen(loading.get());
	stack.push_back(std::move(loading));
	return true;
}

// Development shortcut: `./dev run --screen detail` writes <dataDir>/devstart (see DevOptions)
// so the app opens straight on the screen being worked on.
void App::openDevStartScreen() {
	const std::string& which = opts.screen;
#ifdef OPENSHOP_DEBUGTOOLS
	if (which.empty()) {
		stack.push_back(makeNetTestScreen());
		return;
	}
#endif
	if (which.empty() || which == "home") return;
	LOG("Dev start screen: %s", which.c_str());

	if (which == "search") stack.push_back(makeSearchScreen());
	else if (which == "list") stack.push_back(makeListScreen("Games", [](const Catalog& c) { return c.inCategory("games"); }, kAllSorts, SortMode::Popular));
	else if (which == "detail" && catalog.featured()) stack.push_back(makeDetailScreen(*catalog.featured()));
	else if (which.compare(0, 7, "detail:") == 0) {
		// detail:<slug> opens that app (Increment 9); an unknown slug falls back to the featured app, with a log line.
		const std::string slug = which.substr(7);
		const AppEntry* a = catalog.find(slug);
		if (!a) LOG("Dev start screen: no app '%s' in the catalog, opening the featured app instead", slug.c_str());
		if (!a) a = catalog.featured();
		if (a) stack.push_back(makeDetailScreen(*a));
	}
	else if (which == "downloads") stack.push_back(makeDownloadsScreen());
	else if (which == "myapps") stack.push_back(makeMyAppsScreen());
	else if (which == "settings") stack.push_back(makeSettingsScreen(*this));
	else if (which == "music") stack.push_back(makeMusicScreen(*this));
	else if (which == "musicpicker") stack.push_back(makeMusicPickerScreen());
	else if (which == "help") stack.push_back(makeHelpScreen());
	else if (which == "credits") stack.push_back(makeCreditsScreen());
	else if (which == "licenses") stack.push_back(makeLicensesScreen());
	else if (which == "dialog") quitPrompt();
#ifdef OPENSHOP_DEBUGTOOLS
	else if (which == "widgets") stack.push_back(makeWidgetsPreviewScreen());
	else if (which == "glyphs") stack.push_back(makeGlyphsScreen());
	else if (which == "sfxtest") stack.push_back(makeSfxTestScreen(opts.sfxDemo));
	else if (which == "settingsend") stack.push_back(makeSettingsScreen(*this, SettingsStart::End));
	else if (which == "settingsreset") stack.push_back(makeSettingsScreen(*this, SettingsStart::Reset));
#endif
	else LOG("Unknown start screen '%s' (home, search, list, detail, detail:<slug>, downloads, myapps, settings, music, musicpicker, help, credits, licenses, dialog; debug builds also widgets, glyphs, settingsend, settingsreset, sfxtest)", which.c_str());
}

// The exit steps (Increment 16, the red-screen hunt). In a DEBUGTOOLS build every step is logged BEFORE it runs and the line is on the card
// (fflush + fsync) before the step starts, with the debuglog file kept open until the last one: after a hang or a red screen the file ends at the
// step that never finished. A release build logs nothing extra and does the same steps.
#ifdef OPENSHOP_DEBUGTOOLS
#define EXIT_STEP(...)                       \
	do {                                     \
		LOG("[exit] " __VA_ARGS__);          \
		debuglog::flushNow();                \
	} while (0)
#else
#define EXIT_STEP(...) do {} while (0)
#endif

void App::setCheckDownloads(bool on) {
	if (settings_.checkDownloads == on) return;
	settings_.checkDownloads = on; // the next queued job copies it; saved by saveSettings() (Back from Settings, exit)
	LOG("Settings: Check downloads turned %s", on ? "on" : "off");
}

void App::resetToDefaults() {
	settings_.resetToDefaults();
	audio::setMusicVolume(settings_.musicVolume);
	audio::setSfxVolume(settings_.sfxVolume);
	audio::setPlayMode(settings_.playMode);
	audio::resetTrack(); // before the music is switched on: an old track that was off is never sounded
	audio::setMusicEnabled(settings_.musicOn);
	LOG("Settings: reset to defaults");
	saveSettings();
}

void App::setShowDeprecated(bool on) {
	if (settings_.showDeprecated == on) return;
	settings_.showDeprecated = on;
	LOG("Settings: Show deprecated apps turned %s", on ? "on" : "off");
}

void App::setShowUnsupported(bool on) {
	if (settings_.showUnsupported == on) return;
	settings_.showUnsupported = on;
	LOG("Settings: Show apps for other consoles turned %s", on ? "on" : "off");
}

void App::applyBrowseFilter() {
	const uint32_t before = catalog_.viewGeneration();
	catalog_.setFilter({settings_.showDeprecated, settings_.showUnsupported, platform::console()});
	if (catalog_.viewGeneration() != before) LOG("Browse filter: %d of %d apps shown", catalog_.count(""), (int)catalog_.apps.size());
}

bool App::saveSettings() {
	// The HOME menu's pause is not the user's choice (musicEnabled() ignores it). Without a music file the stored choice stays as it was.
	if (audio::hasMusic()) settings_.musicOn = audio::musicEnabled();
	settings_.musicVolume = audio::musicVolume();
	settings_.sfxVolume = audio::sfxVolume();
	settings_.musicTrack = audio::selectedTrack();
	settings_.playMode = audio::playMode();
	const bool ok = settings_.save();
	appsDevice_.noteSaved(ok);
	return ok;
}

void App::shutdown() {
	// Normally the pending-quit state (quitTick) has already waited for the install worker, in the main loop, so the window and the drawing kept
	// going; then these calls find nothing left to wait for. They stay for the paths that end the main loop another way (the net self-test's quit,
	// an init failure after the worker started): bounded, as before (1.5 s, or 30 s while a commit is in progress).
	jobs_.beginShutdown();
	worker_.cancelAll();
	jobs_.shutdown();
	// First, while the SDL timer and threads still exist: cancels and joins any in-flight transfer.
	uint32_t stopT0 = SDL_GetTicks();
	worker_.stop();
	// Results the main thread never got to drain: their captures are destroyed now, while SDL is still up, not in ~Worker
	// after SDL_Quit().
	worker_.discardResults();
	if (netTest_) NTLOG("[nettest] net worker stopped in %u ms", SDL_GetTicks() - stopT0);
	// Before SDL goes away; skips net_deinit (and says why) when init or a DNS lookup is still live in IOS. No-op on PC.
	const char* netDown = net::shutdown();
	if (netTest_) NTLOG("[nettest] net shutdown: %s", netDown);
	if (netTest_) net::nettestLogTo("");
#ifdef OPENSHOP_DEBUGTOOLS
	LOG("[debug] worker stopped in %u ms; net shutdown: %s; exiting", SDL_GetTicks() - stopT0, netDown);
#endif
	const bool detached = jobs_.detachedWorker();
	// Every way out ends here (HOME, window close, Reset, Power): after the workers, before the Wiimote and video teardown. With a given-up
	// (detached) worker the card is not touched: that stuck job may still be using it.
	if (detached) LOG("Settings: not saved on exit because a stuck job may still be using the card");
	else saveSettings();
	const quitflow::Kind leaveKind = quit_.pending() ? quit_.kind() : quitflow::Kind::Quit;
	const quitflow::ExitPlan plan = quitflow::planExit(leaveKind, detached);
	exitPlan_ = plan;
	EXIT_STEP("workers done (install worker %s, net worker stopped); exit kind: %s", detached ? "DETACHED: it may still write, so nothing is torn down under it that it uses" : "joined",
	          leaveKind == quitflow::Kind::PowerOff ? "power off" : leaveKind == quitflow::Kind::Reset ? "reset" : "quit");
	if (plan.teardown) {
		EXIT_STEP("screens, icon cache and their textures");
		stack.clear();
		// Textures must go before the renderer does (Gfx::shutdown below).
		ui.icons = nullptr;
		icons_.reset();
		EXIT_STEP("IMG_Quit");
		IMG_Quit();
#ifdef OPENSHOP_DEBUGTOOLS
		{
			audio::logDiag("exit");
			const audio::ExitState st = audio::exitState();
			EXIT_STEP("audio state before the teardown: %d SFX channel(s) playing; music %s", st.sfxPlaying, st.musicPlaying ? (st.musicPaused ? "playing but paused (menu open)" : "playing") : "not playing");
		}
#endif
		EXIT_STEP("audio: Mix_HaltMusic / Mix_CloseAudio / Mix_Quit (SDL's AESND device closes with it)");
		audio::shutdown();
		EXIT_STEP("text: TTF_Quit");
		text.shutdown();
	} else {
		EXIT_STEP("detached worker: skipping the teardown of screens, icons, IMG, audio, TTF, the renderer and SDL (the worker may still use them)");
	}
	// The probable fix for the red screen: SDL_Quit frees both XFBs while the video interface still scans them. Blank the output first and wait for it to take effect.
	// Also when detached: a stale frame must not be on screen while the loader takes over.
	EXIT_STEP("video: blank the output and wait for the vertical sync (before the framebuffers are freed or abandoned)");
	platform::quiesceVideo();
	if (plan.teardown) {
		EXIT_STEP("Gfx: renderer and window");
		gfx.shutdown();
		EXIT_STEP("SDL_Quit (video, audio, timer, joystick: frees the XFBs)");
		SDL_Quit();
	}
	EXIT_STEP("audio hardware: unregister the DMA callback, stop the audio DMA");
	platform::stopAudioHardware();
	EXIT_STEP("storage: no explicit unmount (never done; files are flushed on close, the journal is fsynced)%s", detached ? "; a detached worker may still write, so the card stays as it is" : "");
	if (plan.fastExitAfter) {
		// Detached: the App is NOT destroyed (the worker may still use its members); hand over right here.
		EXIT_STEP("detached worker: the App stays as it is (its members are not destroyed under the worker)");
		handOver(plan.end);
		std::fflush(nullptr);
		_exit(0); // the detached path's deliberate _exit (handOver returned; on the Wii a power-off never gets here)
	}
	// The log stays OPEN: main() destroys the App next (App::destroy, logged) and then calls handOver(), which closes it as its very last act.
	EXIT_STEP("teardown done: main() destroys the App next (%s), then hands over to the loader%s", plan.destroyApp ? "plan: destroy" : "plan: keep", plan.end == quitflow::End::PowerOff ? " by powering off" : "");
}

// Step 2 of leaving (normal path): the member destructors, with the log still open. Everything with a thread, a socket or an SDL object was stopped or
// freed in shutdown(), so what runs here is plain C++ destruction, in reverse declaration order: dialog, screens (already cleared), the Jobs / Worker
// state and the InstalledIndex, the catalog, then Gfx / Text / Ui (nothing left in them: SDL_Quit already ran, and their destructors call no SDL).
// Nothing is left for main()'s return or for a static destructor.
void App::destroy(std::unique_ptr<App>& app) {
	EXIT_STEP("App: destroying the member objects (workers, jobs, index, catalog, Gfx, Text, Ui)");
	app.reset();
	EXIT_STEP("App: destroyed");
}

// The one handover to the loader (Increment 18; the audit is in the notes of the increment and in the comment above platform::powerOff).
//   * Normal exit (End::Handover): handOver() closes the log and RETURNS, main() returns, and the C library's standard exit() runs (atexit handlers,
//     static destructors, stdio flush) and ends in libogc's __syscall_exit: HBC stub at 0x80001800 present -> SYS_ResetSystem(SYS_SHUTDOWN) and a jump to
//     the stub; absent -> SYS_HOTRESET (SYS_POWEROFF when the power state says so). The stub is looked up and logged so the trail says which of the two
//     will happen. An explicit fflush(nullptr) + _exit(0) was tried in Increment 18 round 2 and is NOT equivalent in Dolphin (see the notes): Dolphin then
//     never stopped by itself after the exit, while the standard exit did every time. The cause is unknown, so the standard exit is used.
//   * Detached worker (End::FastExit): handOver() returns too; shutdown() then does fflush + _exit(0) on purpose (static destructors would race the
//     worker). That path is unverified in Dolphin since the _exit finding.
//   * Power: SYS_ResetSystem(SYS_POWEROFF) RETURNS on the Wii (disassembled: it ends with STM_ShutdownToStandby / STM_ShutdownToIdle,
//     __IOS_ShutdownSubsystems and a tail call to __PADDisableRecalibration, with the interrupts off; the console is powered off by IOS /
//     the hardware after that, not by a jump). So after it the Wii must never fall through to an exit: that would run __syscall_exit, a second
//     SYS_ResetSystem and a jump to the Homebrew Channel. It parks in a sleep loop instead and waits for the power-off to take effect.
void App::handOver(quitflow::End end) {
	const bool power = end == quitflow::End::PowerOff;
	[[maybe_unused]] const bool stub = platform::loaderStubPresent(); // only for the log line (a release build logs nothing)
#ifdef __wii__
	EXIT_STEP(EXITTEST_HANDOVER_TEXT " %s; loader stub at 0x80001800: %s; next: the Wiimote step, the exit watchdog / colour probe if on, then the log is closed",
	          power ? "SYS_ResetSystem(SYS_POWEROFF), which returns, then wait for the power-off"
	                : end == quitflow::End::FastExit ? "fflush + _exit(0) -> libogc __syscall_exit (SYS_ResetSystem, then the stub)" : "main() returns -> exit() -> libogc __syscall_exit (SYS_ResetSystem, then the stub)",
	          stub ? "present" : "absent");
#else
	EXIT_STEP(EXITTEST_HANDOVER_TEXT " %s; next: the Wiimote step (nothing on the PC), the exit watchdog if on, then the log is closed (PC: handOver() returns, main() returns, the C library's exit runs)", power ? "power off requested (logged only)" : "no loader on the PC");
#endif
	// The Wiimote step (every build, exit-test mode included). libogc's WPAD_Shutdown frees the Wiimotes' data but leaves a pointer to it
	// in the Bluetooth receive path, so a packet from a Wiimote that is still connected can crash the exit (hardware run 36). So every connected Wiimote is disconnected
	// first (a Wiimote still in its handshake is waited for, up to 500 ms), we poll up to 1000 ms until each one has reported, and WPAD_Shutdown is called here; libogc's
	// own call from its reset function is then a repeat that finds nothing to do. Each WPAD_Disconnect can block for about 150 ms by itself, so the whole step can take
	// longer than the poll cap; the log gives the parts and the total. Nothing of ours touches WPAD after this (see platform::probeWiimotes). The screen is already
	// black by now (quiesceVideo), so the Wiimote lights go out here, before the loader appears.
	{
		const platform::WiimoteProbe wp = platform::probeWiimotes();
		EXIT_STEP("Wiimotes: WPAD status %d (2 = enabled); %s%s; disconnecting each, then WPAD_Shutdown (handshake wait cap 500 ms, poll cap 1000 ms)", wp.status, exittest::listChannels(wp.connected).c_str(),
		          wp.handshaking ? (", still handshaking: " + exittest::channelNumbers(wp.handshaking)).c_str() : "");
		[[maybe_unused]] const platform::WiimoteExit we = platform::disconnectAndShutdownWiimotes(wp, 500, 1000);
		for (int ch = 0; ch < 8; ++ch)
			if (we.stillHandshaking & (1u << ch)) EXIT_STEP("Wiimotes: channel %d was still handshaking after %d ms: left connected", ch, we.handshakeWaitMs);
		EXIT_STEP("Wiimotes: %s; handshake wait %d ms, WPAD_Disconnect calls %d ms, poll %d ms%s, WPAD_Shutdown %d ms; step total %d ms", exittest::describeChannels(we.requested, we.done).c_str(), we.handshakeWaitMs, we.callsMs, we.pollMs,
		          we.capHit ? " (HIT THE 1000 ms CAP: a channel never reported)" : "", we.shutdownMs, we.totalMs);
	}
#ifdef OPENSHOP_DEBUGTOOLS
	if (gExitWatch > 0) {
		const bool ok = platform::startExitWatch(gExitWatchPath, gExitWatch == 2);
		EXIT_STEP("exitwatch=%d (%s): %s", gExitWatch, gExitWatchPath.c_str(), ok ? "reset functions registered, watchdog thread running" : "not started (PC build, or the file / thread could not be created or written)");
	}
	if (gExitProbe) {
		const platform::ExitProbeInfo pi = platform::startExitProbe();
		EXIT_STEP("exit probe: %s (BLUE = handover done, GREEN = reset pass running, YELLOW = pass finished, WHITE = final call, MAGENTA = power-off returned; blocks = passes; moving block = heartbeat)",
		          pi.started ? "screen is BLUE now, reset functions registered" : "not started (PC build, or no framebuffer)");
		if (pi.started) EXIT_STEP("probe paint took %u us (full screen, once); band paint took %u us (each stage change); heartbeat: %s", (unsigned)pi.fullPaintUs, (unsigned)pi.bandPaintUs, pi.heartbeat ? "yes" : "no (thread not created)");
	}
	debuglog::closeFile();
	if (gExitProbe) platform::exitProbeHold(gExitProbeHold); // devstart exitprobehold= (Dolphin screenshots); 0 on hardware
#endif
	if (power) {
		platform::powerOff(); // the PC build only logs and returns; the Wii returns too (see above)
#ifdef OPENSHOP_DEBUGTOOLS
		platform::exitProbeParked(); // MAGENTA, plus whether the interrupts are on
#endif
#ifdef __wii__
		for (;;) usleep(100000); // never fall through to an exit: that would reset a second time and jump to the loader
#endif
	}
}

void App::push(std::unique_ptr<Screen> s, Transition t) {
	if (fadeDir == 1) return; // a transition is already in progress
	pendingPush = std::move(s);
	fadeType = t;
	fadeDir = 1;
}

void App::pop(Transition t) {
	if (fadeDir == 1 || stack.size() <= 1) return;
	audio::play(audio::Sfx::Back);
	pendingPop = true;
	fadeType = t;
	fadeDir = 1;
}

bool App::resetTo(std::unique_ptr<Screen> s, bool openDevStart) {
	if (fadeDir == 1) return false; // a transition is already fading out
	pendingReset = std::move(s);
	resetOpensDevStart = openDevStart;
	fadeType = Transition::Fade;
	fadeDir = 1;
	return true;
}

uint32_t App::beginLoad(const Screen* from) { return loads.beginLoad(from); }

bool App::installCatalog(Catalog&& c, uint32_t token, bool fetchedFromNetwork) {
	const void* only = stack.size() == 1 ? stack.front().get() : nullptr;
	if (const char* why = loads.refusal(only, pendingPush || pendingReset || pendingPop, token)) {
		LOG("installCatalog refused: %s", why);
		return false;
	}
	c.followView(catalog_);
	catalog_ = std::move(c);
	applyBrowseFilter(); // a new catalog starts unfiltered
	loads.accepted(SDL_GetTicks(), fetchedFromNetwork);
	fresh_->setGeneration(loads.generation()); // facts jobs stored before this point belong to the replaced catalog (pollFreshApps drops them)
	LOG("installCatalog accepted, generation %u: %d apps%s", loads.generation(), (int)catalog_.apps.size(),
	    fetchedFromNetwork ? "" : " (not a network fetch)");
	if (!opts.staleMd5.empty()) {
#if OPENSHOP_INSTALLER_TESTHOOKS
		// DEBUGTOOLS: pretend this app's data is out of date (a first digit that cannot match); the install job's refresh heals it.
		const size_t colon = opts.staleMd5.find(':');
		const std::string staleSlug = opts.staleMd5.substr(0, colon);
		const std::string staleVersion = colon == std::string::npos ? std::string() : opts.staleMd5.substr(colon + 1);
		for (AppEntry& a : catalog_.apps)
			if (a.slug == staleSlug && !a.archiveMd5.empty()) {
				a.archiveMd5[0] = a.archiveMd5[0] == '0' ? '1' : '0';
				LOG("Dev stalemd5: %s now carries the out-of-date md5 %s in memory", a.slug.c_str(), a.archiveMd5.c_str());
				if (!staleVersion.empty()) {
					LOG("Dev stalemd5: %s now carries the out-of-date version %s in memory (was %s)", a.slug.c_str(), staleVersion.c_str(), a.version.c_str());
					a.version = staleVersion;
				}
			}
#else
		LOG("Dev options: stalemd5=%s only works in the DEBUGTOOLS build (./dev builds it by itself); ignored", opts.staleMd5.c_str());
#endif
	}
	devInstallTick();
	devToastTick();
	return true;
}

// Dev trigger (install=<slug> in devstart, OPENSHOP_DEV_INSTALL on PC): once, when the first catalog is in, queue an Install job
// for that app the way the UI will. Works the same in Dolphin (devstart) and on the PC.
void App::devInstallTick() {
	if (devInstallDone_ || opts.installSlug.empty()) return;
	devInstallPending_ = true; // runs from indexTick() once the installed-apps scan has answered, so an installed app is UPDATED (Increment 11)
}

void App::devInstallRun() {
	if (!devInstallPending_ || index_.state() == install::InstalledIndex::State::Scanning) return;
#ifdef OPENSHOP_DEBUGTOOLS
	// A question raised during the fade to Home is dropped by the screen reset: wait for the transition (DEBUGTOOLS only; a release build queues as it always did).
	if (fadeDir != 0 || pendingReset || menu_.visible()) return; // a question would also wait for the HOME menu to close
#endif
	// DEBUGTOOLS builds only (Increment 19 review): "install=a,b" queues a, then b one frame later, so b is queued while a's install is still in line: the index does not know a
	// yet, so b gets no question before queueing and the JOB finds a's folder at job time (the replace question of the job itself). A release build takes one slug.
	if (!devInstallListed_) {
		devInstallListed_ = true;
#ifdef OPENSHOP_DEBUGTOOLS
		for (size_t pos = 0; pos <= opts.installSlug.size();) {
			size_t comma = opts.installSlug.find(',', pos);
			if (comma == std::string::npos) comma = opts.installSlug.size();
			if (comma > pos) devInstallQueue_.push_back(opts.installSlug.substr(pos, comma - pos));
			pos = comma + 1;
		}
#else
		devInstallQueue_.push_back(opts.installSlug);
#endif
	}
	if (devInstallQueue_.empty()) {
		devInstallPending_ = false;
		devInstallDone_ = true;
		return;
	}
	const std::string slug = devInstallQueue_.front();
	devInstallQueue_.erase(devInstallQueue_.begin());
	if (devInstallQueue_.empty()) {
		devInstallPending_ = false;
		devInstallDone_ = true;
	}
	if (!isValidSlug(slug)) {
		LOG("Dev install: '%s' is not a valid app slug, ignored", slug.c_str());
		return;
	}
	const AppEntry* app = catalog_.find(slug);
	if (!app) {
		LOG("Dev install: no app '%s' in the catalog (%d apps), nothing queued", slug.c_str(), (int)catalog_.apps.size());
		return;
	}
	const install::InstalledApp* have = index_.find(app->slug);
	LOG("Dev install: queueing %s as %s%s", slug.c_str(), have ? "an UPDATE (the apps device has it)" : "an install", opts.testBadMd5 ? " with a wrong expected MD5 (badmd5=1)" : "");
	std::string why;
	const bool ok = have ? queueUpdate(*app, &why, opts.testBadMd5) : queueInstall(*app, &why, opts.testBadMd5);
	if (!ok) LOG("Dev install: %s was refused: %s", slug.c_str(), why.c_str());
}

// Dev trigger (devtoast= / --devtoast): when the first catalog is in, the listed toasts are fed to the model ONE AT A TIME (each when
// the previous one is gone, so a long list is not collapsed into a summary): installed, updated, deleted, failed, notice; each may
// carry a name after a colon ("installed:Some_Long_Name", underscores read as spaces); summary<N> = a collapsed "N apps installed"
// summary, summaryfail<N> = "N apps couldn't be installed", mixed = "3 finished, 1 failed", longname = an install with a very long name.
// No job runs. Delete jobs only exist from Increment 12, so this is how the "deleted" toast is seen until then.
void App::devToastTick() {
	if (devToastDone_ || opts.devToast.empty()) return;
	devToastDone_ = true;
	size_t pos = 0;
	while (pos <= opts.devToast.size()) {
		size_t comma = opts.devToast.find(',', pos);
		if (comma == std::string::npos) comma = opts.devToast.size();
		if (comma > pos) devToastItems_.push_back(opts.devToast.substr(pos, comma - pos));
		pos = comma + 1;
	}
	LOG("Dev toast: %zu toast(s) queued: '%s'", devToastItems_.size(), opts.devToast.c_str());
}

void App::devToastFeed() {
	if (devToastItems_.empty() || !toasts_.idle()) return;
	const std::string item = devToastItems_.front();
	devToastItems_.pop_front();
	std::string kind = item, name;
	if (size_t c = item.find(':'); c != std::string::npos) { kind = item.substr(0, c); name = item.substr(c + 1); }
	for (char& ch : name) if (ch == '_') ch = ' ';
	std::string slug;
	for (char ch : name) if (ch != ' ') slug += (char)std::tolower((unsigned char)ch);
	const std::string dev = install::deviceId(appsDevice());
	using install::JobKind;
	auto result = [&](JobKind k, bool failed, const char* nm, const char* ver, const char* dir) {
		return toasts::resultToast(k, failed, name.empty() ? nm : name, ver, dev, slug.empty() ? dir : slug, slug.empty() ? dir : slug);
	};
	auto summary = [&](int n, bool failed) {
		std::deque<toasts::Toast> d;
		for (int i = 0; i < n; i++) d.push_back(toasts::resultToast(JobKind::Install, failed, "App", "", dev, "app", "app"));
		return toasts::summarize(d);
	};
	if (kind == "notice") toasts_.push(toasts::noticeToast(name.empty() ? std::string(tr("notice.no_usb")) : name, trc("notice.showing_sd")));
	else if (kind == "installed") toasts_.push(result(JobKind::Install, false, "Snes9x GX", "", "snes9xgx"));
	else if (kind == "updated") toasts_.push(result(JobKind::Update, false, "CavEX", "0.3.0", "cavex"));
	else if (kind == "deleted") toasts_.push(result(JobKind::Delete, false, "WiiMC", "", "wiimc"));
	else if (kind == "failed") toasts_.push(result(JobKind::Install, true, "Flapwii Bird", "", "flapwiibird"));
	else if (kind == "longname")
		toasts_.push(toasts::resultToast(JobKind::Install, false, "The Extraordinarily Long Homebrew Application Name That Cannot Possibly Fit In A Toast", "", dev, "long", "long"));
	else if (kind == "mixed") {
		std::deque<toasts::Toast> d;
		for (int i = 0; i < 3; i++) d.push_back(toasts::resultToast(JobKind::Install, false, "App", "", dev, "app", "app"));
		d.push_back(toasts::resultToast(JobKind::Install, true, "App", "", dev, "app", "app"));
		toasts_.push(toasts::summarize(d));
	} else if (kind.rfind("summaryfail", 0) == 0 || kind.rfind("summary", 0) == 0) {
		const bool f = kind.rfind("summaryfail", 0) == 0;
		const std::string num = kind.substr(f ? 11 : 7);
		const int n = num.empty() ? 5 : std::clamp(std::atoi(num.c_str()), 2, 99);
		toasts_.push(summary(n, f));
	} else LOG("Dev toast: unknown kind '%s' (installed, updated, deleted, failed, notice, summary<N>, summaryfail<N>, mixed, longname)", kind.c_str());
}

// Once per frame, after Jobs::update(): the snapshot's history is newest first; announce the results this session has not announced yet,
// oldest first. Only Done and Failed user jobs are in the history (a cancelled job leaves none, an internal one never), so a
// cancellation makes no toast and no sound. Reads the snapshot only: no cell, no lock.
void App::pollJobToasts() {
	// While the Downloads screen is on top it lists every result itself: they are marked as announced, with no toast and no sound (review M3).
	const bool onDownloads = !stack.empty() && stack.back()->isDownloads();
	for (install::JobId id : toasts::feedJobResults(toasts_, jobs_.snapshot(), onDownloads, install::deviceId(appsDevice())))
		LOG("Toast: job %u announced", (unsigned)id);
}

// The apps-device fallback notice (Increment 2b's fallback, user decision 2026-11-25): one info toast on the first Home frame, never
// repeated in the session, no sound.
void App::homeShown() {
	if (fallbackToastDone_) return;
	fallbackToastDone_ = true;
	switch (appsDeviceFallback()) {
	case install::Fallback::UsbMissing: toasts_.push(toasts::noticeToast(trc("notice.no_usb"), trc("notice.showing_sd"))); break;
	case install::Fallback::NoSd: toasts_.push(toasts::noticeToast(trc("notice.no_sd"), trc("notice.showing_usb"))); break;
	case install::Fallback::None: break;
	}
}

bool App::queueInstall(const AppEntry& app, std::string* why, bool devBadMd5) { return queueInstallImpl(app, 0, why, devBadMd5); }

bool App::queueUpdate(const AppEntry& app, std::string* why, bool devBadMd5) {
	return queueInstallImpl(app, 0, why, devBadMd5, 0, install::JobKind::Update);
}

bool App::retryInstall(install::JobId failedId, const AppEntry& app, std::string* why, bool devBadMd5, install::JobKind kind) {
	// A second job of the same app in the line would only fail or duplicate (review L4): the Failed row stays and says so.
	if (install::retryAlreadyInLine(jobs_.snapshot(), kind, app.slug, {})) {
		LOG("install: retry of %s refused: it is already in line", app.slug.c_str());
		if (why) *why = tr("app.already_in_line");
		return false;
	}
	return queueInstallImpl(app, failedId, why, devBadMd5, 0, kind);
}

// How long a job-question dialog ignores Confirm and pointer clicks after its first drawn frame (Dialog::armDelayMs); Delete's dialogs use it too.
static constexpr uint32_t kConfirmArmMs = 250;

bool App::queueInstallImpl(const AppEntry& app, install::JobId retryOf, std::string* why, bool devBadMd5, uint32_t confirmedFlags,
                           install::JobKind kind, const std::vector<std::string>& confirmedReplace, bool batch) {
	const bool isUpdate = kind == install::JobKind::Update;
	auto refuse = [&](const std::string& msg) {
		LOG("install: %s not queued: %s", app.slug.c_str(), msg.c_str());
		if (why) *why = msg;
		return false;
	};
	if (!jobs_.running()) return refuse(install::installErrorText(install::InstallError::Unavailable));
	install::JobSpec spec = install::makeInstallSpec(app, appsRoot(), install::deviceId(appsDevice()), devBadMd5);
	spec.checkMd5 = settings_.checkDownloads; // the job keeps the value it was queued with (M4 28a)
	const install::PreflightResult pf = install::queueTimeCheck(spec, appsDevice(), SDL_GetTicks());
	if (!pf.ok()) return refuse(pf.message);
	// (Increment 10) The flags that need a confirmation (WRITES_TO_NAND, DEPRECATED) are asked about in ONE dialog before anything is
	// queued, on every path (Download, Try again, the dev install= hook). Only values are captured: the app is looked up again by slug.
	if (const uint32_t need = install::confirmFlags(app, platform::console()) & ~confirmedFlags) {
		if (dialog) return refuse(std::string(tr("app.another_question")));
		const install::ConfirmText t = install::flagConfirmText(need, app.name, appsDevice(), isUpdate, platform::console());
		Dialog d;
		d.title = t.title;
		d.message = t.message;
		d.warning = t.warning;
		d.warningFirst = true;
		d.footnote = t.footnote;
		d.buttons = {trc("button.cancel"), t.confirmLabel};
		d.cancelIndex = 0;   // B cancels
		d.focusIndex = 0;    // Cancel is focused, the answer a stray A press gives
		d.primaryIndex = 1;
		d.pausesMusic = false;
		const std::string slug = app.slug, name = app.name;
		const uint32_t flags = need | confirmedFlags;
		const install::Device shownDevice = appsDevice(); // the "Installs to: ..." line this dialog shows
		LOG("install: %s needs a confirmation first (flags %u)", slug.c_str(), (unsigned)flags);
		d.onChoose = [this, slug, name, retryOf, devBadMd5, flags, confirmedFlags, shownDevice, kind](int i) {
			if (i != 1) {
				LOG("install: %s was not confirmed", slug.c_str());
				return;
			}
			const AppEntry* a = catalog_.find(slug);
			std::string why2;
			if (!a) why2 = tr("app.not_in_catalog");
			else if (appsDevice() != shownDevice) {
				// "Show apps on" changed while the dialog was open: what the user agreed to named another device. Ask again with the new one
				// (or, if that is refused now, say why), never queue on a device the dialog did not show.
				LOG("install: %s: the apps device changed while the question was open; asking again", slug.c_str());
				if (queueInstallImpl(*a, retryOf, &why2, devBadMd5, confirmedFlags, kind)) return;
			} else if (queueInstallImpl(*a, retryOf, &why2, devBadMd5, flags, kind)) return;
			Dialog n;
			n.title = trf(kind == install::JobKind::Update ? "app.cant_update_named" : "app.cant_download_named", {name});
			n.message = why2;
			n.primaryIndex = 0;
			showDialog(std::move(n));
		};
		showDialog(std::move(d));
		return true;
	}
	// (Increment 19) An installed app's record owns a folder this app needs: ask first, ONE dialog PER old app, one after the other (Cancel focused, "1 of 2" in the
	// footnote). Replace on the last one queues the job with all those apps named in JobSpec::replaces; Cancel on any stops asking and queues nothing. The job removes them
	// completely, but only after this app has been downloaded and checked, and it re-checks the card itself.
	{
		const auto nameOfApp = [this](const install::InstalledApp& a) {
			const AppEntry* ca = a.slug.empty() ? nullptr : catalog_.find(a.slug);
			return ca ? ca->name : a.name;
		};
		const std::vector<std::string> wanted = install::replaceWantedDirs(app.subdirectories, app.slug);
		// An app that only keeps a file in (or names by a short alias) a folder this app needs does not own it and is never replaced: refuse, nothing is asked.
		const std::vector<install::ReplaceOwner> fileOnly = install::replaceFileOnlyOf(index_, app.slug, wanted, nameOfApp);
		if (!fileOnly.empty()) return refuse(install::replaceFileOnlyText(fileOnly, install::deviceId(appsDevice())));
		const std::vector<install::ReplaceOwner> owners = install::replaceOwnersOf(index_, app.slug, wanted, nameOfApp);
		const install::ReplaceStep step = install::nextReplaceStep(app.name, owners, confirmedReplace, appsDevice(), install::deviceId(appsDevice()));
		const size_t next = step.next;
		if (step.action != install::ReplaceStep::Action::Proceed) {
			if (batch) return refuse(install::replaceSkipText(owners)); // Update all never replaces an app without asking
			if (dialog) return refuse(std::string(tr("app.another_question")));
			if (step.action == install::ReplaceStep::Action::TooLong) return refuse(install::replaceTooLongText()); // never shown trimmed
			const install::ConfirmText& t = step.text;
			Dialog d;
			d.title = t.title;
			d.message = t.message;
			d.footnote = t.footnote;
			d.buttons = {trc("button.cancel"), t.confirmLabel};
			d.cancelIndex = 0;   // B cancels
			d.focusIndex = 0;    // Cancel is focused: a stray A press removes nothing
			d.primaryIndex = 1;
			d.maxBodyLines = install::kReplaceBodyLines;
			d.bodyPt = textsize::pt(Role::Body);
			d.normalSize = !install::replaceShownLarge(t);
			d.noTrim = true;     // checked above: it fits, and it is never cut
			d.pausesMusic = false;
			d.armDelayMs = kConfirmArmMs; // the press that opened the dialog must not answer it
			const std::string slug = app.slug, name = app.name;
			std::vector<std::string> agreedSlugs = confirmedReplace;
			agreedSlugs.push_back(owners[next].slug);
			const install::Device shownDevice = appsDevice();
			LOG("install: %s needs the folder of installed app %zu of %zu; asking whether to replace it", slug.c_str(), next + 1, owners.size());
			d.onChoose = [this, slug, name, retryOf, devBadMd5, confirmedFlags, shownDevice, kind, agreedSlugs](int i) {
				if (i != 1) {
					LOG("install: %s: replacing was not confirmed; nothing more is asked", slug.c_str());
					return;
				}
				const AppEntry* a = catalog_.find(slug);
				std::string why2;
				if (!a) why2 = tr("app.not_in_catalog");
				else if (appsDevice() != shownDevice) why2 = tr("app.device_changed_download");
				else if (queueInstallImpl(*a, retryOf, &why2, devBadMd5, confirmedFlags, kind, agreedSlugs)) return; // asks about the next app, or queues; asks again when the owners are not the ones shown
				Dialog n;
				n.title = trf(kind == install::JobKind::Update ? "app.cant_update_named" : "app.cant_download_named", {name});
				n.message = why2;
				n.primaryIndex = 0;
				showDialog(std::move(n));
			};
			showDialog(std::move(d));
			return true;
		}
		for (const install::ReplaceOwner& o : owners) spec.replaces.push_back({o.slug, o.name});
		// What the apps on the card, and the ones still in line, are called: for the question the job itself may ask about an app found only at job time.
		for (const install::InstalledApp& a : index_.apps()) {
			if (!a.hasManifest()) continue;
			const AppEntry* ca = catalog_.find(a.manifestSlug);
			const std::string nm = ca ? ca->name : a.name;
			if (!nm.empty()) spec.names.push_back({a.manifestSlug, nm});
		}
		for (const install::JobView& v : jobs_.snapshot().line)
			if (!v.internal && !v.slug.empty() && !v.name.empty()) spec.names.push_back({v.slug, v.name});
	}
	spec.confirmedFlags = confirmedFlags;
	install::JobId id = retryOf ? jobs_.retry(retryOf, spec) : 0;
	if (!id) id = jobs_.add(kind, spec);
	if (!id) return refuse(install::installErrorText(install::InstallError::Unavailable)); // add() returns 0 when the job system is not running
	return true;
}

// Delete's scope dialog (the destructive "Everything in the app's folder" is one stacked button away from the safe default) waits longer, and ignores pointer clicks until the
// pointer has moved (Increment 12 review M1): a click or a held A from the first dialog can no longer land on it. Its buttons also have ids of their own (Dialog::idBase).
static constexpr uint32_t kScopeArmMs = install::kScopeArmMs;
static constexpr uint32_t kScopeIdBase = 100;

// ---- Delete (Increment 12) ---------------------------------------------------------------------------------------------------------------------------

namespace {
void showNotice(App& app, std::string title, std::string message) {
	Dialog n;
	n.title = std::move(title);
	n.message = std::move(message);
	n.primaryIndex = 0;
	app.showDialog(std::move(n));
}
} // namespace

// Queues the Delete job from copied values, after the dialogs. The card is not touched here; the job re-reads everything.
bool App::queueDeleteJob(const std::string& slug, const std::string& name, const std::string& dir, install::DeleteScope scope, bool whole,
                         const std::vector<std::string>& everythingDirs, install::Device shown, std::string* why, install::JobId replaces) {
	auto refuse = [&](install::DeleteError e) {
		const std::string msg = install::deleteErrorText(e, appsDevice());
		LOG("delete: %s not queued: %s", slug.empty() ? dir.c_str() : slug.c_str(), msg.c_str());
		if (why) *why = msg;
		return false;
	};
	if (!jobs_.running() || !hasAppsDevice()) return refuse(install::DeleteError::Unavailable);
	if (appsDevice() != shown) return refuse(install::DeleteError::RecordChanged); // "Show apps on" changed while a question was open
	const install::InstalledApp* ia = slug.empty() ? index_.findByDir(dir) : index_.find(slug);
	if (!ia) return refuse(install::DeleteError::NotInstalled);
	if (install::deleteInLine(jobs_.snapshot(), ia->hasManifest() ? ia->manifestSlug : slug, ia->dir) || (!slug.empty() && install::deleteInLine(jobs_.snapshot(), slug, {})))
		return refuse(install::DeleteError::AlreadyDeleting); // a second Delete of the same app or folder would race the first one (review 2026-12-05 M1)
	install::JobSpec spec;
	// The record is found by ITS slug: for an app OpenShop installed that is the manifest's (also for one that has left the catalog, whose `slug` is empty).
	spec.slug = ia->hasManifest() ? ia->manifestSlug : slug;
	spec.name = name.empty() ? (ia->name.empty() ? ia->dir : ia->name) : name;
	spec.version = ia->version;
	spec.targetRoot = appsRoot();
	spec.device = install::deviceId(appsDevice());
	spec.deleteScope = scope;
	spec.deleteDir = ia->dir;
	spec.deleteWhole = whole;
	if (scope == install::DeleteScope::Everything) spec.deleteEverythingDirs = everythingDirs; // exactly the folders the dialog offered it for (review M3)
	// Downloads' Retry: the Failed entry it replaces leaves the history, but only once the new job is queued (a refused add keeps it).
	const install::JobId id = jobs_.addReplacing(install::JobKind::Delete, spec, replaces);
	if (!id) return refuse(install::DeleteError::Unavailable);
	LOG("delete: queued job %u for %s (%s, folder %s)", (unsigned)id, spec.slug.empty() ? ia->dir.c_str() : spec.slug.c_str(),
	    whole ? "the whole folder, as confirmed" : scope == install::DeleteScope::Everything ? "everything in the app's folder" : "only what OpenShop installed",
	    ia->dir.c_str());
	return true;
}

install::DeleteDamage App::deleteDamage() const {
	install::DeleteDamage d;
	d.records = index_.unreadableRecords();
	d.listing = index_.recordsListFailed();
	d.tooMany = index_.recordsTruncated();
	d.journal = index_.journalUnreadable();
	return d;
}

bool App::requestDelete(const DeleteTarget& t, std::string* why) {
	const std::string shownName = glyphtext::stripReserved(t.name.empty() ? t.dir : t.name);
	auto refuse = [&](install::DeleteError e, bool dlg = true) {
		const std::string msg = install::deleteErrorText(e, appsDevice(), e == install::DeleteError::RecordsUnreadable ? deleteDamage() : install::DeleteDamage());
		LOG("delete: %s not started: %s", t.slug.empty() ? t.dir.c_str() : t.slug.c_str(), msg.c_str());
		if (why) *why = msg;
		if (dlg && !dialog) showNotice(*this, trf("app.cant_delete_named", {install::shownName(shownName)}), msg);
		return false;
	};
	if (dialog) return refuse(install::DeleteError::Busy, false);
	if (t.replaces && install::retryAlreadyInLine(jobs_.snapshot(), install::JobKind::Delete, t.slug, t.dir)) { // a Retry of a Failed row (review L4)
		LOG("delete: retry of %s refused: it is already in line", t.slug.empty() ? t.dir.c_str() : t.slug.c_str());
		if (why) *why = tr("app.already_in_line");
		showNotice(*this, trf("app.cant_delete_named", {install::shownName(shownName)}), std::string(tr("app.already_in_line")));
		return false;
	}
	if (!jobs_.running() || !hasAppsDevice()) return refuse(install::DeleteError::Unavailable);
	if (!index_.ready()) return refuse(install::DeleteError::NotReady);
	const install::InstalledApp* ia = t.slug.empty() ? index_.findByDir(t.dir) : index_.find(t.slug);
	if (!ia) return refuse(install::DeleteError::NotInstalled);
	if (install::deleteInLine(jobs_.snapshot(), ia->hasManifest() ? ia->manifestSlug : t.slug, ia->dir) || (!t.slug.empty() && install::deleteInLine(jobs_.snapshot(), t.slug, {})))
		return refuse(install::DeleteError::AlreadyDeleting);
	// While something the ownership of files depends on is damaged (an unreadable record, the records folder cannot be listed, too many records, or an install
	// journal that cannot be read), what other apps share is unknown. The one delete that is still offered (user decisions 2026-12-02, D1 and the second one) is the
	// whole-folder delete of the app's OWN folder, apps/<name of the app> as it is on the device, with the whole-folder warning and the damage named. The job
	// re-checks all of it on the card.
	const bool damagedMode = !index_.recordsReadable();
	if (damagedMode) {
		const bool ownFolder = !t.slug.empty() && install::foldKey(ia->dir) == install::foldKey(t.slug);
		if (!ownFolder) return refuse(install::DeleteError::RecordsUnreadable);
	} else if (ia->hasManifest() && !ia->facts.known) {
		refreshWanted_ = true; // the quiet re-scan describes it
		return refuse(install::DeleteError::NotReady);
	}
	install::DeleteDialogInput in;
	in.appName = shownName;
	in.deviceIdText = install::deviceId(appsDevice());
	in.device = appsDevice();
	in.hasManifest = ia->hasManifest() && !damagedMode;
	in.leftover = ia->leftover;
	in.inCatalog = t.inCatalog;
	in.sizeText = t.sizeText;
	in.notInCatalogFolder = !t.inCatalog && t.slug.empty() && !ia->hasManifest() && !ia->leftover; // My apps' "Not in catalog" row: "Delete folder?"
	if (in.notInCatalogFolder) in.versionText = install::versionLabel(ia->version);
	if (damagedMode) {
		const install::DeleteDamage dm = deleteDamage();
		in.unreadableRecords = dm.records;
		in.listingFailed = dm.listing;
		in.tooManyRecords = dm.tooMany;
		in.journalUnreadable = dm.journal;
		in.leavesElsewhere = ia->hasManifest() && ia->facts.leavesElsewhere;
		in.dirs = {ia->dir}; // the folder as it is on the device (not the slug)
	}
	if (in.hasManifest) {
		in.dirs = ia->facts.dirs;
		in.everythingDirs = ia->facts.everythingDirs;
		in.outsideFiles = ia->facts.outsideFiles;
	}
	if (in.dirs.empty()) in.dirs = {ia->dir};
	const install::DeleteConfirmText ct = install::deleteConfirmText(in);
	Dialog d;
	d.title = ct.title;
	d.lead = ct.lead;
	d.message = ct.message;
	d.buttons = {trc("button.cancel"), ct.confirmLabel};
	d.cancelIndex = 0;     // B cancels
	d.focusIndex = 0;      // Cancel is focused: a stray A press never deletes
	d.destructiveIndex = 1;
	d.maxBodyLines = 10;
	d.armDelayMs = kConfirmArmMs; // the press that opened the dialog must not answer it
	const std::string slug = t.slug, name = shownName, dir = ia->dir;
	const install::JobId replaces = t.replaces;
	const install::Device shown = appsDevice();
	const bool whole = !in.hasManifest;
	const bool offerEverything = in.hasManifest && !in.everythingDirs.empty();
	d.onChoose = [this, slug, name, dir, shown, whole, offerEverything, in, replaces](int i) {
		if (i != 1) {
			LOG("delete: %s was not confirmed", name.c_str());
			deleteCancelled_ = true;
			return;
		}
		std::string why2;
		if (!offerEverything) {
			if (!queueDeleteJob(slug, name, dir, install::DeleteScope::OnlyInstalled, whole, {}, shown, &why2, replaces)) {
				showNotice(*this, trf("app.cant_delete_named", {install::shownName(name)}), why2);
				return;
			}
			return;
		}
		// Dialog 2: how much (user decision 2026-11-25). "Only what OpenShop installed" is the default and is focused.
		const install::DeleteScopeText st = install::deleteScopeText(in);
		Dialog s2;
		s2.title = st.title;
		s2.message = st.message;
		s2.buttons = {st.onlyLabel, st.everythingLabel, st.cancelLabel};
		s2.stacked = true;
		s2.primaryIndex = 0;
		s2.focusIndex = 0;
		s2.destructiveIndex = 1;
		s2.cancelIndex = 2;
		s2.maxBodyLines = 8;
		s2.armDelayMs = kScopeArmMs;
		s2.needPointerMove = true;  // review M1
		s2.idBase = kScopeIdBase;
		const std::vector<std::string> offered = in.everythingDirs; // the folders this dialog names: all "Everything" may ever touch
		s2.onChoose = [this, slug, name, dir, shown, offered, replaces](int j) {
			if (j != 0 && j != 1) {
				LOG("delete: %s: the scope question was cancelled", name.c_str());
				deleteCancelled_ = true;
				return;
			}
			std::string why3;
			if (!queueDeleteJob(slug, name, dir, j == 1 ? install::DeleteScope::Everything : install::DeleteScope::OnlyInstalled, false, offered, shown, &why3, replaces))
				showNotice(*this, trf("app.cant_delete_named", {install::shownName(name)}), why3);
		};
		showDialog(std::move(s2));
	};
	LOG("delete: asking about %s (%s, %zu folder(s), %d file(s) outside apps/%s)", name.c_str(),
	    damagedMode ? "something can't be read (records, their folder or an install journal): whole folder only" : in.hasManifest ? "has a record" : in.leftover ? "leftover: whole folder" : "no record: whole folder", in.dirs.size(),
	    in.outsideFiles, offerEverything ? ", scope question follows" : "");
	showDialog(std::move(d));
	return true;
}

// ---- Update all (Increment 14a) ----------------------------------------------------------------------------------------------------------------------

bool App::queueUpdateAll(const std::vector<std::string>& slugs) {
	if (dialog) return false; // the button sits under a dialog; a second question would hide the first
	if (!jobs_.running() || !hasAppsDevice()) {
		showNotice(*this, trc("app.cant_update"), install::installErrorText(hasAppsDevice() ? install::InstallError::Unavailable : install::InstallError::NoAppsDevice));
		return true;
	}
	const install::JobSnapshot& snap = jobs_.snapshot();
	std::vector<BatchItem> items;
	std::vector<install::FlaggedApp> flagged;
	std::vector<install::UpdateFailure> failed;
	for (const std::string& slug : slugs) {
		const AppEntry* a = catalog_.find(slug);
		const install::InstalledApp* ia = a ? index_.find(a->slug) : nullptr;
		// Skipped without a word: not an update any more (installed since, deleted, a Refresh changed the version), not installable, or the card's ownership
		// is unknown (`updatable` covers the last two), or already in line (never queued twice).
		if (!a || !ia || !ia->updatable || ia->leftover) {
			LOG("update all: %s skipped (not an update to offer now)", slug.c_str());
			continue;
		}
		if (install::retryAlreadyInLine(snap, install::JobKind::Update, a->slug, {}) || install::retryAlreadyInLine(snap, install::JobKind::Delete, a->slug, {})) {
			LOG("update all: %s skipped (already in line)", slug.c_str());
			continue;
		}
		install::JobSpec spec = install::makeInstallSpec(*a, appsRoot(), install::deviceId(appsDevice()), opts.testBadMd5);
		const install::PreflightResult pf = install::queueTimeCheck(spec, appsDevice(), SDL_GetTicks());
		if (!pf.ok()) {
			failed.push_back({a->name, pf.message});
			continue;
		}
		const uint32_t need = install::confirmFlags(*a, platform::console());
		items.push_back({a->slug, need});
		if (need) flagged.push_back({a->name, need});
	}
	LOG("update all: %zu app(s) asked for, %zu to queue, %zu need a confirmation, %zu refused", slugs.size(), items.size(), flagged.size(), failed.size());
	if (flagged.empty()) {
		runUpdateAll(items, std::move(failed), appsDevice(), true);
		return true;
	}
	// ONE question for the whole batch, before anything is queued. Cancel (the focused button, and B) queues nothing, not even the unflagged apps.
	const install::ConfirmText t = install::updateAllConfirmText((int)items.size(), flagged, appsDevice(), platform::console());
	Dialog d;
	d.title = t.title;
	d.message = t.message;
	d.warning = t.warning;
	d.warningFirst = true;
	d.footnote = t.footnote;
	d.buttons = {trc("button.cancel"), t.confirmLabel};
	d.cancelIndex = 0;
	d.focusIndex = 0;
	d.primaryIndex = 1;
	d.maxBodyLines = 10;
	d.armDelayMs = kConfirmArmMs; // the press that opened the dialog must not answer it
	const install::Device shown = appsDevice();
	d.onChoose = [this, items, failed, shown](int i) {
		runUpdateAll(items, failed, shown, i == 1);
	};
	showDialog(std::move(d));
	return true;
}

// Queues the batch through queueInstallImpl (the path of a single Update), in order. `items` carry the flags the user saw: they are confirmed as shown. What to do with each
// target NOW is install::planUpdateAll's decision (pure, tested): Cancel and a changed apps device queue nothing; a target that is no longer an update, is in line, has gained
// a flag or has left the catalog is not queued. Every refusal and skip is collected into ONE notice.
void App::runUpdateAll(const std::vector<BatchItem>& items, std::vector<install::UpdateFailure> failed, install::Device shown, bool confirmed) {
	std::vector<install::BatchEntry> entries;
	for (const BatchItem& it : items) entries.push_back({it.slug, it.flags});
	const install::JobSnapshot& snap = jobs_.snapshot();
	const install::BatchPlan plan = install::planUpdateAll(confirmed, appsDevice() != shown, entries, [&](const std::string& slug) {
		install::BatchNow n;
		const AppEntry* a = catalog_.find(slug);
		if (!a) return n;
		const install::InstalledApp* ia = index_.find(a->slug);
		n.inCatalog = true;
		n.name = a->name;
		n.updatable = ia && ia->updatable;
		n.leftover = ia && ia->leftover;
		n.inLine = install::retryAlreadyInLine(snap, install::JobKind::Update, a->slug, {}) || install::retryAlreadyInLine(snap, install::JobKind::Delete, a->slug, {});
		n.flags = install::confirmFlags(*a, platform::console());
		return n;
	});
	if (plan.outcome == install::BatchOutcome::Cancelled) {
		LOG("update all: not confirmed, nothing queued");
		return;
	}
	if (plan.outcome == install::BatchOutcome::DeviceChanged) { // "Show apps on" changed while the question was open: what the user agreed to named another device
		LOG("update all: the apps device changed while the question was open; nothing queued");
		showNotice(*this, trc("app.cant_update"), trc("app.device_changed_update_all"));
		return;
	}
	int queued = 0;
	for (const install::BatchStep& st : plan.steps) {
		if (st.verdict == install::BatchVerdict::Duplicate) continue;
		if (st.verdict != install::BatchVerdict::Queue) {
			LOG("update all: %s not queued (verdict %d)", st.slug.c_str(), (int)st.verdict);
			failed.push_back({st.name, install::batchVerdictReason(st.verdict)});
			continue;
		}
		const AppEntry* a = catalog_.find(st.slug);
		uint32_t flags = 0;
		for (const BatchItem& it : items)
			if (it.slug == st.slug) flags = it.flags;
		std::string why;
		if (a && queueInstallImpl(*a, 0, &why, opts.testBadMd5, flags, install::JobKind::Update, {}, true)) queued++;
		else failed.push_back({st.name, a ? why : install::batchVerdictReason(install::BatchVerdict::Gone)});
	}
	LOG("update all: %d job(s) queued, %zu refused", queued, failed.size());
	if (!failed.empty() && !dialog) showNotice(*this, install::updateAllFailureTitle(failed.size()), install::updateAllFailureText(failed));
}

// Dev trigger (updateall=1, DEBUGTOOLS builds only): presses My apps' "Update all" without clicking. The targets are what the button would count (the Updates rows
// with no job in line), and they go through the same App::queueUpdateAll, so the combined question still appears when flagged apps are among them.
void App::devUpdateAllRun() {
	if (devUpdateAllDone_ || !opts.updateAll || !index_.ready() || refsGeneration_ == 0) return;
#if OPENSHOP_INSTALLER_TESTHOOKS
	if (dialog || menu_.visible() || !jobs_.running() || !hasAppsDevice()) return; // tried again next frame
	devUpdateAllDone_ = true;
	const install::CatalogLookup lookup = [this](const std::string& slug, install::CatalogInfo& out) {
		const AppEntry* a = catalog_.find(slug);
		if (!a) return false;
		out.name = a->name;
		out.archiveSize = a->archiveSize;
		return true;
	};
	const std::vector<std::string> targets = install::updateAllTargets(install::myAppsRows(install::MyAppsTab::Updates, index_, lookup), jobs_.snapshot());
	LOG("Dev update all: pressing Update all for %zu app(s)", targets.size());
	if (targets.empty()) return;
	(void)queueUpdateAll(targets);
#else
	devUpdateAllDone_ = true;
	LOG("Dev options: updateall only works in the DEBUGTOOLS build; ignored");
#endif
}

// Dev trigger (delete=<slug>[:installed|everything|whole], DEBUGTOOLS builds only): replaces CLICKING through the dialogs, nothing else. Waits for the
// first scan, then queues the job the dialogs would have queued after a yes.
void App::devDeleteRun() {
	if (devDeleteDone_ || opts.deleteSlug.empty() || !index_.ready() || refsGeneration_ == 0) return; // the scan needs no catalog, the matching does
	devDeleteDone_ = true;
#if OPENSHOP_INSTALLER_TESTHOOKS
	std::string slug = opts.deleteSlug, mode = "installed";
	if (const size_t c = slug.find(':'); c != std::string::npos) {
		mode = slug.substr(c + 1);
		slug.resize(c);
	}
	if (mode != "installed" && mode != "everything" && mode != "whole") {
		LOG("Dev delete: scope '%s' is not installed, everything or whole; ignored", mode.c_str());
		return;
	}
	const install::InstalledApp* ia = index_.find(slug);
	if (!ia) ia = index_.findByDir(slug);
	if (!ia) {
		LOG("Dev delete: '%s' is not installed on the apps device (%d apps); nothing queued", slug.c_str(), (int)index_.size());
		return;
	}
	const AppEntry* app = ia->slug.empty() ? nullptr : catalog_.find(ia->slug);
	std::string why;
	LOG("Dev delete: queueing a Delete of %s as '%s'", slug.c_str(), mode.c_str());
	if (!queueDeleteJob(ia->slug, app ? app->name : std::string(), ia->dir, mode == "everything" ? install::DeleteScope::Everything : install::DeleteScope::OnlyInstalled,
	                    mode == "whole", ia->facts.everythingDirs, appsDevice(), &why))
		LOG("Dev delete: refused: %s", why.c_str());
#else
	LOG("Dev options: delete=%s only works in the DEBUGTOOLS build; ignored", opts.deleteSlug.c_str());
#endif
}

// The job the install worker paused after validating the archive (AwaitingConfirmation, Increment 10): the question comes from the
// snapshot's copy of its request, raised only when no transition is running and no other dialog is open, so a resetTo or Refresh that
// drops it makes it come back (the job keeps waiting; nothing is answered by a dropped dialog). The dialog closes by itself when the job
// no longer has an open question (cancelled from elsewhere, the app is shutting down).
void App::pollConfirmation() {
	// A Refresh's LoadingScreen counts as a transition: the question waits for the rebuilt Home instead of stopping the hand-over.
	const bool loading = install::refreshLoadingHolds(stack.size(), stack.empty() ? nullptr : stack.front().get(), loads.recordedScreen());
	// A job's question waits while the HOME menu is up, as it waits behind any dialog.
	const install::ConfirmDecision dec = install::decideConfirmation(jobs_.snapshot(), menu_.holds(dialog.has_value()), dialog ? dialog->ownerJob : 0, fadeDir != 0 || loading);
	switch (dec.action) {
	case install::ConfirmAction::None: return;
	case install::ConfirmAction::Close:
		LOG("Confirm: job %u has no open question any more; closing its dialog", (unsigned)dec.id);
		dialog.reset();
		dialogAnim = 0;
		return;
	case install::ConfirmAction::Raise:
		for (const install::JobView& v : jobs_.snapshot().line)
			if (v.id == dec.id) {
				raiseConfirmDialog(v);
				return;
			}
		return;
	}
}


void App::raiseConfirmDialog(const install::JobView& v) {
	const install::Device dev = install::parseDeviceId(v.device).value_or(appsDevice());
	const install::ConfirmText t = install::folderConfirmText(v.confirm, v.name, dev, v.device.empty() ? std::string(install::deviceId(dev)) : v.device);
	Dialog d;
	d.title = t.title;
	d.message = t.message;
	d.footnote = t.footnote;
	d.buttons = {trc("button.cancel"), t.confirmLabel};
	d.cancelIndex = 0;
	d.focusIndex = 0;
	d.primaryIndex = 1;
	d.maxBodyLines = v.confirm.replaceApps.empty() ? 10 : install::kReplaceBodyLines; // (the replace question is longer)
	if (!v.confirm.replaceApps.empty()) {
		d.bodyPt = textsize::pt(Role::Body); // a smaller body keeps all of it on the screen; the job checked it fits (it refuses before asking when it does not) and it is never trimmed
		d.normalSize = !install::replaceShownLarge(t);
		d.noTrim = true;
	}
	const install::JobId id = v.id;
	d.ownerJob = id;
	d.armDelayMs = kConfirmArmMs; // a press meant for the screen underneath (the Download tap, a late A) must not answer it
	d.onChoose = [this, id](int i) {
		LOG("Confirm: job %u answered %s", (unsigned)id, i == 1 ? "yes" : "no");
		jobs_.answerConfirmation(id, i == 1);
	};
	LOG("Confirm: raising the question of job %u (%zu undeclared folder(s), %zu existing app folder(s), %zu of unsure owner, %zu installed app(s) to replace)", (unsigned)id,
	    v.confirm.undeclared.size(), v.confirm.replaceDirs.size(), v.confirm.unsureDirs.size(), v.confirm.replaceApps.size());
	showDialog(std::move(d));
}

bool App::refreshCatalog() {
	if (!loads.installed()) { LOG("Refresh ignored: no catalog is installed yet"); return false; }
	if (!canChangeScreen()) { LOG("Refresh ignored: a screen change is in progress"); return false; }
	// A job's own question (AwaitingConfirmation) does not block a Refresh: the reset drops the dialog (answering nothing, the job keeps waiting) and
	// pollConfirmation() raises it again once the rebuilt Home is up. Any other dialog (the user's) still refuses it. Only the autorefresh dev hook can
	// reach the exemption: a user's Refresh press is behind the modal question dialog (nothing under it takes the press).
	if (!install::refreshAllowedWithDialog(dialog.has_value(), dialog ? dialog->ownerJob : 0)) { LOG("Refresh ignored: a dialog is open"); return false; }
	LoaderOptions lo = LoaderOptions::from(opts);
	lo.mode = LoaderOptions::Mode::Refresh;
	lo.worker = &worker_;
	lo.cacheDir = platform::dataDir() + "/cache";
	int limit = opts.rateLimitSec >= 0 ? opts.rateLimitSec : kRefreshMinIntervalSec;
	// The fail=refresh dev hook would never fire inside the first minute otherwise; an explicit ratelimit= wins.
	if (opts.failRefresh && opts.rateLimitSec < 0) limit = 0;
	const int64_t since = loads.msSinceFetch(SDL_GetTicks());
	if (refreshRateLimited(since, limit)) {
		lo.reuseCurrent = true;
		LOG("Refresh: last fetch %lld s ago (< %d s), skipping the network", (long long)(since / 1000), limit);
	} else {
		LOG("Refresh: fetching the catalog (generation %u so far)", loads.generation());
	}
	lo.refreshNo = loads.generation(); // the mock catalog's drop/bump knobs count Refreshes by this
	auto screen = makeLoadingScreen(lo);
	const Screen* raw = screen.get();
	if (!resetTo(std::move(screen), false)) return false;
	loads.setPendingScreen(raw);
	if (dialog) LOG("Refresh: the question of job %u is dropped with the screens; it is raised again on the rebuilt Home", (unsigned)dialog->ownerJob);
	{
		const install::JobSnapshot& sn = jobs_.snapshot();
		size_t running = 0, queued = 0;
		for (const install::JobView& v : sn.line)
			if (!v.internal) (v.state == install::JobState::Queued ? queued : running)++;
		LOG("Refresh: starting with %zu running, %zu queued and %zu finished job(s); none of them is touched", running, queued, sn.history.size());
	}
	return true;
}

// Once, after the first catalog is installed: icons of apps that are no longer in it are deleted in the background
// (never after a Refresh, and never with the mock catalog, whose slugs would wipe the real cache).
void App::startIconPrune() {
	iconsPruned_ = true;
	std::set<std::string> keep;
	for (const AppEntry& a : catalog_.apps) keep.insert(a.slug);
	icons_->startPrune(keep);
}

// Dev hook (autorefresh=): once Home alone has been up for autoRefreshMs, press Refresh for the user.
void App::autoRefreshTick() {
	// Home alone, or (autorefreshany=1) any top screen once a catalog is in and the LoadingScreen is gone; the timer restarts whenever the top screen changes.
	// Screens are compared by POINTER only (homeScreen_ is never dereferenced): a new screen at a freed screen's address would look unchanged, which
	// only means the dev hook's timer keeps running one screen longer; the pending*/fadeDir checks below restart it on every real transition anyway.
	const bool settled = loads.installed() && !stack.empty() && stack.back().get() != loads.recordedScreen();
	const bool eligible = settled && (opts.autoRefreshAny || stack.size() == 1);
	if (!eligible || pendingPush || pendingReset || pendingPop || fadeDir != 0) {
		homeSinceMs_ = 0;
		return;
	}
	const uint32_t now = SDL_GetTicks();
	if (!homeSinceMs_ || homeScreen_ != stack.back().get()) {
		homeScreen_ = stack.back().get();
		homeSinceMs_ = now ? now : 1;
		return;
	}
	if (now - homeSinceMs_ < (uint32_t)opts.autoRefreshMs) return;
	LOG("autorefresh: pressing Refresh (generation %u, %zu screen(s) up)", loads.generation(), stack.size());
	// Either way, wait a full interval before the next press: a refused Refresh (a dialog is open, e.g. the
	// "Couldn't refresh" notice nobody can click away in Dolphin) would otherwise retry, and log, every frame.
	refreshCatalog();
	homeSinceMs_ = 0;
}

void App::showDialog(Dialog d) {
	// Every new dialog starts with fresh focus. This matters when one dialog replaces another (e.g. opened from an
	// onChoose/onCancel callback, which runs after the old dialog is reset): the modal depth stays 1, so Ui sees no
	// layer change and would otherwise keep the old dialog's button focused.
	ui.clearFocus();
	dialog = std::move(d);
	dialogAnim = 0;
}

void App::dropDialog() {
	if (!dialog) return;
	std::function<void()> cb;
	if (dialog->kind == Dialog::Kind::Progress) cb = std::move(dialog->onCancel);
	dialog.reset();
	if (cb) cb();
	dialog.reset(); // a callback must not resurrect a dialog across a reset
	dialogAnim = 0;
}

void App::quitPrompt() { exitRequested(quitflow::Source::Home); }

void App::openHomeMenu() {
	if (quit_.pending() || menu_.isOpen()) return;
	batteries_.reset(); // what an earlier opening read is not shown
	loggedBatteries_.fill(-2);
	homemenu::openMenu(menu_, ui.animate);
	LOG("HOME menu: opened");
}

void App::closeHomeMenu() {
	if (!menu_.isOpen()) return;
	homemenu::closeMenu(menu_, ui.animate);
	LOG("HOME menu: closed");
}

void App::homeButton() {
	switch (menu_.press(dialog.has_value(), ui.inputEnabled)) {
	case homemenu::Press::Ignore: break;
	case homemenu::Press::Close: closeHomeMenu(); break;
	case homemenu::Press::Open: openHomeMenu(); break;
	case homemenu::Press::OpenUnlessScreenTakesIt:
		if (!stack.back()->handleHome(*this)) openHomeMenu();
		break;
	}
}

// The Remotes' levels for the strip: read while the menu is open and at no other time, a few times a second, and logged when they change.
void App::pollBatteries() {
	if (!menu_.isOpen() || quit_.pending() || !platform::hasRemoteBatteries()) return;
	int raw[battery::kSlots] = {-1, -1, -1, -1};
	const bool read = batteries_.update(SDL_GetTicks(), [&raw](int i) { return raw[i] = platform::remoteBatteryRaw(i); });
	if (!read || batteries_.slots() == loggedBatteries_) return;
	loggedBatteries_ = batteries_.slots();
	LOG("HOME menu: batteries P1-P4 bars %d %d %d %d (raw %d %d %d %d; -1 = no Remote)", loggedBatteries_[0], loggedBatteries_[1], loggedBatteries_[2],
	    loggedBatteries_[3], raw[0], raw[1], raw[2], raw[3]);
}

void App::drawHomeMenu() {
	if (!menu_.visible()) {
		if (dialog) drawDialog();
		return;
	}
	const battery::Slots* strip = forcedBatteries_ ? &*forcedBatteries_ : platform::hasRemoteBatteries() ? &batteries_.slots() : nullptr;
	ui.pushLayer(); // the dialog over it goes one layer higher still
	const bool exit = homemenu::draw(ui, menu_, strip);
	if (dialog) drawDialog();
	ui.popLayer();
	if (exit) homeMenuExit();
}

void App::homeMenuExit() {
	LOG("HOME menu: Exit");
	quitPrompt();
}

void App::quit() { beginQuit(quitflow::Kind::Quit); }
void App::quitOrAsk() { exitRequested(quitflow::Source::WindowClose); }

void App::openExitMenu() {
	Dialog d;
#ifdef __wii__
	d.title = trf("exit.title_exit", {kAppName});
	d.message = tr("exit.body_wii");
#else
	d.title = trf("exit.title_quit", {kAppName});
	d.message = tr("exit.body_pc");
#endif
	d.buttons = {trc("button.cancel"), platform::exitLabel()};
	d.cancelIndex = 0;
	d.primaryIndex = 1;
	d.pausesMusic = true;
	// A job that started while this menu was open must not be cut without asking: the answer goes through the same door again.
	d.onChoose = [this](int i) {
		if (i != 1) return;
		if (jobsActive()) askStopQuestion();
		else beginQuit(quitflow::Kind::Quit);
	};
	d.quietFocus = true;
	showDialog(std::move(d));
}

// "Downloads are in progress. Stop them and exit?" (Increment 16). Cancel is focused: stopping work is never one stray A press away.
void App::askStopQuestion() {
	bool downloads = false, deletes = false;
	for (const install::JobView& v : jobs_.snapshot().line) {
		if (v.internal) continue;
		(v.kind == install::JobKind::Delete ? deletes : downloads) = true;
	}
	Dialog d;
#ifdef __wii__
	d.title = trf("exit.title_exit", {kAppName});
	d.buttons = {trc("button.cancel"), trc("exit.stop_exit")};
#else
	d.title = trf("exit.title_quit", {kAppName});
	d.buttons = {trc("button.cancel"), trc("exit.stop_quit")};
#endif
	d.message = quitflow::questionText(downloads, deletes);
	d.cancelIndex = 0;
	d.primaryIndex = 1;
	d.focusIndex = 0;
	d.pausesMusic = true;
	d.stopQuestion = true;
	d.quietFocus = true;
	d.onChoose = [this](int i) {
		if (i == 1) beginQuit(quitflow::Kind::Quit);
	};
	showDialog(std::move(d));
}

// The one door every way of leaving goes through (core/QuitFlow.h has the table).
void App::exitRequested(quitflow::Source src) {
	const bool open = dialog && dialog->stopQuestion;
#ifdef __wii__
	constexpr bool isPc = false;
#else
	constexpr bool isPc = true;
#endif
	if (quitflow::secondCloseForcesExit(src, open, isPc) && !quit_.pending()) {
		// PC: a second SIGINT / SIGTERM / window close while the question is open is a "yes" (the commit wait still applies).
		LOG("quit: a second close request while the stop question is open: stopping and exiting");
		beginQuit(quitflow::Kind::Quit);
		return;
	}
	const quitflow::Decision d = quitflow::route(src, jobsActive(), quit_.pending(), open);
	switch (d.route) {
	case quitflow::Route::ExitMenu: openExitMenu(); break;
	case quitflow::Route::StopQuestion: askStopQuestion(); break;
	case quitflow::Route::BeginQuit:
		LOG("quit: %s%s", src == quitflow::Source::Reset ? "Reset" : src == quitflow::Source::Power ? "Power" : "window close",
		    jobsActive() ? " with a job in line: stopping it first" : "");
		beginQuit(d.kind);
		break;
	case quitflow::Route::Ignore: break;
	}
}

void App::beginQuit(quitflow::Kind k) {
	const char* name = k == quitflow::Kind::PowerOff ? "power off" : k == quitflow::Kind::Reset ? "reset" : "exit";
	if (!quit_.begin(k, SDL_GetTicks())) {
		LOG("quit: already leaving; the exit is now: %s", quitflow::Kind::PowerOff == quit_.kind() ? "power off" : quit_.kind() == quitflow::Kind::Reset ? "reset" : "exit");
		return;
	}
	const bool committing = jobs_.committingNow();
	LOG("quit: leaving (%s); %zu user job(s) in line%s; cancelling what can be cancelled", name, jobs_.snapshot().active,
	    committing ? ", one of them is committing: waiting for it (it is finished, never cut)" : "");
	dropDialog(); // an open question or menu goes away without being answered (a job question: the job is cancelled below, which ends its pause)
	jobs_.beginShutdown(); // queued jobs dropped, the running one cancelled unless it is committing, the install worker asked to stop
	worker_.cancelAll();   // every net transfer cancelled, so the two waits overlap
}

// Once per frame while an exit is pending. True: the install worker is joined (or given up on, bounded) and the main loop should end.
bool App::quitTick() {
	const uint32_t now = SDL_GetTicks();
	const bool committing = jobs_.committingNow();
	quitflow::Stop stop = quitflow::Stop::Waiting;
	switch (jobs_.pollShutdown()) {
	case install::Jobs::StopState::Waiting: break;
	case install::Jobs::StopState::Stopped: stop = quitflow::Stop::Stopped; break;
	case install::Jobs::StopState::Detached: stop = quitflow::Stop::Detached; break;
	}
	const quitflow::Status st = quit_.poll(stop, committing, now);
	if (st.finished) {
		LOG("quit: the wait is over after %u ms (install worker %s); leaving the main loop", quit_.waitedMs(now), st.detached ? "given up on" : "joined");
		return true;
	}
	if (st.showDialog) {
		const install::Device dev = hasAppsDevice() ? appsDevice() : install::Device::Sd;
		const std::string msg = quitflow::finishingText(st.committing, std::string(tr(dev == install::Device::Usb ? "settings.apps.usb" : "settings.apps.sd")));
		if (!dialog || dialog->kind != Dialog::Kind::Progress) {
			Dialog d;
			d.kind = Dialog::Kind::Progress;
			d.title = trc("exit.finishing_title");
			d.message = msg;
			d.cancellable = false;
			d.pausesMusic = true;
			LOG("quit: the wait has lasted %u ms: showing \"Finishing up...\" (%s)", quit_.waitedMs(now), st.committing ? "a commit is being finished" : "stopping jobs");
			showDialog(std::move(d));
		} else {
			dialog->message = msg;
		}
	}
	return false;
}

// The Reset / Power flags (Wii: set by the callbacks, PC: by the dev triggers) and the dev exit triggers.
void App::systemTick() {
	switch (platform::takeSystemRequest()) {
	case platform::SystemRequest::None: break;
	case platform::SystemRequest::Reset: exitRequested(quitflow::Source::Reset); break;
	case platform::SystemRequest::PowerOff: exitRequested(quitflow::Source::Power); break;
	}
	devAnswerTick();
	devExitTick();
}

// replaceanswer=yes|no (DEBUGTOOLS builds only): the "Replace ...?" question, whether the one before queueing or the job's own, is answered about 3 s after it opened.
// The answer to the devAnswerCount_-th question (0-based) of replaceanswer=: the entry at that place of the comma list, the last one past its end.
bool App::devAnswerYes() const {
	return !devAnswers_.empty() && devAnswers_[std::min<size_t>(devAnswerCount_, devAnswers_.size() - 1)] == "yes";
}

void App::devAnswerTick() {
#ifdef OPENSHOP_DEBUGTOOLS
	if (opts.replaceAnswer.empty()) return;
	if (devAnswers_.empty()) { // split the comma list once
		size_t at = 0;
		for (;;) {
			const size_t c = opts.replaceAnswer.find(',', at);
			devAnswers_.push_back(opts.replaceAnswer.substr(at, c == std::string::npos ? c : c - at));
			if (c == std::string::npos) break;
			at = c + 1;
		}
	}
	const bool isReplace = dialog && dialog->kind == Dialog::Kind::Message && dialog->buttons.size() == 2 && dialog->buttons[1] == tr("replace.confirm") &&
	                       dialog->title.rfind(tr("replace.title").substr(0, tr("replace.title").find('{')), 0) == 0;
	if (!isReplace) {
		devAnswerSeenMs_ = 0;
		return;
	}
	const uint32_t now = std::max<uint32_t>(1, SDL_GetTicks());
	if (!devAnswerSeenMs_) {
		devAnswerSeenMs_ = now;
		LOG("Dev answer: the question '%s' (%s | %s) is open; answering '%s' in 3 s", dialog->title.c_str(), dialog->message.c_str(), dialog->footnote.c_str(), devAnswerYes() ? "Replace" : "Cancel");
		return;
	}
	if (now - devAnswerSeenMs_ < 3000) return;
	devAnswerSeenMs_ = 0;
	const bool yes = devAnswerYes();
	devAnswerCount_++;
	LOG("Dev answer: answering '%s' with '%s'", dialog->title.c_str(), yes ? "Replace" : "Cancel");
	auto cb = std::move(dialog->onChoose);
	dialog.reset();
	if (cb) cb(yes ? 1 : 0);
#endif
}

// Dev exit triggers (quitafter= closeafter= resetafter= poweroffafter= triggerat=, DEBUGTOOLS builds only). Each performs the real path: HOME then Exit (with
// the question while a job is in line; answered one frame later), the window's close event, the Reset flag, the Power flag.
void App::devExitTick() {
	if (opts.quitAfterMs < 0 && opts.closeAfterMs < 0 && opts.resetAfterMs < 0 && opts.powerOffAfterMs < 0 && opts.exitCancelAtMs < 0) return;
#ifdef OPENSHOP_DEBUGTOOLS
	const uint32_t now = SDL_GetTicks();
	// Answer the question / menu the quit trigger opened, one frame after it was drawn.
	if (devExitAnswer_ && dialog && dialog->kind == Dialog::Kind::Message && dialog->buttons.size() == 2) {
		devExitAnswer_ = false;
		LOG("Dev exit: answering '%s' with '%s'", dialog->title.c_str(), dialog->buttons[1].c_str());
		auto cb = std::move(dialog->onChoose);
		dialog.reset();
		if (cb) cb(1);
		return;
	}
	if (!devExitStarted_) {
		quitflow::JobFacts f;
		for (const install::JobView& v : jobs_.snapshot().line) {
			if (v.internal || v.state == install::JobState::Queued) continue;
			f.running = true;
			f.downloading |= v.stageId == install::Stage::Downloading;
			f.extracting |= v.stageId == install::Stage::Extracting;
			f.committing |= v.inCommit;
			f.question |= v.confirmPending;
			f.deleting |= v.kind == install::JobKind::Delete;
		}
		if (!quitflow::triggerHolds(opts.triggerAt, f)) return;
		devExitStarted_ = true;
		devExitBaseMs_ = std::max<uint32_t>(1, now);
		LOG("Dev exit: the timers start now%s%s", opts.triggerAt.empty() ? " (main loop start)" : " (triggerat=", opts.triggerAt.empty() ? "" : (opts.triggerAt + ")").c_str());
	}
	const uint32_t t = now - devExitBaseMs_;
	// exitcancel=<at>,<hold>: HOME at <at> ms and Exit in the menu, then Cancel <hold> ms later, with the sound A on the Cancel button makes
	// (M5 H12), and HOME again a second after that to close the menu.
	if (opts.exitCancelAtMs >= 0 && !devCancelOpened_ && t >= (uint32_t)opts.exitCancelAtMs && !dialog && fadeDir == 0 && !quit_.pending()) {
		if (!menu_.isOpen()) {
			LOG("Dev exit cancel: pressing HOME (%u ms)", t);
			homeButton();
			if (menu_.isOpen()) return; // Exit on a later frame
		} else {
			LOG("Dev exit cancel: pressing Exit in the HOME menu (%u ms)", t);
			audio::play(audio::Sfx::Select);
			homeMenuExit();
		}
		devCancelOpened_ = true;
		devCancelOpenedMs_ = now;
		return;
	}
	if (devCancelDone_ && !devCancelClosed_ && menu_.isOpen() && !dialog && now - devCancelOpenedMs_ >= (uint32_t)opts.exitCancelHoldMs + 1000) {
		devCancelClosed_ = true;
		LOG("Dev exit cancel: pressing HOME to close the menu (%u ms)", t);
		homeButton();
	}
	if (devCancelOpened_ && !devCancelDone_ && now - devCancelOpenedMs_ >= (uint32_t)opts.exitCancelHoldMs) {
		devCancelDone_ = true;
		if (dialog && dialog->kind == Dialog::Kind::Message && dialog->pausesMusic) {
			LOG("Dev exit cancel: answering '%s' with Cancel (%u ms)", dialog->title.c_str(), t);
			audio::play(audio::Sfx::Select);
			auto cb = std::move(dialog->onChoose);
			const int cancel = dialog->cancelIndex;
			dialog.reset();
			if (cb) cb(cancel);
			return;
		}
		LOG("Dev exit cancel: no exit question to cancel (%u ms)", t);
	}
	if (opts.resetAfterMs >= 0 && !devExitReset_ && t >= (uint32_t)opts.resetAfterMs) {
		devExitReset_ = true;
		LOG("Dev exit: simulating the Reset button (%u ms)", t);
		platform::raiseSystemRequest(platform::SystemRequest::Reset);
	}
	if (opts.powerOffAfterMs >= 0 && !devExitPower_ && t >= (uint32_t)opts.powerOffAfterMs) {
		devExitPower_ = true;
		LOG("Dev exit: simulating the Power button (%u ms)", t);
		platform::raiseSystemRequest(platform::SystemRequest::PowerOff);
	}
	if (opts.closeAfterMs >= 0 && !devExitClose_ && t >= (uint32_t)opts.closeAfterMs) {
		devExitClose_ = true;
		LOG("Dev exit: simulating the window's close button (%u ms)", t);
		exitRequested(quitflow::Source::WindowClose);
		if (dialog && dialog->stopQuestion) devExitAnswer_ = true;
	}
	if (opts.quitAfterMs >= 0 && !devExitQuit_ && t >= (uint32_t)opts.quitAfterMs) {
		// HOME, then Exit in the menu a frame later, then the question (answered above, a frame after it opened).
		switch (homemenu::devQuitStep(quit_.pending(), dialog.has_value(), fadeDir != 0, menu_.isOpen())) {
		case homemenu::DevStep::Done: devExitQuit_ = true; break;
		case homemenu::DevStep::Wait: // HOME is ignored now, as the real button is: try again next frame
			if (!devExitHomeLogged_) LOG("Dev exit: HOME would be ignored now (a dialog is open or the screen is changing); waiting");
			devExitHomeLogged_ = true;
			break;
		case homemenu::DevStep::PressHome:
			LOG("Dev exit: pressing HOME (%u ms)", t);
			homeButton();
			if (menu_.isOpen()) break;
			devExitQuit_ = true; // the screen took HOME (the Loading error screen): it left at once, or asked
			if (dialog && dialog->kind == Dialog::Kind::Message) devExitAnswer_ = true;
			break;
		case homemenu::DevStep::PressExit:
			devExitQuit_ = true;
			LOG("Dev exit: pressing Exit in the HOME menu (%u ms)", t);
			audio::play(audio::Sfx::Select);
			homeMenuExit();
			if (dialog && dialog->kind == Dialog::Kind::Message) devExitAnswer_ = true;
			break;
		}
	}
#endif
}

void App::openDownloads() {
	if (fadeDir == 1 || pendingPush || stack.empty() || stack.back()->isDownloads()) return; // a transition is running, or it is open already
	push(makeDownloadsScreen());
}
void App::openSettings() {
	if (fadeDir == 1 || pendingPush || stack.empty()) return; // a transition is running
	push(makeSettingsScreen(*this));
}

void App::openMyApps() {
	if (fadeDir == 1 || pendingPush || stack.empty()) return; // a transition is running
	push(makeMyAppsScreen());
}

void App::topBar(Ui& ui, std::string_view title, std::string_view subtitle,
                 std::initializer_list<TopBarAction> hide) {
	TopBarButtons buttons;
	buttons[TopBarAction::Refresh].visible = true;
	buttons[TopBarAction::Settings].visible = true;
	// The Downloads button (Increment 13a): the plain icon when nothing is in line (it still opens the screen), otherwise the accent border, the
	// 4 px strip of the running job and the count; a failure the user has not seen yet makes the badge warn-coloured ("!" when nothing runs).
	{
		TopBarButton& d = buttons[TopBarAction::Downloads];
		d.visible = true;
		const install::CapsuleState cs = install::capsuleState(jobs_.snapshot(), downloadsSeenFailed_);
		d.active = cs.active;
		if (cs.active) {
			d.progress = std::max(0.0f, cs.fraction);
			d.progressSweeps = cs.fraction < 0;
		}
		if (!cs.badge.empty()) d.badge = Badge{cs.badge, cs.failure};
	}
	if (opts.topbarAll) {
		for (auto& b : buttons.b) b.visible = true;
		// Fake state so the preview shows the active outline, progress strip and count badge.
		buttons[TopBarAction::Downloads].active = true;
		buttons[TopBarAction::Downloads].progress = 0.42f;
		buttons[TopBarAction::Downloads].progressSweeps = false;
		buttons[TopBarAction::Downloads].badge = Badge{"2"};
	}
	for (TopBarAction a : hide) buttons[a].visible = false;
	auto act = drawTopBar(ui, title, subtitle, &buttons);
	if (!act) return;
	switch (*act) {
	case TopBarAction::Downloads: openDownloads(); break;
	case TopBarAction::Refresh: (void)refreshCatalog(); break;
	case TopBarAction::Settings: openSettings(); break;
	}
}

void App::run() {
	Uint64 last = SDL_GetPerformanceCounter();
	const double freq = (double)SDL_GetPerformanceFrequency();
	Input in;
	// perf=1 bookkeeping: sums over the last 120 frames, in ms (draw = beginFrame to just before present).
	double perfCpu = 0, perfPresent = 0, perfFrame = 0, perfMax = 0;
	int perfFrames = 0;
#ifdef OPENSHOP_DEBUGTOOLS
	int audioDiagTick = 0;
#endif
	// perf=1, M3 Increment 17: the same numbers over a JOB WINDOW (from the first frame with a user job in line to the first frame with none):
	// the worst UNCLAMPED frame time (top of the loop to after present; the loop's dt is capped at 100 ms, so perfMax cannot show a longer hitch), how many frames took over
	// 50 / 100 ms, the heap in use at the start, the highest sample (every 8th frame, so a peak between two samples is missed) and at the end,
	// and the highest Text / icon texture counts. A slow frame (over 60 ms) inside the window logs where the time went. One summary line.
	struct JobWindow {
		bool open = false;
		uint32_t startMs = 0;
		long frames = 0, over50 = 0, over100 = 0, slowLogged = 0;
		double worstMs = 0, sumMs = 0;
		size_t heapStart = 0, heapPeak = 0, textMax = 0, textKbMax = 0, iconMax = 0;
		perfphase::Sums sums;       // per-phase totals over the window (DEBUGTOOLS builds)
		perfphase::Tally slowBy;    // frames over 50 ms by the phase / file call / lock that took most of them
	} jw;
	perfphase::Sums blockSums;   // the same over the last 120 frames
	long outsideSlowLogged = 0;  // slow frames outside a job window that were logged
	Uint64 frameTop = last;

	while (!quitRequested) {
		Uint64 now = SDL_GetPerformanceCounter();
		frameTop = now;
		const double frameMs = (double)(now - last) * 1000.0 / freq; // not capped like dt: the debug overlay shows long frames
		float dt = std::min(0.1f, (float)((now - last) / freq));
		last = now;
		perfFrame += dt * 1000.0;
		perfMax = std::max(perfMax, (double)dt * 1000.0);

		perfphase::beginFrame(); // perf=1 in a DEBUGTOOLS build: the per-phase timing below (otherwise every call is one atomic load)
		{
			perfphase::Scope ps(perfphase::Poll);
			platform::poll(in, dt, gfx.width());
		}
#ifdef OPENSHOP_DEBUGTOOLS
		if (opts.animDemo) animDemoTick(in);
		if (opts.tiltSet) { in.roll = opts.tiltDeg; in.rollValid = true; } // dev tilt=: a forced roll, through the same smoothing
#endif
		tilt_.update(in.roll, in.rollValid, dt);
		// The window's close button (PC) and the exit key chain: with a job in line this asks first; with none it leaves at once, as before.
		if (in.quit) exitRequested(quitflow::Source::WindowClose);
		{
			perfphase::Scope ps(perfphase::SysTick);
			systemTick(); // Reset / Power flags (Wii callbacks) and the dev exit triggers
		}
		{
			perfphase::Scope ps(perfphase::Results);
			worker_.drainResults();
		}
		{
			perfphase::Scope ps(perfphase::JobsUpdate);
			jobs_.update(); // applies what the install worker reported, starts the next job, rebuilds the snapshot (does nothing once leaving)
		}
		if (quit_.pending()) {
			// Leaving (Increment 16): no new work, no questions, no refresh; the frame keeps drawing while the install worker finishes what it
			// must (a commit) and stops the rest. quitTick() opens the "Finishing up..." dialog when the wait takes a moment.
			if (quitTick()) break;
		} else {
			perfphase::Scope ps(perfphase::Indexing);
			pollFreshApps(); // the stale-catalog refresh's facts, before the index re-matches
			indexTick();    // the installed-apps index: re-match, (re)start the scan, take its result, learn from finished jobs
			pollJobToasts();
			pollConfirmation(); // raises / closes the AwaitingConfirmation question (never mid-transition, never over another dialog)
			devToastFeed();
			if (opts.autoRefreshMs >= 0) autoRefreshTick();
		}
#ifdef OPENSHOP_DEBUGTOOLS
		{
			perfphase::Scope ps(perfphase::LogPump);
			debuglog::pump();
		}
#endif
		perfphase::Scope uiScope(perfphase::UiBegin);
		if (netTest_ && netTest_->tick(dt)) quitRequested = true;

		// Transitions: fade to white, swap screens, fade back in (Transition::Cut swaps at once).
		if (transition::step(fade, fadeDir, fadeType, dt)) {
			if (pendingReset) {
				dropDialog();
				stack.clear();
				stack.push_back(std::move(pendingReset));
				// Only the screen refreshCatalog() handed to resetTo becomes the recorded LoadingScreen.
				loads.onStackReset(stack.front().get());
				pendingPush.reset();
				pendingPop = false;
				if (resetOpensDevStart) openDevStartScreen();
				resetOpensDevStart = false;
				LOG("Screen stack reset: %d screen(s)%s", (int)stack.size(), loads.recordedScreen() ? " (the LoadingScreen)" : "");
			}
			if (pendingPop && stack.size() > 1) stack.pop_back();
			if (pendingPush) stack.push_back(std::move(pendingPush));
			pendingPop = false;
			ui.resetFocusMemory();
			transition::swapped(fadeDir, fadeType);
		}
		ui.inputEnabled = fadeDir == 0 && !quit_.pending(); // H2: while leaving, nothing under the "Finishing up..." dialog (or the frames before it) reacts
		// The HOME menu is a layer of its own over the screen, and a dialog over the menu another.
		ui.setModalDepth(menu_.modalDepth(dialog.has_value()));
		ui.beginFrame(in, dt);
		uiScope.end();
		{
			perfphase::Scope ps(perfphase::IconsBegin);
			icons_->beginFrame(ui.time, loads.generation());
			if (!iconsPruned_ && loads.generation() > 0 && !opts.mock) startIconPrune();
		}

		if (menu_.musicKeyAllowed(ui.inputEnabled) && (in.pressed & BTN_ONE) && audio::hasMusic()) audio::toggleMusic();
		if (in.pressed & BTN_HOME) homeButton();
		menu_.step(dt);
		pollBatteries();
		audio::setMusicSuspended(menu_.pausesMusic(dialog && dialog->pausesMusic));
#ifdef OPENSHOP_DEBUGTOOLS
		if (!opts.musicDemo.empty()) musicDemoTick();
#endif
		audio::update(); // a track that ended, a load that finished

		Uint64 drawStart = SDL_GetPerformanceCounter();
		perfphase::Scope drawScope(perfphase::Draw);
		gfx.beginFrame();
		gfx.background();
		stack.back()->draw(*this, ui); // input is handled while the screen draws, so a dialog it opens exists from here on
		// Toasts: after the screen, UNDER the dialog (its dim covers the toast) and under the white screen fade (the toast washes out with
		// the page it belongs to, rather than floating over a blank white frame). The timers stand still while a dialog is open, read
		// AFTER this frame's input, so a toast cannot start in the very frame a dialog opens.
		// Toasts wait behind a dialog or the HOME menu, and while an exit is pending. After one of those that pauses the music, their sound waits a
		// moment more (M5 H12).
		toasts_.update(dt, menu_.holds(dialog.has_value()) || quit_.pending(), menu_.toastSoundWaits(dialog && dialog->pausesMusic));
#ifdef OPENSHOP_DEBUGTOOLS
		if (static uint32_t logged = 0; toasts_.shownCount() != logged) { // when each card appears, to set against its sound's line
			logged = toasts_.shownCount();
			if (toasts_.currentWasHeld()) LOG("Toast: showing '%s', %.0f ms after the dialog closed", toasts_.current().title.c_str(), toasts_.sinceDialogSec() * 1000.0f); // timing-ok: s to ms
			else LOG("Toast: showing '%s'", toasts_.current().title.c_str());
		}
#endif
		if (const toasts::Sound s = toasts_.takeSound(); s != toasts::Sound::None) { // at most one per toast that starts showing; none for a notice
			audio::play(s == toasts::Sound::Select ? audio::Sfx::Select : audio::Sfx::Error);
#ifdef OPENSHOP_DEBUGTOOLS
			const bool ok = s == toasts::Sound::Select;
			if (toasts_.currentWasHeld()) LOG("Toast: %s sound, held for a dialog: %.0f ms after it closed", ok ? "Select" : "Error", toasts_.sinceDialogSec() * 1000.0f); // timing-ok: s to ms
			else LOG("Toast: %s sound", ok ? "Select" : "Error");
#endif
		}
		if (toasts_.showing()) drawToast(ui, toasts_.current(), toasts_.presence()); // no item, no layer: never takes focus or input
		drawHomeMenu(); // the HOME menu when it is up, then the dialog when there is one
		drawFocusRing(ui); // over the screen, the menu and the dialog, under the white fade
#ifdef OPENSHOP_DEBUGTOOLS
		if (!gExitTestLabel.empty()) {
			// Exit-test mode: which run this is. Top-left, 28 px from the left edge (inside the overscan margin), in the 14 px strip between the top bar's
			// title (24 px, centred in the 56 px bar) and the bar's bottom line; the top-right holds the bar's buttons and the bottom-left Exit buttons.
			// Small muted text with no background, so it never hides anything.
			text.draw(Font::Medium, textsize::pt(Role::Tiny), gExitTestLabel, 28, (float)theme::topBarH - 15, theme::textMuted, Align::Left);
		}
#endif
		if (fade > 0) gfx.fillRect({0, 0, (float)gfx.width(), (float)gfx.height()}, theme::white.withAlpha(fade));
#ifdef OPENSHOP_DEBUGTOOLS
		if (opts.animDemo) drawAnimDemo();
		if (!opts.testText.empty()) drawTestText();
#endif
		if (settings_.debugOverlay) drawDebugOverlay(frameMs); // above dialogs, toasts and the fade
		else overlay_.reset();
		if (const auto at = ui.cursorPos()) {
			// During a B scroll, the arrow toward the live pointer goes under the frozen B button (none while the pointer is off the screen).
			if (const auto off = ui.dragOffset())
				if (const auto l = ui::scrollArrow(off->first, off->second))
					gfx.arrow(at->first + l->tailX, at->second + l->tailY, at->first + l->tipX, at->second + l->tipY);
			gfx.cursor(at->first, at->second, ui.dragging(), tilt_.angle());
		}
		drawScope.end();
		Uint64 beforePresent = SDL_GetPerformanceCounter();
		{
			perfphase::Scope ps(perfphase::Present);
			gfx.endFrame();
		}
		{
			perfphase::Scope ps(perfphase::EndFrame);
			text.endFrame();
			icons_->endFrame();
		}
		if (opts.perf) {
			Uint64 end = SDL_GetPerformanceCounter();
			perfCpu += (double)(beforePresent - drawStart) * 1000.0 / freq;
			perfPresent += (double)(end - beforePresent) * 1000.0 / freq;
			const bool jobOn = jobs_.snapshot().active > 0;
			const double rawMs = (double)(end - frameTop) * 1000.0 / freq; // this iteration, top of loop to after present, NOT clamped like dt
			if (jobOn && !jw.open) {
				jw = JobWindow{};
				jw.open = true;
				jw.startMs = SDL_GetTicks();
				jw.heapStart = jw.heapPeak = platform::heapInUseBytes();
				LOG("perf: job window opens: heap in use %zu KB, text %zu textures", jw.heapStart / 1024, text.cacheCount());
#ifdef OPENSHOP_DEBUGTOOLS
				audio::logDiag("before job window");
#endif
			}
			const perfphase::Frame& pf = perfphase::frame();
			const bool phases = perfphase::enabled();
			// What the install worker is doing now (state, its own stage label, commit): a long time in a trivial phase with no file or lock time next to it, while a
			// job unpacks or commits, points at the worker's CPU work competing with the main thread (SDL thread priorities do nothing on the Wii).
			auto jobStage = [&]() -> std::string {
				for (const install::JobView& v : jobs_.snapshot().line)
					if (v.state != install::JobState::Queued)
						return std::string(install::stateName(v.state)) + (v.stage && v.stage[0] ? std::string(" / ") + v.stage : std::string()) + (v.inCommit ? " (commit)" : "") + (v.internal ? " (internal job)" : "");
				return {};
			};
#ifdef OPENSHOP_DEBUGTOOLS
			if (opts.animDemo) animDemoFrame(rawMs);
#endif
			const bool slowFrame = rawMs > 60 || pf.phaseMs[perfphase::PerfBlock] > 60; // the second: the previous frame's perf lines took that long
			if (phases) blockSums.add(pf, rawMs);
			if (jw.open) {
				if (phases) {
					jw.sums.add(pf, rawMs);
					if (rawMs > 50) jw.slowBy.add(perfphase::dominant(pf));
				}
				jw.frames++;
				jw.sumMs += rawMs;
				jw.worstMs = std::max(jw.worstMs, rawMs);
				if (rawMs > 50) jw.over50++;
				if (rawMs > 100) jw.over100++;
				jw.textMax = std::max(jw.textMax, text.cacheCount());
				jw.textKbMax = std::max(jw.textKbMax, text.cacheBytes() / 1024);
				jw.iconMax = std::max(jw.iconMax, icons_->stats().textures);
				if (jw.frames % 8 == 0) jw.heapPeak = std::max(jw.heapPeak, platform::heapInUseBytes());
				if (slowFrame && jw.slowLogged < 20) {
					jw.slowLogged++;
					if (phases)
						LOG("%s", perfphase::clip(perfphase::slowFrameLine("in a job window", rawMs, (double)(drawStart - frameTop) * 1000.0 / freq,
						                                                   (double)(beforePresent - drawStart) * 1000.0 / freq,
						                                                   (double)(end - beforePresent) * 1000.0 / freq, pf, jobStage())).c_str());
					else
						LOG("perf: slow frame %.1f ms in a job window: before draw %.1f ms, draw %.1f ms, present %.1f ms", rawMs,
						    (double)(drawStart - frameTop) * 1000.0 / freq, (double)(beforePresent - drawStart) * 1000.0 / freq,
						    (double)(end - beforePresent) * 1000.0 / freq);
				}
				if (!jobOn) {
					const size_t heapEnd = platform::heapInUseBytes();
					jw.heapPeak = std::max(jw.heapPeak, heapEnd);
					LOG("perf: job window closed after %u ms, %ld frames: frame avg %.1f ms, worst %.1f ms, over 50 ms %ld, over 100 ms %ld; heap in use start %zu KB, peak %zu KB (rise %ld KB), end %zu KB; text textures max %zu (%zu KB), icon textures max %zu",
					    SDL_GetTicks() - jw.startMs, jw.frames, jw.sumMs / (double)jw.frames, jw.worstMs, jw.over50, jw.over100, jw.heapStart / 1024,
					    jw.heapPeak / 1024, (long)(jw.heapPeak / 1024) - (long)(jw.heapStart / 1024), heapEnd / 1024, jw.textMax, jw.textKbMax, jw.iconMax);
					if (phases) {
						// Three lines, each under the debug log's 511 characters (one line with everything was cut off): the phases, the counters, the slow frames by cause.
						LOG("%s", perfphase::clip(perfphase::windowPhasesLine(jw.sums)).c_str());
						LOG("%s", perfphase::clip(perfphase::windowCountersLine(jw.sums)).c_str());
						LOG("%s", perfphase::clip(perfphase::windowSlowLine(jw.slowBy)).c_str());
					}
					jw.open = false;
#ifdef OPENSHOP_DEBUGTOOLS
					audio::logDiag("job window");
					debuglog::writeHeld(); // logmem=1: the held lines go to the card now, after the measured stretch (no-op otherwise)
#endif
				}
			}
			if (!jw.open && slowFrame && phases && outsideSlowLogged < 60) { // outside a window too: the catalog load, a screen change, the idle screen
				outsideSlowLogged++;
				LOG("%s", perfphase::clip(perfphase::slowFrameLine("(no job running)", rawMs, (double)(drawStart - frameTop) * 1000.0 / freq,
				                                                   (double)(beforePresent - drawStart) * 1000.0 / freq,
				                                                   (double)(end - beforePresent) * 1000.0 / freq, pf, jobStage())).c_str());
			}
			if (++perfFrames == 120) {
				const IconCache::Stats is = icons_->stats();
				LOG("perf: frame %.2f ms (worst %.1f), draw %.2f ms, present %.2f ms, masks created %d (%d frames); icons %zu textures %zu KB, text %zu textures %zu KB",
				    perfFrame / 120, perfMax, perfCpu / 120, perfPresent / 120, gfx.masksCreated(), perfFrames, is.textures,
				    is.textureBytes / 1024, text.cacheCount(), text.cacheBytes() / 1024);
				LOG("perf: %s", platform::heapSummary().c_str());
				if (ui.in.rollValid) LOG("perf: tilt: roll %.1f, hand %.1f degrees", ui.in.roll, tilt_.angle());
				else LOG("perf: tilt: no orientation, hand %.1f degrees", tilt_.angle());
				if (phases) {
					// Per-phase milliseconds per frame (average / worst frame) over these 120 frames, and which strings were turned into text textures (the cause when the count keeps rising on an idle screen).
					LOG("%s", perfphase::clip(perfphase::blockPhasesLine(blockSums)).c_str());
					LOG("%s", perfphase::clip(perfphase::blockCountersLine(blockSums)).c_str());
					const std::string made = perfphase::takeTextSamples();
					if (!made.empty()) LOG("perf: %s", made.c_str());
					blockSums = perfphase::Sums{};
				}
				perfCpu = perfPresent = perfFrame = perfMax = 0;
				perfFrames = 0;
#ifdef OPENSHOP_DEBUGTOOLS
				if (++audioDiagTick % 5 == 0) audio::logDiag("periodic"); // about every 10 s at 60 fps; the counters are plain atomics, the line is one log write
#endif
			}
			// The log lines and heap probes above run after this frame's time was taken: hand their duration to the next frame as its "perf lines" phase.
			perfphase::notePerfBlock((double)(SDL_GetPerformanceCounter() - end) * 1000.0 / freq);
		}
	}
}

#ifdef OPENSHOP_DEBUGTOOLS
// musicdemo=<ms>,<action>,...: drives the audio calls that have no Settings row yet, one action every <ms> from the start of the main loop.
void App::musicDemoTick() {
	std::vector<std::string> parts;
	for (size_t at = 0;;) {
		const size_t comma = opts.musicDemo.find(',', at);
		parts.push_back(opts.musicDemo.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
		if (comma == std::string::npos) break;
		at = comma + 1;
	}
	const int every = std::atoi(parts[0].c_str());
	if (musicDemoStep_ + 1 >= parts.size() || every <= 0) return;
	const uint32_t now = SDL_GetTicks();
	if (musicDemoAt_ == 0) musicDemoAt_ = now;
	if (now - musicDemoAt_ < (uint32_t)every) return;
	musicDemoAt_ = now;
	const std::string& action = parts[++musicDemoStep_];
	const size_t colon = action.find(':');
	const std::string verb = action.substr(0, colon), arg = colon == std::string::npos ? "" : action.substr(colon + 1);
	LOG("musicdemo: %s (now playing: %s)", action.c_str(), audio::nowPlaying().c_str());
	if (verb == "vol") audio::setMusicVolume(std::atoi(arg.c_str()));
	else if (verb == "sfx") { audio::setSfxVolume(std::atoi(arg.c_str())); audio::play(audio::Sfx::Select); }
	else if (verb == "next") audio::nextTrack();
	else if (verb == "prev") audio::previousTrack();
	else if (verb == "toggle") audio::toggleMusic();
	else if (verb == "track") { if (!audio::setTrack(arg)) LOG("musicdemo: no such track: %s", arg.c_str()); }
	else if (auto m = musiclib::parsePlayMode(arg); verb == "mode" && m) audio::setPlayMode(*m);
	else LOG("musicdemo: unknown action %s", action.c_str());
}
#endif

#ifdef OPENSHOP_DEBUGTOOLS
// testtext= (M4 14 and 15): Latin, kana, kanji, Hangul and an emoji, drawn whole, cut with "…" and wrapped, in both weights. Dev only.
void App::drawTestText() {
	const std::string str = opts.testText == "1" || opts.testText == "entry"
	                            ? std::string("Latin café かな カタカナ 日本語 한글 🎮 Wiiリモコンで操作します。end")
	                            : glyphtext::stripReserved(opts.testText);
	if (!testTextMeasured_) {
		testTextMeasured_ = true;
		// What the chain costs at every size the screens use: the time to the first measurement, and memory before and after.
		size_t a1 = 0, a2 = 0, b1 = 0, b2 = 0;
		const bool known = platform::memoryClaimed(a1, a2);
		const size_t heapA = platform::heapInUseBytes();
		const Uint64 t0 = SDL_GetPerformanceCounter();
		double first = 0;
		int sizes = 0;
		for (Role role : {Role::Tiny, Role::Micro, Role::Caption, Role::Hint, Role::Body, Role::Item, Role::Control, Role::Emphasis, Role::Prominent,
		                  Role::Action, Role::DialogTitle, Role::ScreenTitle, Role::Headline}) {
			for (Font f : {Font::Medium, Font::Bold}) text.width(f, textsize::pt(role), str);
			if (!sizes++) first = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
		}
		const double all = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
		platform::memoryClaimed(b1, b2);
		LOG("testtext: %d sizes measured, first %.0f ms, all %.0f ms; heap in use %zu -> %zu KB; claimed MEM1 %zu -> %zu KB, MEM2 %zu -> %zu KB%s", sizes, first, all,
		    heapA / 1024, platform::heapInUseBytes() / 1024, a1 / 1024, b1 / 1024, a2 / 1024, b2 / 1024, known ? "" : " (claimed: not known here)");
	}
	if (opts.testText == "entry") return;
	const float W = (float)gfx.width(), x = 40, w = W - 80, y = 96;
	const int body = textsize::pt(Role::Body), title = textsize::pt(Role::ScreenTitle);
	gfx.fillRect({x - 12, y - 12, w + 24, 312}, Color{255, 255, 255});
	gfx.fillRect({x - 12, y - 12, w + 24, 3}, theme::textMuted);
	gfx.fillRect({x - 12, y + 297, w + 24, 3}, theme::textMuted);
	float cy = y;
	text.drawIn(Font::Medium, body, str, {x, cy, w, (float)text.lineHeight(Font::Medium, body)}, theme::text);
	cy += (float)text.lineHeight(Font::Medium, body) + 6;
	text.drawIn(Font::Bold, title, str, {x, cy, w, (float)text.lineHeight(Font::Bold, title)}, theme::text);
	cy += (float)text.lineHeight(Font::Bold, title) + 10;
	// Cut to a narrow box, then wrapped into the same width; the grey rectangles are the boxes' edges.
	for (Font f : {Font::Medium, Font::Bold}) {
		const float lh = (float)text.lineHeight(f, body);
		gfx.fillRect({x, cy, 270, lh}, Color{225, 232, 240});
		text.draw(f, body, text.ellipsize(f, body, str, 270), x, cy, theme::text);
		cy += lh + 6;
	}
	const std::string para = str + " " + str;
	const float lh = (float)text.lineHeight(Font::Medium, body);
	const std::vector<std::string> lines = text.wrap(Font::Medium, body, para, 270, 6);
	gfx.fillRect({x, cy, 270, lh * (float)lines.size()}, Color{225, 232, 240});
	for (const std::string& l : lines) {
		text.draw(Font::Medium, body, l, x, cy, theme::text);
		cy += lh;
	}
}
#endif

void App::drawDebugOverlay(double frameMs) {
	if (overlay_.addFrame(frameMs)) {
		diag::Stats st;
		st.textCount = text.cacheCount(); // the overlay's own lines are textures too, and are counted
		st.textBytes = text.cacheBytes();
		const IconCache::Stats is = icons_->stats();
		st.iconCount = is.textures;
		st.iconBytes = is.textureBytes;
		st.memKnown = platform::memoryClaimed(st.mem1, st.mem2);
		st.vsync = gfx.vsync();
		st.net = worker_.netStats(); // main-thread data, filled by drainResults(): no lock
		overlay_.rebuild(st, kAppName, OPENSHOP_VERSION, kBuildTime);
	}
	const int kPt = textsize::pt(Role::Micro);
	constexpr float kPad = 8, kInset = 20; // top left, kInset from both edges so the box stays inside a TV's overscan
	const float lineH = (float)text.lineHeight(Font::Medium, kPt);
	float w = 0;
	for (const std::string& line : overlay_.lines()) w = std::max(w, (float)text.width(Font::Medium, kPt, line));
	gfx.fillRect({kInset, kInset, w + 2 * kPad, lineH * (float)overlay_.lines().size() + kPad}, Color{0, 0, 0, 200});
	float y = kInset + kPad / 2;
	for (const std::string& line : overlay_.lines()) {
		text.draw(Font::Medium, kPt, line, kInset + kPad, y, theme::white);
		y += lineH;
	}
}

void App::drawDialog() {
	Dialog& d = *dialog;
	if (d.armDelayMs && !d.armAtMs) { // starts at the first drawn frame
		d.armAtMs = std::max<uint32_t>(1, SDL_GetTicks() + d.armDelayMs);
		d.armPointerValid = ui.in.pointerValid;
		d.armPx = ui.in.px;
		d.armPy = ui.in.py;
	}
	// Dialog::needPointerMove: the pointer must have moved (or appeared) since the dialog opened before a pointer click counts.
	if (d.needPointerMove && !d.pointerMoved && d.armAtMs && install::pointerMovedSince(d.armPointerValid, d.armPx, d.armPy, ui.in.pointerValid, ui.in.px, ui.in.py))
		d.pointerMoved = true;
	const bool armed = install::confirmArmed(SDL_GetTicks(), d.armAtMs);
	float W = (float)gfx.width(), H = (float)gfx.height();
	dialogAnim = approach(dialogAnim, 1.0f, theme::anim::kDialogRate, ui.dt);
	float a = easeOutCubic(dialogAnim);

	ui.pushLayer();
	gfx.fillRect({0, 0, W, H}, Color{30, 50, 70, (Uint8)(110 * a)});

	dialoglayout::Content content;
	content.progress = d.kind == Dialog::Kind::Progress;
	content.cancellable = d.cancellable;
	content.message = d.message;
	content.lead = d.lead;
	content.warning = d.warning;
	content.footnote = d.footnote;
	content.bodyPt = d.bodyPt;
	content.maxBodyLines = d.maxBodyLines;
	content.noTrim = d.noTrim;
	content.normalSize = d.normalSize;
	content.stacked = d.stacked;
	content.buttons = (int)d.buttons.size();
	const dialoglayout::Laid L = dialoglayout::layout(text, content, W);
	const float pw = L.pw, ph = L.ph, lh = L.lh, lhFoot = L.lhFoot, gapWarn = L.gapWarn, gapFoot = L.gapFoot, gapLead = L.gapLead, buttonsH = L.buttonsH;
	const int bodyPt = L.bodyPt;
	const auto& paras = L.paras;
	const auto& warnLines = L.warnLines;
	const auto& footLines = L.footLines;
	const auto& leadLines = L.leadLines;
	const auto at = [&](int pt) { return L.normal ? textsize::normalPt(pt) : pt; };
	float scale = 0.92f + 0.08f * a;
	Rect p{W / 2 - pw * scale / 2, H / 2 - ph * scale / 2 + (1 - a) * 12, pw * scale, ph * scale};

	gfx.softShadow(p, 22, 2.0f);
	gfx.roundRectBorder(p, 22, 2, theme::border, theme::card);
	float y = p.y + (L.tight ? 22 : 30);
	{
		// Cut first, then drawn: a title already at Normal size must not be made smaller still by drawIn's own fitting.
		const int titlePt = L.normal ? at(textsize::pt(Role::DialogTitle)) : text.fitPt(Font::Bold, textsize::pt(Role::DialogTitle), d.title, p.w - 64);
		text.drawIn(Font::Bold, titlePt, text.ellipsize(Font::Bold, titlePt, d.title, (int)p.w - 64), {p.x + 32, y, p.w - 64, L.titleH}, theme::text, Align::Center);
	}
	y += L.titleH + (L.tight ? 8 : 12);
	if (!leadLines.empty()) {
		// The icon sits left of the first line, the block is centred as a whole: widest line + icon.
		float widest = 0;
		for (auto& l : leadLines) widest = std::max(widest, (float)text.width(Font::Bold, at(textsize::pt(Role::Control)), l));
		const float blockW = widest + 30, x0 = p.cx() - blockW / 2;
		gfx.icon(Icon::Warning, {x0, y + (float)text.bleed(Font::Bold, at(textsize::pt(Role::Control)), leadLines[0]) + (lh - 20) / 2, 20, 20}, theme::warn);
		for (auto& l : leadLines) {
			const float b = (float)text.bleed(Font::Bold, at(textsize::pt(Role::Control)), l); // room for a tall button glyph (M5 H6b)
			text.draw(Font::Bold, at(textsize::pt(Role::Control)), l, x0 + 30, y + b, theme::text, Align::Left);
			y += lh + 2 * b;
		}
		y += gapLead;
	}
	auto drawParas = [&] {
		for (size_t pi = 0; pi < paras.size(); pi++) {
			if (pi) y += 10;
			for (auto& l : paras[pi]) {
				const float b = (float)text.bleed(Font::Medium, bodyPt, l);
				text.draw(Font::Medium, bodyPt, l, p.cx(), y + b, theme::textMuted, Align::Center);
				y += lh + 2 * b;
			}
		}
	};
	auto drawWarn = [&] {
		for (auto& l : warnLines) {
			const float b = (float)text.bleed(Font::Medium, at(textsize::pt(Role::Control)), l);
			text.draw(Font::Medium, at(textsize::pt(Role::Control)), l, p.cx(), y + b, theme::warn, Align::Center);
			y += lh + 2 * b;
		}
	};
	// warningFirst (the install questions): the orange system-memory warning leads, the muted deprecated / console lines follow.
	if (d.warningFirst) { drawWarn(); y += gapWarn; drawParas(); }
	else { drawParas(); y += gapWarn; drawWarn(); }
	y += gapFoot;
	for (auto& l : footLines) {
		const float b = (float)text.bleed(Font::Medium, at(textsize::pt(Role::Body)), l);
		text.draw(Font::Medium, at(textsize::pt(Role::Body)), l, p.cx(), y + b, theme::textMuted, Align::Center);
		y += lhFoot + 2 * b;
	}

	if (d.kind == Dialog::Kind::Progress) {
		Rect bar{p.x + 40, y + 18, p.w - 80, 16};
		gfx.fillRoundRect(bar, 8, theme::panel);
		gfx.fillRoundRect(bar.inset(-1), 9, theme::border.withAlpha(0.5f));
		gfx.fillRoundRect(bar, 8, theme::panel);
		if (d.progress > 0.02f) gfx.fillRoundRect({bar.x, bar.y, bar.w * d.progress, bar.h}, 8, theme::accent);
		gfx.spinner(bar.cx(), bar.bottom() + 26, 10, ui.time, theme::accent);
		if (d.cancellable) {
			Id id = makeId("dialog:cancel");
			bool cancel = pillButton(ui, id, {p.cx() - 85, p.bottom() - 24 - 46, 170, 46}, tr("button.cancel"));
			ui.setDefaultFocus(id);
			if (!cancel && ui.pressed(BTN_BACK)) { cancel = true; audio::play(audio::Sfx::Back); }
			if (cancel) {
				auto cb = std::move(d.onCancel);
				ui.popLayer();
				dialog.reset();
				if (cb) cb();
				return;
			}
		}
		ui.popLayer();
		return;
	}

	int n = (int)d.buttons.size();
	const bool stack = d.stacked;
	float bw = stack ? p.w - 64 : std::min(L.large ? 200.0f : 170.0f, (p.w - 64 - (n - 1) * 16) / n);
	float bx = stack ? p.x + 32 : p.cx() - (n * bw + (n - 1) * 16) / 2;
	float by = stack ? p.bottom() - 24 - buttonsH : p.bottom() - 24 - 46;
	int chosen = -1;
	// The D-pad's starting point: the primary button, else the cancel button, else the first one. Never the
	// destructive button: pressing A at once must not delete anything. Set explicitly so Ui's own fallback (the first
	// item on the layer) can never land on it.
	auto safe = [&](int i) { return i >= 0 && i < n && i != d.destructiveIndex; };
	int start = safe(d.focusIndex) ? d.focusIndex : safe(d.primaryIndex) ? d.primaryIndex : safe(d.cancelIndex) ? d.cancelIndex : -1;
	for (int i = 0; start < 0 && i < n; i++) if (safe(i)) start = i;
	for (int i = 0; i < n; i++) {
		Id id = makeId("dialog:button", (uint32_t)i + d.idBase);
		Pill style = i == d.destructiveIndex ? Pill::Destructive : i == d.primaryIndex ? Pill::Primary : Pill::Normal;
		const Rect br = stack ? Rect{bx, by + i * 56, bw, 46} : Rect{bx + i * (bw + 16), by, bw, 46};
		if (pillButton(ui, id, br, d.buttons[i], {.style = style, .fontSize = at(textsize::pt(Role::Emphasis))})) chosen = i;
		if (i != start) continue;
		ui.setDefaultFocus(id);
		// A non-destructive primary (or the dialog's own focusIndex: Cancel in the confirm dialogs) is focused straight away for D-pad /
		// keyboard users (A answers at once). Only when no pointer is aimed and nothing is focused yet, so it never fights the Wii Remote.
		if (d.focusIndex >= 0 || i == d.primaryIndex) ui.focusForDpad(id, d.quietFocus);
	}
	if (chosen >= 0 && !install::pointerChoiceAllowed(d.needPointerMove, d.pointerMoved, ui.pointerMode(), ui.in.pointerValid)) chosen = -1; // a click with a pointer that has not moved yet (review M1)
	if (!armed && chosen >= 0) chosen = -1; // a job question ignores Confirm and clicks for its first moments (Dialog::armDelayMs); B still cancels
	if (chosen < 0 && ui.pressed(BTN_BACK)) { chosen = d.cancelIndex; audio::play(audio::Sfx::Back); }
	ui.popLayer();

	if (chosen >= 0) {
		ui.clearPress(); // the next dialog's buttons have the same ids
		auto cb = std::move(d.onChoose);
		dialog.reset();
		if (cb) cb(chosen);
	}
}

// ---- the installed-apps index (Increment 11) ------------------------------------------------------------------------------------------

install::CatalogRefs App::buildRefs() const {
	install::CatalogRefs refs;
	refs.reserve(catalog_.apps.size() * 2);
	for (const AppEntry& a : catalog_.apps) refs[install::foldKey(a.slug)] = {a.slug, a.version, a.installable()};
	return refs;
}

install::AppsDeviceSetting::SetResult App::setAppsDevice(install::Device dev, std::string* reason, bool persist) {
	const auto r = appsDevice_.set(dev, reason, persist);
	// A real switch bumped the epoch: drop what the old device showed NOW (Home reads "Checking..." in this very frame); the next indexTick() sees
	// the new epoch and queues the scan. Not re-entrant: setAppsDevice() is also called from inside pollScan() (appsdeviceswap=1).
	if (r != install::AppsDeviceSetting::SetResult::Refused && scanStarted_ && scanEpoch_ != appsDevice_.epoch()) index_.clear();
	return r;
}

// A scan for the CURRENT apps device. A scan of a device we switched away from is cancelled (queued: removed; running: stops within
// a folder) and, should it still deliver, its result is dropped because its epoch is stale.
void App::startScan() {
	if (scanStarted_) jobs_.cancelScans();
	scanStarted_ = true;
	scanEpoch_ = appsDevice_.epoch();
	scanJob_ = 0;
	if (!hasAppsDevice() || !jobs_.running()) {
		index_.clear();
		return;
	}
	index_.beginScan(scanEpoch_);
	scanJob_ = jobs_.queueScan(appsRoot(), install::deviceId(appsDevice()), scanEpoch_);
	scanQueuedMs_ = SDL_GetTicks();
	if (!scanJob_) index_.clear();
	else LOG("scan[%s]: queued (epoch %u)", install::deviceId(appsDevice()), scanEpoch_);
}

void App::pollScan() {
	install::ScanResult r;
	while (scanBox_->take(r)) {
		const std::string dev = r.device;
		const size_t n = r.apps.size();
		if (index_.applyScan(std::move(r), appsDevice_.epoch(), refs_)) {
			LOG("scan[%s]: applied, %zu app(s), %d match the catalog, %d with an update; %u ms from queueing to the result", dev.c_str(), n,
			    index_.matchedCount(), index_.updateCount(), (unsigned)(SDL_GetTicks() - scanQueuedMs_));
			// appsdeviceswap=1 (dev): once, after the first scan, switch to the other device for this session (never saved).
			if (opts.appsDeviceSwap && !swapDone_) {
				swapDone_ = true;
				const install::Device other = appsDevice() == install::Device::Sd ? install::Device::Usb : install::Device::Sd;
				std::string why;
				LOG("Dev options: appsdeviceswap=1: switching to the %s", install::deviceLabel(other));
				if (setAppsDevice(other, &why, false) == install::AppsDeviceSetting::SetResult::Refused)
					LOG("Dev options: appsdeviceswap=1: refused: %s", why.c_str());
			}
		}
		r = install::ScanResult();
	}
	// The job ended without a result (failed, cancelled for good, the worker stopped): stop saying "Checking...".
	if (index_.state() == install::InstalledIndex::State::Scanning && scanJob_ && !scanBox_->pending() && !jobs_.queue().find(scanJob_)) {
		LOG("scan: the scan job ended without a result; showing no installed apps");
		index_.scanFailed();
		scanJob_ = 0;
	}
}

// Finished Install / Update jobs update the index directly (no rescan): the manifest the job wrote records the catalog version the job
// carried, in the folder the job reports. Oldest first, each job once.
void App::pollJobIndex() {
	int applied = 0;
	lastIndexJob_ = install::applyFinishedJobs(index_, jobs_.snapshot(), lastIndexJob_, install::deviceId(appsDevice()), refs_, &applied);
	if (applied > 0) refreshWanted_ = true; // the manifests changed on the card: a quiet re-scan refreshes what Delete's dialogs say (Increment 12)
}

// Facts from install jobs, applied by slug to the catalog that is current now (install::applyFreshApp; see FreshApps.h for the one-frame stale-data
// windows that remain and why they are acceptable: the next install's own refresh heals them). Nothing here outlives the call.
void App::pollFreshApps() {
	for (install::FreshApp& f : fresh_->take()) {
		const install::FreshApplied r = install::applyFreshApp(catalog_, f, loads.generation());
		switch (r.decision) {
		case install::FreshDecision::DropReplaced:
			LOG("catalog: the shop's data for %s was fetched against generation %u; generation %u replaced it since, so the newer catalog wins", f.slug.c_str(),
			    f.generation, loads.generation());
			break;
		case install::FreshDecision::DropMissing: LOG("catalog: %s is not in the catalog any more; its fresh data is dropped", f.slug.c_str()); break;
		case install::FreshDecision::AlreadyCurrent: break;
		case install::FreshDecision::Apply:
			LOG("catalog: %s updated from the shop's current data: md5 %s->%s, %llu->%llu bytes%s", f.slug.c_str(), r.beforeMd5.c_str(), f.archiveMd5.c_str(),
			    (unsigned long long)r.beforeSize, (unsigned long long)f.archiveSize, r.versionChanged ? ", new version" : "");
			if (r.versionChanged) refsDirty_ = true; // "update available" compares versions
			break;
		}
	}
}

void App::indexTick() {
	if (loads.generation() != refsGeneration_ || refsDirty_) { // a Refresh (or the first load), or a version an install job found newer: re-match with no rescan
		refsGeneration_ = loads.generation();
		refsDirty_ = false;
		refs_ = buildRefs();
		index_.rematch(refs_);
		LOG("index: re-matched for catalog generation %u: %d matched, %d with an update", refsGeneration_, index_.matchedCount(), index_.updateCount());
	}
	if (jobs_.running() && (!scanStarted_ || scanEpoch_ != appsDevice_.epoch())) startScan();
	pollScan();
	pollJobIndex();
	// At most ONE quiet refresh scan in the line: jobs queued before it finish before it runs, so it reads the card after all of them.
	if (refreshWanted_ && index_.ready() && jobs_.running() && hasAppsDevice() && !(refreshJob_ && jobs_.queue().find(refreshJob_))) {
		refreshWanted_ = false;
		refreshJob_ = jobs_.queueScan(appsRoot(), install::deviceId(appsDevice()), appsDevice_.epoch(), true);
	}
	devInstallRun();
	devDeleteRun();
	devUpdateAllRun();
}

std::string App::myAppsBadge() const {
	if (!hasAppsDevice() || !jobs_.running()) return {};
	if (!index_.ready()) return std::string(tr("app.checking"));
	const int n = index_.updateCount();
	return n > 0 ? trf(n == 1 ? "app.updates.one" : "app.updates.other", {std::to_string(n)}) : std::string();
}
