#pragma once
#include <string>

// Development switches, parsed once at startup.
//
// Sources, highest priority first:
//   1. Environment (PC build, set by `./dev`): OPENSHOP_START, OPENSHOP_MOCK, OPENSHOP_OFFLINE,
//      OPENSHOP_REFRESH, OPENSHOP_FAIL, OPENSHOP_TOPBAR, OPENSHOP_MOCKDELAY, OPENSHOP_RATELIMIT, OPENSHOP_CACHETTL, OPENSHOP_API, OPENSHOP_ICONS, OPENSHOP_AUTOREFRESH, OPENSHOP_PERF, OPENSHOP_TEST_TEXT, OPENSHOP_HEAPPROBE, OPENSHOP_STACKPROBE, OPENSHOP_COMMITPROBE, OPENSHOP_COMMITPROBE_FILES, OPENSHOP_COMMITPROBE_STACK, OPENSHOP_CLAIMPROBE, OPENSHOP_NETTEST, OPENSHOP_NETTESTBG, OPENSHOP_NETTESTQUIT, OPENSHOP_APPS_DEVICE, OPENSHOP_APPS_DEVICE_SWAP, OPENSHOP_CONSOLE, OPENSHOP_DEVJOBS, OPENSHOP_DEVJOBMS, OPENSHOP_DEVJOBFAIL, OPENSHOP_DEVJOBCOMMIT, OPENSHOP_DEVJOBSLUG, OPENSHOP_DEVJOBFAILKIND, OPENSHOP_REPLACE_ANSWER, OPENSHOP_DEV_INSTALL, OPENSHOP_TEST_BAD_MD5, OPENSHOP_UNDECLARED, OPENSHOP_TILT. An empty variable is ignored. On/off flags
//      (mock, offline, refresh) are on unless the value is "0", "false", "no" or "off"; fail, topbar, mockdelay
//      and ratelimit take the values described next to their fields.
//   2. <dataDir>/devstart (Wii, written by `./dev`; env vars don't reach Dolphin): one key=value
//      per line with keys screen, mock, offline, refresh, fail, topbar, mockdelay, mockdrop, mockbump, ratelimit, cachettl, api, icons, autorefresh, autorefreshany, perf, heapprobe, stackprobe, commitprobe, commitprobe_files, commitprobe_stack, claimprobe, nettest, nettestbg, nettestquit, testtext, lang, appsdevice, appsdeviceswap, console, devjobs, devjobms, devjobfail, devjobask, devjobcommit, devjobslug, devjobfailkind, replaceanswer, devtoast, tilt, install, badmd5, undeclared, stalemd5, delete, deletestepms, deleteabort, quitafter, closeafter, resetafter, poweroffafter, triggerat, commitdelayms, commitwaitms, stepms, audiobuf, musicdemo, logmem, exitwatch, exittest, exitprobehold. A line without '=' is a bare screen name
//      (the old one-line format).
struct DevOptions {
	std::string screen; // "" = normal start; "detail:<slug>" opens that app's Detail screen (plain "detail" opens the featured app)
	bool mock = false;    // use the compiled-in mock catalog (acts from Increment 9)
	bool offline = false; // cache only, no network; an error if there is no usable cache (Increment 10)
	bool refresh = false; // ignore the cache TTL on startup too (LoaderOptions::ignoreTtl; a stale fallback still applies)
	// fail=startup|refresh|both (also "1" and any other truthy value, meaning startup; "0", "" and "none" mean
	// neither): the first startup load fails (error screen; Retry then succeeds) and/or every Refresh fails.
	bool failStartup = false;
	bool failRefresh = false;
	// mockdelay=<ms>: how long the mock loader (and the rate-limited Refresh) takes. -1 = the built-in default.
	// Lets HOME and B be tested while a load is running.
	int mockDelayMs = -1;
	// ratelimit=<seconds>: overrides the 60 s Refresh rate limit (0 = never limited). -1 = the built-in default (60,
	// or 0 when fail=refresh is set, so that hook can fire straight after startup).
	int rateLimitSec = -1;

	// cachettl=<seconds>: replaces the 1 h catalog cache TTL (0 = the cache is always stale). -1 = the built-in TTL.
	int cacheTtlSec = -1;

	// api=<base url>: replaces the OSC API base (http://hbb1.oscwii.org/api/v4) for the catalog fetch, e.g. a dead port
	// to see the error screen or tools/http_test_server.py to see "bad data". Empty = the real server.
	std::string apiBase;

	// icons=<base url>: icons are fetched from "<base>/<slug>/icon.png" instead of the catalog's URLs (a local test server,
	// or a dead port to see the placeholders). Empty = the catalog's URLs. Ignored by mock mode, which has no real icons.
	std::string iconBase;

	// autorefresh=<ms>: whenever Home has been the only screen for this long, trigger a Refresh by itself (like the
	// top-bar button). Lets the Refresh path be checked where nothing can click (Dolphin, CI). -1 = off.
	int autoRefreshMs = -1;
	// autorefreshany=1 (env OPENSHOP_AUTOREFRESHANY; M3 Increment 13b): autorefresh= does not wait for Home to be the ONLY screen: it fires once the top screen
	// (Detail, Downloads, a list...) has been up that long, so a Refresh can be watched with such a screen open. A user dialog still defers it; a job's
	// own question does not (it is dropped with the screens and raised again).
	bool autoRefreshAny = false;

	// mockdrop=<slug>[:<from>[:<count>]] and mockbump=<slug>[:<from>[:<count>]] (env OPENSHOP_MOCKDROP / OPENSHOP_MOCKBUMP; M3 Increment 13b): with the mock catalog,
	// the catalog of Refresh number <from> (1 = the first Refresh) and the next <count>-1 ones (0 = all later ones) lacks that app (drop), or carries it with
	// the version "<version>+r<N>" (bump). Start-up loads are never touched. See catalog/MockRefresh.h. Needs a Refresh that reaches the loader (ratelimit=0).
	std::string mockDrop, mockBump;

	// topbar=all previews every top-bar action button with fake progress and badge; any other value (or none)
	// leaves the buttons to the features that own them.
	bool topbarAll = false;

	// testtext=1|entry|<text> (env OPENSHOP_TEST_TEXT; M4 14, DEBUGTOOLS builds only, ./dev builds that variant by itself): 1 = a panel over every screen with a
	// built-in string of Latin, kana, kanji, Hangul and an emoji (drawn, cut and wrapped); <text> = the same panel with that string; entry = no panel. With
	// mock=1 any value also adds a Japanese app to the mock catalog (slug jp-test). Empty = off.
	std::string testText;

	// lang=<code> (M4 16, DEBUGTOOLS builds only; `./dev --lang <code>` builds that variant by itself): the texts come from <dataDir>/lang/<code>.ini
	// instead of the console's language (on the PC, OPENSHOP_LANG does this in every build). Empty = the system's language.
	std::string lang;

	// animdemo=1 (env OPENSHOP_ANIM_DEMO; M4 17 and 18, DEBUGTOOLS builds only; `./dev run --animdemo` sets it up on a throwaway card): the app plays
	// its animations by itself in a loop, captioned (AnimDemo.cpp). Real input is ignored but HOME, which ends it.
	bool animDemo = false;

	// sfxdemo=1 (env OPENSHOP_SFXDEMO; M5 H15a, DEBUGTOOLS builds only; `./dev run --sfxdemo` sets it up on a throwaway card with
	// screen=sfxtest): the sound-test screen plays every sound by itself, then exits (quitafter=, when given, decides instead).
	bool sfxDemo = false;

	// perf=1: log the average CPU draw time, present (vsync) time and frame time every 120 frames, plus the number of
	// textures Gfx has created so far (it must stay flat once a screen has been drawn).
	bool perf = false;

	// heapprobe=1: once at startup, allocate 1 MB blocks until malloc fails (capped at 80 MB), log the MEM1 / MEM2 split, the
	// MEM1->MEM2 gap and sbrk before / peak / after, then free everything (platform::heapProbe). Does nothing unless set.
	bool heapProbe = false;

	// stackprobe=1: once at startup, run a short-lived 64 KB-stack SDL thread that logs the stack bounds (assumed on the Wii), its
	// painted-stack high-water and what SDL_SetThreadPriority does (platform::stackProbe). Does nothing unless set.
	bool stackProbe = false;

	// commitprobe=cap|flush (DEBUGTOOLS builds only, platform::commitProbe; a release logs that it is not built in): once at
	// startup, measure the commit engine on the device on a worker thread with the install worker's stack size.
	//   cap    builds a synthetic old install and a staged update near the plan caps under apps/osprobe, runs a full update commit
	//          and logs heap in use / elapsed ms per phase / stack high-water; everything is removed again.
	//   flush  writes three files (journal-style fsynced, plain fwrite+fclose, fsynced rename) and sleeps 90 s so the host can
	//          snapshot the emulated SD card; then removes them.
	// Stored as typed (trimmed); App rejects any other value with a log line. Empty = off.
	std::string commitProbe;
	// commitprobe_files=<n>: size of the cap probe (see src/platform/CommitProbe.h): n restore ops, ~2n manifest paths. Default 5000;
	// 19000 sits just under both caps (20000 ops, 40000 paths). -1 = default.
	int commitProbeFiles = -1;
	// commitprobe_stack=<KB>: the worker's stack size, default 64 (the plan's proposal for the install worker). -1 = default.
	int commitProbeStackKb = -1;

	// claimprobe=1 (DEBUGTOOLS builds only, platform::claimProbe; a release logs that it is not built in; M3 Increment 7): queues three
	// real jobs on the install worker (the main thread never waits) that show the staging claim at work on the SD card: a job holds a
	// claim on one staging dir while the Cleanup routine runs, the claimed dir must survive and an abandoned one must go; a normal
	// Cleanup job then removes the released dir; the probe removes anything left. Refuses when a journal exists on the SD card or
	// staging holds dirs it did not create. Logs "claimprobe:" lines, ending in RESULT PASS or FAIL and "cleaned".
	bool claimProbe = false;

	// One probe per launch: they disturb each other's numbers (and the heap probe fills the whole heap), so asking for more
	// than one runs NONE and App logs why.
	enum class ProbeChoice { None, Heap, Stack, Commit, Claim, Conflict };
	ProbeChoice probeChoice() const {
		const int n = (heapProbe ? 1 : 0) + (stackProbe ? 1 : 0) + (commitProbe.empty() ? 0 : 1) + (claimProbe ? 1 : 0);
		if (n > 1) return ProbeChoice::Conflict;
		return heapProbe    ? ProbeChoice::Heap
		       : stackProbe ? ProbeChoice::Stack
		       : !commitProbe.empty() ? ProbeChoice::Commit
		       : claimProbe ? ProbeChoice::Claim
		                    : ProbeChoice::None;
	}

	// nettest=<script>, nettestbg=<url>, nettestquit=1: the Increment 7 network self-test (net/NetSelfTest.h). Off (empty)
	// by default; it never changes the UI.
	std::string nettest;
	std::string nettestBg;
	bool nettestQuit = false;

	// appsdevice=sd|usb: forces the "Show apps on" device for this session if it is mounted; never saved. Stored as typed
	// (trimmed, case kept); App (install::parseDeviceId, case-insensitive) rejects anything but sd / usb with a log line. Empty = off.
	std::string appsDevice;
	// appsdeviceswap=1: once the first scan is done (Increment 11), switch to the other device once, to test switching
	// before M4's Settings row exists. Parsed now; does nothing until Increment 11 (App logs that it was requested).
	bool appsDeviceSwap = false;

	// console=wii|vwii|wii_mini (env OPENSHOP_CONSOLE; M3 Increment 15; honoured on the PC and in DEBUGTOOLS Wii builds, ignored with a log line in a release Wii build): replaces the detected console (platform::console) for this session, so the
	// "Not made for this console" chip, "Download anyway" and the extra confirmation line can be seen on the PC and in Dolphin. Stored as typed
	// (trimmed); platform::initConsole (consolerules::parse, case-insensitive; "mini" also works) ignores anything else with a log line. Empty = off.
	std::string console;

	// devjobs=<n>: once the job system is up, queue n dev Sleep jobs (Increment 7; n is capped at kMaxDevJobs = 100), each devjobms long (default 3000). They run strictly
	// one after the other on the install worker; their progress is logged from the main thread's snapshot. devjobfail=1 makes the LAST
	// one fail; devjobcommit=1 makes the second half of each count as the commit phase (it cannot be cancelled and quitting waits for it).
	// They make "Show apps on" switching refuse (the busy guard) while they run. 0 = off.
	static constexpr int kMaxDevJobs = 100;
	int devJobs = 0;
	int devJobMs = -1; // -1 = 3000
	bool devJobFail = false;
	// devjobfailfirst=1 (env OPENSHOP_DEVJOBFAILFIRST; Increment 13): the FIRST dev job fails (the last one too, with devjobfail=1), so the Downloads screen can
	// show a failed row while other jobs still run and wait.
	bool devJobFailFirst = false;
	// devjobask=1 (env OPENSHOP_DEVJOBASK; M3 Increment 13b, DEBUGTOOLS / dev-hook builds only): the LAST dev job pauses in AwaitingConfirmation at its start
	// through the same gate an Installer job uses (an "Add a new folder?" question for a made-up folder) and waits for the answer. Lets a Refresh with a
	// job question pending be checked with no network (tools/refresh_survival_check.sh).
	bool devJobAsk = false;
	// replaceanswer=yes|no (env OPENSHOP_REPLACE_ANSWER; M3 Increment 19 review, DEBUGTOOLS builds only: ./dev builds that variant by itself, a release build ignores it and
	// logs that): a "Replace ...?" question (the one before queueing, or the job's own) is answered by itself about 3 s after it opened (time to read the log or take a window
	// capture): yes = the Replace button, no = Cancel. Nothing else is ever answered. Every popup of the sequence (one per old app) is answered: "yes" / "no" for all of them, or a list
	// "yes,no" (the 1st question gets yes, the 2nd no; the last entry answers every question after it).
	std::string replaceAnswer;
	bool devJobCommit = false;
	// devjobslug=<slug> (env OPENSHOP_DEVJOBSLUG; Increment 9): the LAST dev job carries this app slug (and walks through the install
	// stages: downloading, checking, unpacking, finishing, instead of one "sleeping" stage), so that app's Detail screen shows
	// the whole life of a job with no network: "Queued · 3rd in line" behind the other dev jobs, the progress capsule, Installed, or
	// (with devjobfail=1) Try again with the failure text. Needs devjobs >= 1. Empty = the dev jobs belong to no app.
	std::string devJobSlug;
	// devjobfailkind=<kind> (env OPENSHOP_DEVJOBFAILKIND): with devjobfail=1, the text the failing job shows: restart or unreadable (the two
	// journal-blocker texts), interrupted, commit (the Installer's texts); anything else = "Dev job failed on purpose.". For seeing the
	// long failure reasons in Detail without damaging a card.
	std::string devJobFailKind;
	// devtoast=<list> (env OPENSHOP_DEVTOAST; Increment 9a): when the first catalog is in, push these toasts with no job behind them:
	// comma-separated installed | updated | deleted | failed | notice | summary<N> | summaryfail<N> | mixed | longname, each of the first five with an
	// optional ":Name" (underscores read as spaces). They are shown one at a time, as the previous one goes.
	// Delete jobs do not exist before Increment 12, so this is how the "deleted" toast is seen.
	std::string devToast;

	// tilt=<degrees> (env OPENSHOP_TILT; M5 H7b, DEBUGTOOLS builds only: ./dev builds that variant by itself): the pointing Remote's roll reads as this angle
	// (positive = clockwise), on the PC too, so the tilted hand can be seen without a Remote. It goes through the same smoothing (core/Tilt.h).
	bool tiltSet = false;
	float tiltDeg = 0;

	// install=<slug> (env OPENSHOP_DEV_INSTALL; M3 Increment 8): once the first catalog is installed, queue an Install job for that app
	// exactly as the UI will (a JobSpec copied from the catalog entry, target = the apps device's root; use appsdevice=usb to target
	// USB). Fires once per launch, not again after a Refresh. Stored as typed (trimmed); App refuses a value that is not a valid slug
	// or not in the catalog, with a log line. Empty = off. Until Increment 8a an install ends after the download is verified.
	std::string installSlug;
	// badmd5=1 (env OPENSHOP_TEST_BAD_MD5): the install= job, and from Increment 9 every job Detail's Download / Try again queues, expects a
	// hash the archive cannot match, so it fails with the "damaged" text and leaves nothing behind (Detail then shows Try again).
	bool testBadMd5 = false;
	// undeclared=<folder> (env OPENSHOP_UNDECLARED; M3 Increment 10, DEBUGTOOLS builds only: ./dev builds that variant by itself and a release
	// ignores it with a log line): the installer treats that one top-level folder as NOT listed by the shop, so an archive that really ships
	// it (gxgeo, wii7800: their hint lists /gxgeo, /wii7800) reaches AwaitingConfirmation with it as an undeclared folder.
	std::string undeclared;
	// stalemd5=<slug>[:<old version>] (env OPENSHOP_STALEMD5; M3 Increment 13, DEBUGTOOLS builds only, ./dev builds that variant by itself): every time a catalog is installed,
	// that app's MD5 in memory gets its first digit changed, as if the catalog (or the SD cache) were out of date. A real Download of it then does not match,
	// the job asks the shop for the app's current data, finds it different, downloads again and installs (log "catalog changed for <slug>: ..."), and the
	// in-memory entry takes the new value. Unlike badmd5=1 (a hash that can never match, so "damaged"), this one heals.
	// With ":<old version>" the app's in-memory VERSION is replaced too (the round 2 check that the refreshed version is what the job, the toast and the index say).
	std::string staleMd5;
	// delete=<slug>[:installed|everything|whole] (env OPENSHOP_DEV_DELETE; M3 Increment 12, DEBUGTOOLS builds only: ./dev builds that variant by itself
	// and a release ignores it with a log line): once the installed-apps scan has answered, queue a Delete job for that app the way the dialogs would
	// after the user said yes: `installed` (the default) = only what OpenShop installed, `everything` = the whole app folder (asked for, the job
	// re-checks that it qualifies), `whole` = a whole-folder delete of an app with no record (the user's confirmed warning). Fires once per launch.
	// This replaces CLICKING through the dialogs and nothing else: the job runs the same planner and the same guards.
	std::string deleteSlug;
	// updateall=1 (env OPENSHOP_DEV_UPDATEALL; DEBUGTOOLS only): once the first scan has answered, press My apps' "Update all" without clicking (App::queueUpdateAll with the
	// Updates rows' targets; the combined question still appears when flagged apps are included). Fires once per launch.
	bool updateAll = false;
	// deletestepms=<ms> (env OPENSHOP_DELETE_STEP_MS; DEBUGTOOLS only): pause this long after every removal step of a Delete job, so a power cut
	// can be staged by hand (stop the emulator in the middle). 0 / unset = off.
	int deleteStepMs = 0;
	// deleteabort=<n> (env OPENSHOP_DELETE_ABORT; DEBUGTOOLS only): after the n-th removal step of a Delete job the process exits at once
	// (std::_Exit, no clean-up of any kind: a power cut as far as the card is concerned). 0 / unset = off.
	int deleteAbortAfter = 0;
	// Exit triggers (M3 Increment 16; env OPENSHOP_QUIT_AFTER, _CLOSE_AFTER, _RESET_AFTER, _POWEROFF_AFTER, _TRIGGER_AT; DEBUGTOOLS only: a release build ignores them with a log
	// line). Each simulates one way of leaving, so the exit paths can be tried without pressing anything (-1 = off, 0 = at once):
	//   quitafter=<ms>     the user presses HOME and chooses Exit in the HOME menu: the same path as the buttons (the exit question, or the "stop them and exit?"
	//                      question while a job is queued or running; the trigger answers it with the Exit button one frame later)
	//   closeafter=<ms>    the window's close button / SDL_QUIT (works while a dialog is open; PC only has a window, but the path is the same on the Wii)
	//   resetafter=<ms>    the console's Reset button (the callback's flag; no question)
	//   poweroffafter=<ms> the console's Power button (the callback's flag; no question; ends in SYS_ResetSystem(SYS_POWEROFF) on the Wii, a plain exit on the PC)
	// The timers count from when the main loop starts, or, with triggerat=<when>, from the first frame the condition holds: job (a user job is running),
	// download (it is downloading), extract, commit (its commit phase), question (a job question is open), delete (a Delete job is running).
	int quitAfterMs = -1, closeAfterMs = -1, resetAfterMs = -1, powerOffAfterMs = -1;
	// batteries=<p1>,<p2>,<p3>,<p4> (env OPENSHOP_BATTERIES; M5 H14b, DEBUGTOOLS): made-up bars for the HOME menu's battery strip, each 0..4
	// or "-" (no Remote); it also shows the strip on the PC. Empty = off.
	std::string batteries;
	// exitcancel=<at>,<hold> (DEBUGTOOLS): HOME and Exit at <at> ms, Cancel <hold> ms later, and HOME again a second after that; -1 = off.
	int exitCancelAtMs = -1, exitCancelHoldMs = 0;
	std::string triggerAt;
	// commitdelayms=<ms> (env OPENSHOP_COMMIT_DELAY_MS; DEBUGTOOLS builds only): a real Install / Update pauses this long inside its commit phase (after the commit
	// journal is written, before the first rename), so an exit during the commit can be tried against a real install. 0 = off.
	int commitDelayMs = 0;
	// commitwaitms=<ms> (env OPENSHOP_COMMIT_WAIT_MS; DEBUGTOOLS builds only): how long an exit waits for a job that is committing before it gives up on the install
	// worker (the default is 30 s). A small value (with devjobcommit / commitdelayms) makes the "worker detached" exit path testable. 0 = the default.
	int commitWaitMs = 0;
	// stepms=<ms> (env OPENSHOP_STEP_MS; every build, M3 Increment 17): how long the install worker extracts before it yields to the main thread and reports
	// progress (Installer::Config::stepBudgetMs; 0 = the built-in default). A shorter budget keeps the frame time and the music steadier during a big extraction,
	// at a small cost in speed. Clamped to 1..1000.
	int stepMs = 0;
	// audiobuf=<samples> (env OPENSHOP_AUDIO_BUF; every build, Increment 17): SDL_mixer's buffer size in sample frames (default 1024 = 21 ms at 48 kHz). The
	// callback chunk equals this (confirmed on the console). A dev knob only: on hardware (Increment 18 Part 3) larger values gave no benefit (2048 about the same or slightly
	// worse by ear, 4096 clearly worse; a likely mechanism is that each refill reads more from the card, not measured). 0 = the default.
	// Only 256, 512, 1024, 2048, 4096 and 8192 are taken.
	int audioBuf = 0;
	// musicram=0 (env OPENSHOP_MUSIC_RAM; every build, Increment 18 Part 3): by default the music file (bgm.mp3 / bgm.ogg, at most 16 MB) is read into memory once
	// and SDL_mixer decodes from there, so the audio thread never waits on the SD card behind the install worker's card I/O (the cause of the crackle on hardware).
	// musicram=0 is a dev-only override that forces reading the music from the card, to test the crackle. A file over 16 MB, or one that cannot be loaded into
	// memory, plays from the card anyway.
	bool musicRam = true;
	// musicdemo=<ms>,<action>,... (env OPENSHOP_MUSIC_DEMO; DEBUGTOOLS builds only, M4 5): every <ms> run the next action: vol:<0-10>, sfx:<0-10>, next,
	// mode:one|inorder|shuffle, track:<entry of the track list>, toggle. The choices are saved on exit like any other.
	std::string musicDemo;
	// bgmpath=<folder> (env OPENSHOP_BGM_PATH; every build, Increment 18 Part 3): look for bgm.mp3 / bgm.ogg in this folder instead of the app's own, so several test
	// copies of the app can share the user's one music file. "" = the app's folder.
	std::string bgmPath;
	// logpath=<file> (env OPENSHOP_LOG_PATH; DEBUGTOOLS builds only, Increment 18 Part 3): write the debug log to this file instead of <app folder>/debuglog.txt (the
	// folder must exist), so the logs of several test copies of the app end up in one folder. Ignored in exit-test mode. "" = the default.
	std::string logPath;
	// logmem=1 (env OPENSHOP_LOG_MEM; DEBUGTOOLS builds only, Increment 18 Part 4): the debug log is kept in memory and written to the file only when a job window
	// closes, at the exit steps and at exit, so the log itself does no card access during a measured run (perf=1 shows the "log pump" phase separately either way).
	// If the app crashes first, the lines still held are lost. 0 = write every frame (the default).
	bool logMem = false;
	// exitwatch=1|2 (env OPENSHOP_EXIT_WATCH; DEBUGTOOLS Wii builds only, Increment 18): exit watchdog. The handover brackets libogc's reset functions with
	// counters and starts a high-priority thread that records "t_ms stage passes" in sd:/apps/OpenShop/exitwatch.txt for 10 s. 1 = after the baseline record
	// it writes only when the stage is still 0 after 1 s or the reset is still running 1 s after the baseline (then at every tick, 500 ms), so a normal
	// exit, which is over long before, writes nothing more; 2 = it writes at every tick. 0 = off (the default). Not started in exit-test mode (the screen-colour probe is used there).
	int exitWatch = 0;
	// exittest=1 (env OPENSHOP_EXIT_TEST; DEBUGTOOLS builds only, Increment 18): exit-test mode, see core/ExitTest.h. Every launch is a numbered run: it increments
	// sd:/apps/OpenShop/exittest/counter.txt, logs to exittest/run-NNN-debuglog.txt (a run number whose log already exists is skipped, so no file is overwritten; no new files past run 200),
	// draws a small "Exit test - run N" label (top-left) on every screen, and shows the screen-colour exit probe (Platform.h) at the handover. The SD watchdog is NOT started in this mode.
	bool exitTest = false;
	// exitprobehold=<ms> (env OPENSHOP_EXIT_PROBE_HOLD; DEBUGTOOLS, with exittest=1; Increment 18 round 6): the exit probe sleeps this long in its BLUE stage, before
	// exit() / SYS_ResetSystem, so a screenshot of the colour screen can be taken (Dolphin). 0 = off (the default; never in the hardware kit). Clamped to 60000.
	int exitProbeHold = 0;

	static DevOptions load(const std::string& dataDir);
	// Parses the devstart file text into `o`. Exposed separately so it can be tested without files.
	static void parseFile(const std::string& text, DevOptions& o);
	// Parses a `fail` value into failStartup / failRefresh.
	static void parseFail(const std::string& val, DevOptions& o);
	std::string describe() const;
	// Only the options that differ from a normal launch, e.g. "mock=1 fail=startup"; "" when none is set. Used for the
	// one warning line a normal build logs when a devstart file or the environment changed its behaviour.
	std::string active() const;
};
