#pragma once
#include <algorithm>
#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "catalog/Catalog.h"
#include "catalog/CatalogLoader.h"
#include "catalog/LoadTracker.h"
#include "core/DevOptions.h"
#include "core/Diag.h"
#include "core/HomeMenu.h"
#include "core/I18n.h"
#include "core/QuitFlow.h"
#include "core/Settings.h"
#include "core/Tilt.h"
#include "gfx/Gfx.h"
#include "gfx/IconCache.h"
#include "gfx/Text.h"
#include "gfx/TextSize.h"
#include "install/AppsDevice.h"
#include "install/InstalledIndex.h"
#include "install/FreshApps.h"
#include "install/Installer.h"
#include "install/Jobs.h"
#include "install/Messages.h"
#include "install/MyAppsRows.h"
#include "install/ProgressText.h"
#include "install/ScanRunner.h"
#include "net/NetSelfTest.h"
#include "net/Worker.h"
#include "ui/ToastFeed.h"
#include "ui/Toasts.h"
#include "ui/Transition.h"
#include "ui/Ui.h"
#include "ui/Widgets.h"

class App;

class Screen {
public:
	virtual ~Screen() = default;
	virtual void draw(App& app, Ui& ui) = 0;
	// HOME was pressed while this screen is on top and no dialog or HOME menu is up. Return true if the screen handled it;
	// otherwise App opens the HOME menu.
	virtual bool handleHome(App&) { return false; }
	// The Downloads screen (Increment 13): openDownloads() does nothing while it is already the top screen.
	virtual bool isDownloads() const { return false; }
};

struct Dialog {
	enum class Kind { Message, Progress };
	Kind kind = Kind::Message;
	std::string title, message;
	std::vector<std::string> buttons{trc("button.ok")};
	int cancelIndex = 0;                 // Message dialogs: the button B / Back chooses
	int primaryIndex = -1;               // drawn as the blue button
	int destructiveIndex = -1;           // drawn as the red button (confirming a deletion); wins over primaryIndex
	// Message dialogs (Increment 10's confirm dialogs): `warning` is a second paragraph in the warn colour below `message`, `footnote` a small
	// muted last line ("Installs to: SD card"). `focusIndex` >= 0 is the button focused for D-pad / keyboard users at once (Cancel, so a
	// warning is never confirmed by an A press that was meant for something else); it wins over primaryIndex, which then only colours.
	// `maxBodyLines` caps the wrapped `message`.
	std::string warning, footnote;
	bool warningFirst = false; // the warning line is drawn above the message (the install questions: the orange system-memory warning leads)
	// `lead` (Increment 12's no-record Delete warning) is a muted warning line ABOVE the message: a warn-coloured icon and normal text, never red.
	std::string lead;
	// Buttons stacked full width, one under another (Delete's scope dialog: three labels do not fit side by side at 640 px). D-pad Up / Down and
	// the pointer move between them.
	bool stacked = false;
	int focusIndex = -1;
	int maxBodyLines = 6;
	int bodyPt = textsize::pt(textsize::Role::Control); // the message's font size (the replace question uses replaceBodyPt())
	bool noTrim = false;                 // the message is never shortened to fit maxBodyLines (the replace question must show everything that is removed; the caller checked it fits)
	bool normalSize = false;             // Large text (M4 9): draw at Normal size (a replace question that only fits there)
	// Dialogs raised for a job's question (App::raiseConfirmDialog) only: `ownerJob` is the job they belong to (pollConfirmation closes
	// only a dialog it owns, never a user-opened one) and `armDelayMs` makes the dialog ignore Confirm and pointer clicks for that long
	// after its first drawn frame (install::confirmArmed), so a press meant for the screen underneath cannot answer it. B / Back still
	// cancels. User-opened dialogs keep both at 0 and answer at once.
	install::JobId ownerJob = 0;
	uint32_t armDelayMs = 0;
	uint32_t armAtMs = 0; // set by drawDialog on the first frame
	// Delete's scope dialog (Increment 12 review M1): pointer clicks are ignored until the pointer has moved since the dialog's first frame (armPx/armPy: where it was then);
	// `idBase` is added to the buttons' ids, so a focus or hover remembered from the dialog before it cannot carry over.
	bool needPointerMove = false;
	uint32_t idBase = 0;
	float armPx = 0, armPy = 0;
	bool armPointerValid = false, pointerMoved = false;
	// Called with the chosen button's index when a Message dialog closes. Never called for a cancel; see onCancel.
	std::function<void(int)> onChoose;
	// The focus handed to a button for the D-pad makes no hover tick (the exit questions: the press that raised them has its sound).
	bool quietFocus = false;
	// Progress dialogs: the bar's fill (0..1), set by whoever owns the work (nothing advances it by itself). Nothing opens one today;
	// Increment 16's "Finishing up..." wait at exit is the planned user. Installs show their progress inline on Detail instead.
	float progress = 0;
	// Progress dialogs: show a Cancel pill (and let B cancel). Cancelling closes the dialog and calls onCancel,
	// never onChoose. onCancel is also called if the dialog is dropped by App::resetTo while still in progress,
	// so whoever started the work always hears that it should stop.
	bool cancellable = false;
	std::function<void()> onCancel;
	// Background music is paused while this dialog is open and resumes when it closes (by any path).
	bool pausesMusic = false;
	// The "Downloads are in progress. Stop them and exit?" question (Increment 16): a second exit request (the window's close button) does not open another one.
	bool stopQuestion = false;
};

class App {
public:
	App() = default;
	// `catalog` and `ui` are references into this object, so a copy would point at the original.
	App(const App&) = delete;
	App& operator=(const App&) = delete;

	Gfx gfx;
	Text text;
	Ui ui{gfx, text};
	tilt::Filter tilt_; // the hand's smoothed roll (M5 H7b)
	// The catalog is read-only for everyone except installCatalog().
	//
	// INVARIANT: it is replaced only while the LoadingScreen App recorded for the current load is the only screen
	// and no screen change is pending (catalogInstallRefusal), at startup and on every Refresh. Every holder of
	// `const AppEntry&` / `const AppEntry*` is a Screen (DetailScreen holds a `const AppEntry&`, ListScreen and
	// SearchScreen hold `const AppEntry*` lists, HomeScreen only borrows `featured()` within a frame), and the reset
	// to the LoadingScreen destroys all of them first, so nothing can dangle. Background work (worker jobs, the
	// IconCache, M3's installs) never holds catalog pointers: it copies what it needs and refers to apps by slug.
	// `catalog` is a const reference so the compiler enforces the read-only part. catalogGeneration() counts the
	// accepted installs, for caches keyed on catalog content.
	//
	// A refresh that keeps the user's place (out of scope) would need the alternatives instead: every holder stores
	// a slug and re-resolves with `catalog.find(slug)` each draw (pop if it is gone), or screens hold
	// `std::shared_ptr<const Catalog>` snapshots so old screens keep the catalog they were built from alive.
	const Catalog& catalog{catalog_};
	DevOptions opts; // parsed once in init()

	// The one network worker (started in init(), stopped first thing in shutdown()). The catalog loader submits to it. Its
	// rules, including "jobs never hold catalog pointers", are in net/Worker.h. If start() failed, running() is false
	// and submit() returns 0: callers must show an error instead of waiting on a job that will never run.
	net::Worker& worker() { return worker_; }
	// App icons (Increment 11): textures keyed by slug, fed by Icon jobs on the worker. Null before init() and after
	// shutdown(); Ui::icons points at it for the widgets.
	IconCache* icons() { return icons_.get(); }

	bool init(int argc, char** argv);
	void run();
	void shutdown();
	// Copies the live choices into settings_ and writes settings.ini if anything changed (nothing to write: no file access).
	// Runs on every way out, and when "Show apps on" changes. Returns false if a needed write failed.
	bool saveSettings();
	const Settings& settings() const { return settings_; } // the stored choices (the Settings screen shows the saved music choice while there is no music file)
	// "Check downloads" (M4 28a): applies at once in memory, for the jobs queued from now on; saveSettings() writes it.
	void setCheckDownloads(bool on);
	// The two Catalog settings (M4 27): changed in memory only; applyBrowseFilter() puts them into effect and saveSettings() writes them.
	void setShowDeprecated(bool on);
	void setShowUnsupported(bool on);
	// "Reset to defaults" (M4 6): the saved choices go back to their defaults and the sound follows at once ("Show apps on" stays). It is saved at
	// once (saveSettings); the Catalog filters still take effect when Settings is left.
	void resetToDefaults();
	// "Debug overlay" (M4 2): applies from the next frame; saveSettings() writes it.
	void setDebugOverlay(bool on) { settings_.debugOverlay = on; }
	// "Text size" (M4 9): only the saved choice changes; the running size is the one set at start-up.
	void setLargeText(bool on) { settings_.largeText = on; }
	// Sets the catalog's browsing filter from the settings and the console. Called when Settings is left and for every installed catalog. No refetch.
	void applyBrowseFilter();
	// After shutdown() returned (it does not when a worker was given up on): destroys the App with the debug log still open, as a logged step. See App.cpp.
	static void destroy(std::unique_ptr<App>& app);
	// The one handover to the loader: the colour probe (exit-test mode) or the exit watchdog (exitwatch=), closes the debug log, then powers off (End::PowerOff: the Wii parks, it never returns) or
	// RETURNS: main() returns and the standard exit() runs (the detached path's shutdown() does its own _exit). See App.cpp.
	static void handOver(quitflow::End end);
	// What shutdown() decided (quitflow::planExit); main() reads it before the App is destroyed.
	const quitflow::ExitPlan& exitPlan() const { return exitPlan_; }

	void push(std::unique_ptr<Screen> s, Transition t = Transition::Fade);
	void pop(Transition t = Transition::Fade);
	// False while a transition is fading out, when push/pop/resetTo would be ignored or refused.
	bool canChangeScreen() const { return fadeDir != 1; }
	bool dialogOpen() const { return dialog.has_value(); }
	// The HOME menu (M5 H14a) is drawn over the current screen (open, or still closing).
	bool homeMenuOpen() const { return menu_.visible(); }
	// Fades to white, drops every screen (and any open dialog, calling a Progress dialog's onCancel), shows `s`
	// as the only screen and fades in. With openDevStart the --screen target is pushed on top of it while the
	// screen is still white. Returns false (nothing happens, `s` is discarded) while another transition is
	// fading out; check canChangeScreen() first or retry next frame.
	[[nodiscard]] bool resetTo(std::unique_ptr<Screen> s, bool openDevStart = false);
	// The only way to set the catalog. Refuses (LOG, returns false) unless the recorded LoadingScreen is the only
	// screen, no screen change is pending and `token` is the one beginLoad() last returned (see LoadTracker /
	// catalogInstallRefusal). Each accepted install bumps catalogGeneration(). `fetchedFromNetwork` is false for a
	// catalog served from the SD cache (Increment 10): only a network fetch restarts the Refresh rate limit.
	[[nodiscard]] bool installCatalog(Catalog&& c, uint32_t token, bool fetchedFromNetwork);
	// The LoadingScreen calls this each time it starts a load (first draw, Retry) and passes the token to
	// installCatalog, so a loader that a Retry replaced can't install. `from` must be the calling screen.
	uint32_t beginLoad(const Screen* from);
	// 0 before the first install, then +1 for every accepted install.
	uint32_t catalogGeneration() const { return loads.generation(); }
	// The Refresh button's action: reloads the catalog through the LoadingScreen and lands on [Home] (no --screen
	// target). Does nothing (and logs why) unless a catalog is installed, no transition is fading out and no dialog
	// is open. A Refresh within kRefreshMinIntervalSec of the last successful fetch skips the network but takes the
	// same route. Returns true if the refresh started.
	bool refreshCatalog();
	// "Show apps on" (Increment 2b). The root of the device apps are shown from and installed to this session ("" = no SD
	// card and no USB drive: installs are refused). Replaces any argv[0]-derived install root. By value: never concatenate
	// onto an empty root (check hasAppsDevice()), and copy it into the JobSpec at queue time.
	std::string appsRoot() const { return appsDevice_.root(); }
	bool hasAppsDevice() const { return appsDevice_.hasAppsDevice(); }
	unsigned appsDeviceEpoch() const { return appsDevice_.epoch(); }
	install::Device appsDevice() const { return appsDevice_.resolved(); }
	install::Device savedAppsDevice() const { return appsDevice_.saved(); }
	install::Fallback appsDeviceFallback() const { return appsDevice_.fallback(); }
	bool appsSdMounted() const { return appsDevice_.sdMounted(); }
	bool appsUsbMounted() const { return appsDevice_.usbMounted(); }
	bool appsDeviceSaveFailed() const { return appsDevice_.saveFailed(); }
	bool jobsBusy() const { return jobs_.busy(); }
	// Saves the choice and switches to it. Refused (with a UI-ready `reason`) when the device is not mounted or while a job is queued or
	// running (Jobs::busy: a Scan job does not count). SwitchedNotSaved: switched for this session but the save failed (UI: "Couldn't
	// remember this choice"). A switch clears the InstalledIndex and queues a new Scan for the selected device (the Home pill reads
	// "Checking..." again); the scan of the old device, if one is out, is cancelled and its result dropped by epoch. `persist` false (the
	// dev option appsdeviceswap=1) switches for this session only. Main thread only.
	install::AppsDeviceSetting::SetResult setAppsDevice(install::Device dev, std::string* reason = nullptr, bool persist = true);
	install::AppsDeviceSetting& appsDeviceSetting() { return appsDevice_; }
	// The job system (Increment 7). Owned here, so it outlives every screen and every Refresh (resetTo and refreshCatalog() never
	// touch it). Main thread only; screens read jobs().snapshot() and never hold anything from it across frames.
	install::Jobs& jobs() { return jobs_; }
	// Queues an Install job for `app` on the apps device (M3 Increment 8; the UI's Download button arrives in Increment 9). Copies the
	// entry into a JobSpec, runs the queue-time pre-flight (the job runs it again when it starts) and adds the job. False with a
	// UI-ready `why` when it was refused (can't be installed, no SD card or USB drive, network known down, job system not running).
	// Free space is NOT checked here (statvfs took ~900 ms on a real card): the job checks it when it starts, and a NoSpace refusal
	// shows up as a Failed job in Downloads with the same wording. `devBadMd5` is the OPENSHOP_TEST_BAD_MD5 hook. Main thread only.
	// (Increment 10) An app with WRITES_TO_NAND or DEPRECATED is not queued yet: ONE confirm dialog opens (Cancel focused) and true is
	// returned; the job is queued only if the user confirms (from copied values: the app is looked up again by slug). A refusal found
	// then is shown as a notice titled "Can't download <name>". False while another dialog is open.
	bool queueInstall(const AppEntry& app, std::string* why = nullptr, bool devBadMd5 = false);
	// Detail's "Try again" (Increment 9): like queueInstall, but the new job replaces the Failed history entry `failedId` (Jobs::retry),
	// re-resolved from `app` (the caller looked the slug up in the catalog again). If `failedId` is no longer a Failed history entry
	// (Clear finished) it simply queues a new job.
	// `kind` is the failed job's kind (an Update that failed is retried as an Update).
	bool retryInstall(install::JobId failedId, const AppEntry& app, std::string* why = nullptr, bool devBadMd5 = false,
	                  install::JobKind kind = install::JobKind::Install);
	// Updates the installed `app` on the apps device (M3 Increment 11): the same queue-time path as queueInstall (pre-flight, the combined
	// flag confirmation, a copied JobSpec), as an Update job. Detail's "Update to v..." pill and My apps' Update (Increment 14a) call it.
	bool queueUpdate(const AppEntry& app, std::string* why = nullptr, bool devBadMd5 = false);
	// Delete (M3 Increment 12). Detail's Delete pill (and, in Increment 14a, My apps' "Delete folder") call this with the app they show. It never
	// touches the card: it checks the InstalledIndex, then asks the user (dialog 1; for an app with a record whose folder qualifies for it, dialog 2
	// "How much should be deleted?"), and only then queues a Delete job (a copied JobSpec). Returns false, with a notice dialog open (or `why`
	// set when a dialog is already open), when it refused.
	struct DeleteTarget {
		std::string slug;      // the app; empty for a "Not in catalog" folder
		std::string name;      // what the dialogs call it
		std::string dir;       // for slug == "": the folder under apps/
		bool inCatalog = true; // "You can download it again later."
		std::string sizeText;  // "34.0 MB" or ""
		// Downloads' Retry of a failed Delete (Increment 13): the Failed history entry this question replaces. Dropped from the history when the new
		// job is queued; left alone when the user cancels the question.
		install::JobId replaces = 0;
	};
	bool requestDelete(const DeleteTarget& t, std::string* why = nullptr);
	// True once after a Delete dialog was cancelled (button or B): DetailScreen puts the focus back on its Delete pill.
	bool takeDeleteCancelled() { const bool b = deleteCancelled_; deleteCancelled_ = false; return b; }
	// Which apps are on the apps device and their versions (Increment 11); ready() once the Scan job has answered. Plain values: screens
	// ask by slug every frame and never keep the pointer. Main thread only.
	const install::InstalledIndex& installed() const { return index_; }
	// The Home "My apps" pill's badge: "Checking..." until the first scan of the apps device has answered, then "N update(s)" when N > 0,
	// otherwise "". Empty too when there is no apps device.
	std::string myAppsBadge() const;
	// Toasts (Increment 9a): App-owned, fed from the Jobs snapshot once per frame, drawn after the screen, under the dialog and the white fade. They
	// outlive screens and Refresh. Main thread only.
	toasts::Toasts& toasts() { return toasts_; }
	// HomeScreen calls this on every frame it draws; the first one raises the apps-device fallback notice (once per session).
	void homeShown();
	// Starts the pending-quit state (Increment 16): no question is asked (the caller already knows the user wants to leave). Queued jobs are dropped, what
	// can be cancelled is cancelled, and the main loop keeps drawing (a "Finishing up..." dialog after 300 ms) until the install worker is joined or
	// given up on; then run() returns and shutdown() tears the rest down. Use quitPrompt() to ask first.
	void quit();
	// Window close (PC: the close button, SDL_QUIT) and the console's Reset / Power buttons all end up in the same pending-quit state; see core/QuitFlow.h.
	// What the exit turns into once everything is torn down: return to the loader, or SYS_ResetSystem(SYS_POWEROFF) (main() acts on it after shutdown()).
	quitflow::Kind exitKind() const { return quit_.kind(); }
	bool exitPending() const { return quit_.pending(); }
	// A dialog opened while the LoadingScreen is on top (App's exit question) must never capture `AppEntry` pointers or
	// references: the catalog may be replaced underneath it, and the handover to Home waits for the dialog and the HOME menu.
	void showDialog(Dialog d);
	// The HOME menu's Exit / Home's Exit button: "Exit OpenShop?" with nothing to stop, "Downloads are in progress. Stop them and exit?" while a user job is queued or running
	// (Increment 16); ignored while an exit is already pending.
	void quitPrompt();
	// "Leave now, no menu": nothing in line -> the exit starts at once; a user job queued or running -> the stop question first (same route as the window's close
	// button). For screens that exit without an "Exit OpenShop?" menu (the loading error screen).
	void quitOrAsk();

	// The top bar every browsing screen draws instead of calling drawTopBar directly: fills in which action
	// buttons are visible (none by default; `topbar=all` previews all three), draws, and dispatches a click.
	// `hide` keeps a button off this screen (e.g. Downloads on the Downloads screen itself).
	void topBar(Ui& ui, std::string_view title, std::string_view subtitle = {},
	            std::initializer_list<TopBarAction> hide = {});
	// Where the top-bar buttons lead. The Downloads button opens the Downloads screen (Increment 13; ignored while a transition runs or when it
	// is already open); The Settings button opens the Settings screen (openSettings; ignored while a transition runs or when it is already open). Refresh goes to refreshCatalog().
	void openDownloads();
	// The Downloads screen calls this on every frame it draws: the failures in the history are now seen, so the button's warn badge clears (Increment 13a).
	// `upTo` = the newest Failed job id among the rows the screen DREW this frame (install::newestFailedInRange; 0 = none): failures on a page not drawn yet stay
	// unseen (review L2). Rows are newest first, so everything newer than `upTo` was drawn on this page or an earlier one.
	void markDownloadsSeen(install::JobId upTo) { downloadsSeenFailed_ = std::max(downloadsSeenFailed_, upTo); }
	install::JobId downloadsSeenFailed() const { return downloadsSeenFailed_; }
	void openSettings();
	// Home's "My apps" pill (Increment 14): pushes the My apps screen (ignored while a transition runs).
	void openMyApps();
	// My apps' "Update all (N)" (Increment 14a). `slugs` are the apps the screen counted (its Updates rows without a job in the line). Each is checked again
	// here: still in the catalog, still `updatable` in the index, not in line, queue-time pre-flight. Apps that pass go through the SAME path as Detail's Update
	// (queueInstallImpl: copied JobSpec, the apps device). WRITES_TO_NAND / DEPRECATED apps among them raise ONE combined confirmation (Cancel focused) before
	// anything is queued; Cancel queues nothing. Refusals of the batch come back as ONE notice. False (nothing done) while another dialog is open.
	bool queueUpdateAll(const std::vector<std::string>& slugs);

private:
	void drawDialog();
	// The debug overlay (M4 2). Called only while the setting is on, above everything but the pointer: takes this frame's time, rebuilds the lines
	// once a second and draws them. No focus, no input.
	void drawDebugOverlay(double frameMs);
	diag::Overlay overlay_;
#ifdef OPENSHOP_DEBUGTOOLS
	void drawTestText(); // testtext= (M4 14): the text panel; logs what the first fallback use cost, once
	bool testTextMeasured_ = false;
	// animdemo= (M4 17 and 18, AnimDemo.cpp): plays the animations by itself.
	void animDemoTick(Input& in);
	void animDemoFrame(double rawMs);
	void drawAnimDemo();
	struct AnimMeasure { const char* name = ""; int left = 0, slow = 0, text = 0, textMax = 0; double sum = 0, worst = 0, drawWorst = 0; };
	AnimMeasure animMeasure_;
	size_t animStep_ = 0;
	uint32_t animAt_ = 0; // when the last step ran (0 = not started)
	bool animOver_ = false;
	std::string animLabel_;
	void musicDemoTick(); // musicdemo= (M4 5)
	size_t musicDemoStep_ = 0; // actions run so far
	uint32_t musicDemoAt_ = 0; // when the last one ran (0 = not started)
#endif
	// ---- leaving (Increment 16) ----
	bool jobsActive() const { return jobs_.snapshot().active > 0; } // a user job is queued or running
	void homeButton();     // HOME with no dialog up: closes the menu, or lets the top screen take it, or opens the menu
	// The HOME menu (M5 H14a), over whatever screen is up. Only HOME closes it; its Exit button is homeMenuExit(), which asks with quitPrompt().
	void openHomeMenu();
	void closeHomeMenu();
	void homeMenuExit();
	void drawHomeMenu();   // the overlay and, over it, the dialog
	homemenu::State menu_;
	battery::Poller batteries_;
	std::optional<battery::Slots> forcedBatteries_; // batteries= (DEBUGTOOLS)
	battery::Slots loggedBatteries_{};
	void pollBatteries();  // only while the menu is open
	void openExitMenu();
	void askStopQuestion();
	void exitRequested(quitflow::Source src); // the one door: HOME, window close, Reset, Power all come through the routing table in core/QuitFlow.h
	void beginQuit(quitflow::Kind k);
	bool quitTick(); // once per frame while pending; true when the main loop should end now
	void systemTick(); // the Reset / Power flags and the dev exit triggers
	void devExitTick();
	void devAnswerTick();     // replaceanswer= (DEBUGTOOLS builds): answers a "Replace ...?" question by itself
	size_t devAnswerCount_ = 0;     // how many questions replaceanswer= has answered so far
	bool devAnswerYes() const;
	std::vector<std::string> devAnswers_; // replaceanswer= split at the commas, once
	uint32_t devAnswerSeenMs_ = 0; // when that question was first seen (0 = none open)
	quitflow::QuitFlow quit_;
	bool devExitStarted_ = false, devExitQuit_ = false, devExitClose_ = false, devExitReset_ = false, devExitPower_ = false, devExitHomeLogged_ = false;
	quitflow::ExitPlan exitPlan_; // set by shutdown(); main() acts on it (destroy the App or not, then handOver(plan.end))
	bool devExitAnswer_ = false; // quitafter: answer the question / menu with its Exit button one frame after it opened
	bool devCancelOpened_ = false, devCancelDone_ = false, devCancelClosed_ = false; // exitcancel=: the question was opened / cancelled / the menu closed,
	uint32_t devCancelOpenedMs_ = 0;                       // and when it was opened
	uint32_t devExitBaseMs_ = 0; // 0 = the trigger condition has not held yet
	// Closes the dialog without a button choice: a Progress dialog's onCancel is called; a Message dialog is dropped without
	// calling onChoose.
	void dropDialog();
	void openDevStartScreen();
	void autoRefreshTick();
	void startIconPrune();

	Catalog catalog_;
	Settings settings_; // settings.ini (M4 3a); declared before appsDevice_, which saves through it
	install::AppsDeviceSetting appsDevice_;
	// Declared before worker_: shutdown() stops it explicitly and first; the install worker does disk work only.
	install::Jobs jobs_;
	net::Worker worker_{net::defaultTransportFactory()};
	// The Install runner (Increment 8). Only holds shared state and the worker's address; the runner is registered with jobs_.
	std::unique_ptr<install::Installer> installer_;
	bool devInstallDone_ = false; // the install=<slug> dev trigger fires once per launch
	bool devInstallPending_ = false;
	bool devInstallListed_ = false;                // install=a,b (DEBUGTOOLS): the slugs, one queued per frame
	std::vector<std::string> devInstallQueue_;
	void devInstallTick();
	void devInstallRun(); // the queueing itself, once the first scan has answered: an Update when the apps device already has the app
	void devUpdateAllRun(); // updateall=1 (DEBUGTOOLS builds only): presses My apps' Update all once, after the first scan
	bool devUpdateAllDone_ = false;
	void devDeleteRun(); // delete=<slug>[:scope] (DEBUGTOOLS builds only), once the first scan has answered
	install::DeleteDamage deleteDamage() const; // what is damaged on the apps device (the index's last scan), for Delete's whole-folder-only mode
	bool queueDeleteJob(const std::string& slug, const std::string& name, const std::string& dir, install::DeleteScope scope, bool whole,
	                    const std::vector<std::string>& everythingDirs, install::Device shown, std::string* why, install::JobId replaces = 0);
	bool devDeleteDone_ = false;
	install::JobId downloadsSeenFailed_ = 0; // the highest Failed job id Downloads has shown (the button's warn badge is for newer ones)
	bool deleteCancelled_ = false;
	// A quiet re-scan after a finished Install / Update / Delete refreshes the index's per-app Delete facts (Increment 12).
	bool refreshWanted_ = false;
	install::JobId refreshJob_ = 0;
	// The stale-catalog refresh (user decision 2026-12-03): once per frame, the download facts that install jobs learned from the shop's current catalog
	// (Installer's FreshBox) are applied to the matching entry IN PLACE (url, md5, sizes, version: no vector changes, so nothing a screen holds moves; the
	// index is re-matched when a version changed). The SD cache was already updated by the net job. The next full load replaces the catalog anyway.
	void pollFreshApps();
	std::shared_ptr<install::FreshBox> fresh_ = std::make_shared<install::FreshBox>();
	bool refsDirty_ = false;
	void devToastTick(); // devtoast=<list>: queues the listed toasts once, when the first catalog is in
	void devToastFeed(); // and feeds them to the model one at a time
	std::deque<std::string> devToastItems_;
	void pollJobToasts(); // one toast per Done / Failed user job the snapshot's history shows for the first time
	toasts::Toasts toasts_;
	bool fallbackToastDone_ = false;
	bool devToastDone_ = false;
	struct BatchItem {
		std::string slug;
		uint32_t flags = 0; // the confirmable flags the user was shown (queued with exactly these confirmed)
	};
	void runUpdateAll(const std::vector<BatchItem>& items, std::vector<install::UpdateFailure> failed, install::Device shown, bool confirmed);
	// `confirmedReplace` (Increment 19): the slugs of the installed apps the user agreed to REPLACE (they own a folder this app needs; see replaceOwnersOf). An owner
	// that is not in it raises ONE confirm dialog (Cancel focused) and nothing is queued until Replace is chosen; `batch` (Update all) never asks: such an app is left out
	// with the reason in `why`. The job re-checks everything on the card and refuses when anything differs from what was agreed to.
	bool queueInstallImpl(const AppEntry& app, install::JobId retryOf, std::string* why, bool devBadMd5, uint32_t confirmedFlags = 0,
	                      install::JobKind kind = install::JobKind::Install, const std::vector<std::string>& confirmedReplace = {}, bool batch = false);
	// The installed-apps index (Increment 11), once per frame after Jobs::update(): refreshes the catalog side of the matching on a
	// catalogGeneration() change (no rescan), starts a Scan when the apps device changed (start-up included), applies a scan result, and
	// lets finished Install / Update jobs update the index directly.
	void indexTick();
	void startScan();
	void pollScan();
	void pollJobIndex();
	install::CatalogRefs buildRefs() const;
	install::InstalledIndex index_;
	std::shared_ptr<install::ScanMailbox> scanBox_ = std::make_shared<install::ScanMailbox>();
	install::CatalogRefs refs_;
	uint32_t refsGeneration_ = 0;
	bool scanStarted_ = false;       // a scan has been started for scanEpoch_
	unsigned scanEpoch_ = 0;         // the apps-device epoch it was started under
	install::JobId scanJob_ = 0;
	uint32_t scanQueuedMs_ = 0;
	install::JobId lastIndexJob_ = 0; // the newest finished job id the index has looked at
	bool swapDone_ = false;          // appsdeviceswap=1 fires once, after the first scan
	// The post-validation question (Increment 10): the worker's AwaitingConfirmation job, from the snapshot, once per frame.
	void pollConfirmation();
	void raiseConfirmDialog(const install::JobView& v);
	// Declared after the worker: its jobs only hold shared state, but it is destroyed (textures freed) first anyway.
	std::unique_ptr<IconCache> icons_;
	bool iconsPruned_ = false; // the startup prune of icons of apps that left the catalog was started
	// Dev-only (nettest= in devstart); null normally. Declared after the worker so it is destroyed first.
	std::unique_ptr<net::NetSelfTest> netTest_;
	// Which LoadingScreen may install, the load token, the generation and the last network fetch (host-tested).
	LoadTracker loads;
	uint32_t homeSinceMs_ = 0; // autorefresh dev hook: when Home became the only screen (0 = not now); with autorefreshany=1, when the top screen appeared
	const Screen* homeScreen_ = nullptr; // ... and which one (compared only, never dereferenced)
	std::vector<std::unique_ptr<Screen>> stack;
	std::unique_ptr<Screen> pendingPush;
	std::unique_ptr<Screen> pendingReset;
	bool resetOpensDevStart = false;
	bool pendingPop = false;
	float fade = 1.0f; // 1 = fully white
	Transition fadeType = Transition::Fade; // of the change that fadeDir == 1 is leading to
	int fadeDir = -1;  // +1 fading out to white, -1 fading in
	std::optional<Dialog> dialog;
	float dialogAnim = 0;
	bool quitRequested = false;
};

// Sort orders shared by the screens that open lists.
inline const std::vector<SortMode> kAllSorts = {SortMode::Popular, SortMode::Newest, SortMode::Name};
inline const std::vector<SortMode> kSearchSorts = {SortMode::Relevance, SortMode::Popular, SortMode::Newest};

// Screens
// `opts.mode` selects the startup look (error screen with Retry / Exit) or the Refresh look ("Press B to cancel").
std::unique_ptr<Screen> makeLoadingScreen(const LoaderOptions& opts);
// A failed Refresh: Home shows "Couldn't refresh" on its first frame after the fade-in. Copied strings only.
struct RefreshNotice {
	std::string reason;    // describe()-style reason
	std::string fetchedAt; // formatted date of the catalog that stays in use
};
std::unique_ptr<Screen> makeHomeScreen(std::optional<RefreshNotice> notice = std::nullopt);
// The apps a list shows. It is asked again whenever the catalog's view changes (Catalog::viewGeneration), so it must not capture entry pointers.
using ListSource = std::function<std::vector<const AppEntry*>(const Catalog&)>;
std::unique_ptr<Screen> makeListScreen(std::string title, ListSource source,
                                       std::vector<SortMode> sorts, SortMode initial,
                                       std::string emptyMessage = {}); // empty = "No apps here yet."
std::unique_ptr<Screen> makeDetailScreen(const AppEntry& app);
std::unique_ptr<Screen> makeSearchScreen();
// The Downloads screen (Increment 13): NOW / UP NEXT / FINISHED from Jobs::snapshot(). App::openDownloads() pushes it.
std::unique_ptr<Screen> makeDownloadsScreen();
// The Settings screen (M4 Increment 4b): App::openSettings() pushes it. One row per setting. `start` is for the dev start screens: "settingsend"
// opens it scrolled to the end, "settingsreset" with the Reset question (both DEBUGTOOLS builds only).
enum class SettingsStart { Top, End, Reset };
std::unique_ptr<Screen> makeSettingsScreen(App& app, SettingsStart start = SettingsStart::Top);
// The Music screen (M4 Increment 6): the player, pushed by the Settings "Music" row.
std::unique_ptr<Screen> makeMusicScreen(App& app);
// The "Music source" picker (M4 Increment 6), pushed from the Music screen.
std::unique_ptr<Screen> makeMusicPickerScreen();
std::unique_ptr<Screen> makeHelpScreen();
std::unique_ptr<Screen> makeCreditsScreen();
std::unique_ptr<Screen> makeLicensesScreen();
// The My apps screen (Increments 14 and 14a): the apps on the apps device, Updates / All installed, Update all. App::openMyApps() pushes it.
std::unique_ptr<Screen> makeMyAppsScreen();
#ifdef OPENSHOP_DEBUGTOOLS
// Debug builds only: the on-screen network test bench (screens/NetTestScreen.cpp). Opens at startup; Minus on Home.
std::unique_ptr<Screen> makeNetTestScreen();
// Debug builds only (M4 Increment 4a): a preview of the Settings row widgets. `./dev --screen widgets`.
std::unique_ptr<Screen> makeWidgetsPreviewScreen();
// Debug builds only (M5 H6a): the button glyphs at every size (screens/GlyphsScreen.cpp). `./dev run --screen glyphs`.
std::unique_ptr<Screen> makeGlyphsScreen();
// Debug builds only (M5 H15a): the sound-test screen (screens/SfxTestScreen.cpp). `./dev run --screen sfxtest`; `demo` = sfxdemo=1.
std::unique_ptr<Screen> makeSfxTestScreen(bool demo);
#endif
