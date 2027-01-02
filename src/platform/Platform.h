#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/Console.h"
#include "core/FileUtil.h"
#include "core/Input.h"

namespace platform {
// One storage device. `root` is the prefix every path on it starts with: "sd:" / "usb:" on the Wii, the OPENSHOP_SD /
// OPENSHOP_USB folders on the PC, made ABSOLUTE and lexically normalised (defaults <cwd>/sdcard and <cwd>/usbdrive; symlinks are not resolved:
// a "./" root would put a "." segment into the staging paths, which ZipExtract refuses). App folders are always root + "/apps/" + dir.
struct StorageRoot {
	std::string id;    // "sd" or "usb"
	std::string label; // "SD card" or "USB drive"
	std::string root;
	bool mounted = false;  // the device's root directory can be opened
	bool writable = false; // a file <root>/.openshop_probe could be created, written, closed and deleted (no folder is ever created)
};

// Call after SDL_Init. Logs argv[0] and the derived dataDir(), mounts what is not mounted yet (Wii) and logs every root
// before and after.
void init(int argc, char** argv);
// The roots as they were after init (Wii: sd and usb, always both; PC: sd, and usb only if its folder exists). A root
// that is not writable is listed but is never an install target.
const std::vector<StorageRoot>& storageRoots();
// The root (as listed in storageRoots) that `path` lies on, or "" if none. Whole path components only, "." / ".." / trailing
// slashes resolved lexically, relative and absolute PC paths compared as absolute (rules in core/PathRoot.h).
// "sd:foo" counts as on "sd:" on purpose.
std::string rootOf(const std::string& path);
// FileUtil's removeTree with the roots taken from storageRoots(), so a caller cannot hand it a bad roots vector. Same
// guards and result (see core/FileUtil.h).
RemoveResult removeTree(const std::string& path, const std::string& mustBeUnder);
// One line for the perf=1 log, every 120 frames: malloc arena, bytes in use and their high-water, and where the free
// heap is (Wii: MEM1 and MEM2 arenas, with the MEM1->MEM2 address gap taken out; PC: the process RSS).
std::string heapSummary();
// Bytes of malloc'd heap in use now (mallinfo uordblks; on the Wii the MEM1->MEM2 address gap is taken out, as in
// heapSummary). Cheap enough to sample at a few points of a job; the commit probe uses it.
size_t heapInUseBytes();
// Bytes claimed from each memory region's arena (M4 2, the debug overlay). These are arena high-water marks, not the bytes in use: memory
// malloc has claimed and freed again still counts. Wii: MEM1 is all 24 MB less what is left of its arena (so code, data, framebuffers and
// stacks count too); MEM2 is what has been claimed from the bottom of its arena (heap; IOS's own part at the top is not counted). False,
// with nothing set, where there are no such stats (PC).
bool memoryClaimed(size_t& mem1, size_t& mem2);
// Dev-only (heapprobe=1): grabs 1 MB blocks until malloc fails or 80 MB, logs the blocks per region (MEM1/MEM2: count,
// lowest, highest), the MEM1->MEM2 gap, sbrk(0) before / at peak / after, and a RESULT line; then frees them again.
void heapProbe();
// Dev-only (stackprobe=1): runs a 64 KB-stack SDL thread that works well inside that size, logs the stack bounds (real on
// PC, assumed on the Wii), the painted-stack high-water and what SDL_SetThreadPriority does. It does not prove the size.
void stackProbe();
// Which console this is (M3 Increment 15; methods and their reliability: Platform.cpp, "Console detection"). initConsole() runs once at
// start-up on the main thread (a few IOS calls and one register read, never blocking), logs what it found, then applies the dev override
// (dev option console=wii|vwii|wii_mini; "" = none; an unknown value is logged and ignored; a release Wii build ignores the option altogether, see consolerules::honourOverride). console() is a plain read afterwards, from any
// thread. Before initConsole: Wii. Dolphin and the PC build report Wii.
void initConsole(const std::string& devOverride);
Console console();
// ---- Reset / Power / the last steps of leaving (M3 Increment 16; findings in Platform.cpp) ----
// Wii: the console's Reset button and Power button (and the Wii Remote's power button) only raise a flag from their callbacks; the main loop
// takes it with takeSystemRequest() once per frame and starts the graceful exit. PC: nothing raises one except the dev triggers
// (raiseSystemRequest, DEBUGTOOLS builds only call it). Never both: PowerOff wins over Reset when both are pending.
enum class SystemRequest : unsigned char { None = 0, Reset = 1, PowerOff = 2 };
// Replaces the callbacks SDL2main registered (Wii; call after SDL_Init). platform::init() does it. No-op on the PC.
void installSystemCallbacks();
// Main thread: the strongest request since the last call, and clears it.
SystemRequest takeSystemRequest();
void raiseSystemRequest(SystemRequest r);
// Wii: blanks the video output and waits for it to take effect. Call BEFORE the framebuffers are freed (Gfx::shutdown / SDL_Quit): otherwise
// the video interface scans freed memory while the loader overwrites it (the red screen on exit). No-op on the PC.
void quiesceVideo();
// Wii: stops the audio DMA (after SDL_Quit has closed SDL's device). No-op on the PC.
void stopAudioHardware();
// Wii: SYS_ResetSystem(SYS_POWEROFF). Call last, after everything was torn down. It RETURNS (disassembled: STM_ShutdownToStandby / ToIdle,
// __IOS_ShutdownSubsystems, then a tail call to __PADDisableRecalibration, interrupts off), so the caller must park afterwards and never fall through to
// _exit (a second SYS_ResetSystem and a jump to the loader). PC: logs and returns.
void powerOff();
// The Wiimote step of the exit (Increment 18 round 10; all builds; Wii only, the PC reports nothing connected and does nothing). libogc's WPAD_Shutdown frees the
// Wiimotes' data but leaves a pointer to it in the Bluetooth receive path, so a packet from a still connected Wiimote can crash the exit (run 36 of the hardware
// test). The fix: disconnect every connected Wiimote first, wait until each one has reported it, then call WPAD_Shutdown ourselves. See Platform.cpp.
struct WiimoteProbe {
	int status = -1;           // WPAD_GetStatus(): 0 disabled, 1 enabling, 2 enabled; -1 on the PC
	unsigned connected = 0;    // bit n = WPAD channel n is connected and its handshake is done (0-3 Wiimotes, 4 Balance Board); only looked at while enabled
	unsigned handshaking = 0;  // channels that are connected but still in the handshake (WPAD_Probe says NOT_READY): WPAD_Disconnect cannot reach them yet
};
struct WiimoteExit {
	unsigned requested = 0;    // channels a disconnect was requested for (connected, plus handshaking ones that finished within the wait)
	unsigned done = 0;         // of those, the ones that reported their disconnect. A channel that went away by itself between probeWiimotes() and the
	                           // callback being installed is never reported (WPAD_Disconnect is then a no-op), so it shows as not done and the poll runs to its cap
	unsigned stillHandshaking = 0; // handshaking channels that never finished within the wait: left connected
	int handshakeWaitMs = 0;   // polling the handshaking channels
	int callsMs = 0;           // the WPAD_Disconnect calls (each blocks for its own channel, up to about 150 ms)
	int pollMs = 0;            // polling for the disconnect callbacks after the calls
	bool capHit = false;       // the poll cap ended the wait with a channel that never reported (still connected, or gone before it was watched)
	int shutdownMs = 0;        // WPAD_Shutdown
	int totalMs = 0;           // the whole step
};
WiimoteProbe probeWiimotes();
// Waits up to `handshakeCapMs` for handshaking channels to finish, WPAD_Disconnects every connected channel, polls (every 10 ms, up to `pollCapMs`, after the calls)
// until each has reported, then calls WPAD_Shutdown. With nothing connected it only calls WPAD_Shutdown. Call it once, where nothing of ours touches WPAD afterwards.
WiimoteExit disconnectAndShutdownWiimotes(const WiimoteProbe& before, int handshakeCapMs, int pollCapMs);
// Wii: true when the Homebrew Channel's loader stub is at 0x80001800 (the check libogc's __syscall_exit makes; see quitflow::loaderStubPresent). PC: false.
bool loaderStubPresent();
#ifdef OPENSHOP_DEBUGTOOLS
// Exit watchdog (Increment 18, exitwatch= in devstart; Wii only, false on the PC). Call right before the handover, with the debug log closed:
// registers two libogc reset functions (lowest and highest priority number) that only write volatile counters and always return 1, creates
// `path` (32 fixed-size 32-byte records, written once and fsynced) and starts a thread above the main thread's priority that overwrites one
// record per 500 ms tick for 10 s: "t_ms stage passes". stage: 0 no reset function ran yet, 1 the first one was entered, 2 a full pass finished,
// 3 a call with final=1. everyTick=false writes a record only when the reset is slow or stuck (the safe mode: a normal exit,
// which finishes in far less than a second, writes nothing after the baseline line; the rule: stage 0 for 1 s, or the reset still running 1 s after the baseline, then every tick); true writes at every tick. False also when the baseline write failed.
bool startExitWatch(const std::string& path, bool everyTick);
// Screen-colour exit probe (Increment 18 round 6; exit-test mode; needs no IOS, interrupts or threads after its setup). startExitProbe(): call after the
// debug log line, before closing the log: sets up a framebuffer that stays visible (VIDEO_Configure, own XFB, un-blank, a couple of VSyncs), paints BLUE,
// starts a heartbeat thread (moves a lit block along a row every ~250 ms; no IOS, no file I/O) and registers the reset functions it shares with the SD
// watchdog. From then on it only writes words into the uncached XFB: BLUE = handover done, waiting for exit() / SYS_ResetSystem; GREEN = a reset pass is
// running (reset function prio 0); YELLOW = a pass finished (prio 0xFFFFFFFF); WHITE = the final=1 call (interrupts off); MAGENTA = power-off path:
// SYS_ResetSystem(SYS_POWEROFF) returned (exitProbeParked). Only the first paint is full-screen (BLUE); stage changes paint a 160-row band across the
// middle (and the small pass row), and nothing when unchanged. A row of up to 8 small blocks counts the passes. started=false on the PC or when no XFB could be had.
struct ExitProbeInfo {
	bool started = false;       // the screen is BLUE and the reset functions are registered
	bool heartbeat = false;     // the heartbeat thread was created
	uint32_t fullPaintUs = 0;   // the one full-screen paint
	uint32_t bandPaintUs = 0;   // one stage-band paint (what each reset-function stage change costs)
};
ExitProbeInfo startExitProbe();
// Sleeps `ms` in the BLUE stage (devstart exitprobehold=, for a screenshot in Dolphin; never in the hardware kit), then shows GREEN / YELLOW / GREEN with 3
// blocks / WHITE / MAGENTA for 2 s each with the real painter, and goes back to BLUE. No-op without a probe.
void exitProbeHold(int ms);
// Power path, right after SYS_ResetSystem(SYS_POWEROFF) returned: MAGENTA, plus a middle block that is white when the interrupts were on, black when off.
void exitProbeParked();
#endif
// Pumps SDL events and fills `in` for this frame. layoutW is the logical width.
void poll(Input& in, float dt, int layoutW);
bool widescreen();
// The Wii Remotes' batteries, for the HOME menu's strip (M5 H14b). Both only read what libogc already holds: no Bluetooth traffic.
bool hasRemoteBatteries();          // false on the PC: no strip
int remoteBatteryRaw(int channel);  // WPAD_BatteryLevel of channel 0..3, or -1 with no Remote connected on it
// Directory holding user files (bgm.mp3, cache, settings).
// Wii: the app's folder on SD/USB, e.g. sd:/apps/OpenShop. PC: <sd root>/apps/OpenShop by default (OPENSHOP_DATA overrides; its default is the relative sdcard/apps/OpenShop).
const std::string& dataDir();
// The code of the language the texts should be in (core/I18n.h; M4 16). Wii: the console's language setting (i18n::codeFromWii). PC:
// OPENSHOP_LANG if set (any code, e.g. "xx"), else from LANG (i18n::codeFromLocale).
std::string systemLanguage();
const char* exitLabel();
// The music key as the hint on Home names it: "Press 1 to toggle music" (Wii) / "Press F2 to toggle music" (PC).
const char* musicToggleHint();
// The page-scroll keys as Help's hint names them: "Press + / - to scroll" (Wii) / "Press Page Down / Page Up to scroll" (PC).
const char* scrollHint();
// Writes `data` to `path` atomically: "<path>.tmp" first, then it replaces the target (libfat cannot rename over an
// existing file, so the old one is parked as .bak meanwhile). Logs failures; returns false on error.
bool writeFile(const std::string& path, const std::string& data);
// Reads a whole file into `out` (one fread). Returns false, with `out` empty, if it is missing, unreadable or larger
// than `maxBytes` (the default suits small text files; callers reading bigger data pass their own bound).
bool readFile(const std::string& path, std::string& out, size_t maxBytes = 1u << 20);
} // namespace platform
