# Hurdles

Major troubleshooting and debugging issues met while building OpenShop, written down so the reasoning is not lost. Each entry is one section with the same sub-headings:

- **Symptom**: what was observed, and where it could and could not be reproduced.
- **How it was investigated**: the path taken, including dead ends.
- **Root cause**: what was actually wrong.
- **Fix**: what the code does about it, and where.
- **Evidence**: why we believe the fix works.
- **Remaining risks / open items**: what is not covered.
- **Lessons and tips** (optional): techniques worth reusing.

To add an entry, copy the section skeleton below the last entry. Keep it to about one page. The detailed per-round record of the investigation below lives in `.claude/epics/m3-app-installation/increments.md`, section "Increment 18".

Wii terms used below:

- **RVL-001**: the original Wii console model.
- **HBC**: the Homebrew Channel, the loader that starts OpenShop and that the app returns to on exit.
- **libogc**: the C library (part of devkitPro) that provides the Wii's system, video, input and Bluetooth APIs. OpenShop uses libogc 3.2.1.
- **WPAD**: libogc's Wiimote API. Wiimotes talk to the console over Bluetooth through IOS.
- **IOS**: the console's separate operating system running on a second processor. The app talks to it through IPC (inter-processor calls), and IOS delivers results, including incoming Bluetooth packets, to the app by interrupt.
- **Reset functions**: callbacks that libogc modules register with `SYS_RegisterResetFunc`. `SYS_ResetSystem` calls them during exit and reset, in several passes.
- **XFB**: external framebuffer, the memory the video hardware scans out to the TV.
- **DSI**: data storage interrupt, the PowerPC exception for an invalid memory access.

---

## 1. Red or black screen on exit

### Symptom

On a real RVL-001, occasionally after HOME -> Exit the screen went red or black instead of returning to the Homebrew Channel. The console then had to be restarted by hand. Rate: roughly 1 exit in 17.

- Red: libogc's panic screen (a crash). It sometimes appeared with no text, sometimes with text.
- Black: seen about four times in one hardware session of the M3 build.
- Not reproducible in Dolphin.

Logs always ended at the last line OpenShop writes before handing over (`[exit] done: ...` at the time; that line is now `[exit] handover: ...`), so the failure was after the log was closed.

#### Why red, black, or red without text

All three are the same event, a crash during exit, shown differently:

- libogc's panic routine (`__libogc_panic`, `default_panic.c`) fills its own framebuffer with a maroon border colour, clears the inside, probes the Gecko debug port, then prints the exception text.
- It never un-blanks the video output.
- OpenShop blanks the output (`quiesceVideo`) before exit, so a panic in a release build is invisible and the screen is black. The blanking hid the crash; it did not cause it.
- A red screen without text means the panic routine stopped between clearing the screen and printing the first line. The likely case is a crash after the HBC loader had taken over and overwritten the memory the panic code uses.

### How it was investigated

1. **Exit variants.** Compared `exit()` with `_exit(0)` and different exit timings. Nothing separated them reliably, and the failure rate was too low for small tests.
2. **Screen-colour exit probe.** The SD-card logging was useless here: it goes through IOS, which is shutting down. Instead, the exit-test mode (`./dev --exittest`, which writes `exittest=1` to the Wii build's `devstart` file; DEBUGTOOLS builds only; run counter, per-run logs, screen-colour probe) paints the screen directly in a different colour at each stage of libogc's shutdown (handover, reset pass running, pass finished, final call). A hung run showed the last stage reached. One run reached the final stage and then showed a brief flash and the red screen, so OpenShop's own exit had finished and the failure was after the jump to the loader.
3. **Control app.** Another libogc homebrew app was run for 20 exits and was clean at first. That suggested something OpenShop does differently, so the audio teardown became the main suspect (HBC initialises the audio hardware at start-up, and a sound mid-mix at teardown was plausible).
4. **Audio hypothesis.** A hardware A/B played a long sound at exit on odd runs and waited for silence on even runs. Result: 0 failures in 19 with sound, 1 in 18 without. Not supported. The one failure skipped the audio teardown entirely.
5. **First panic screen with text.** That failing run (run 36 of 37) was an exit during an install, taking the detached `_exit(0)` path. It showed libogc's panic screen with text: a DSI at PC `804B4354`, LR `804B7858`, DAR `383FE760`.
6. **Symbolizing.** The addresses were resolved with `powerpc-eabi-addr2line` against a rebuild of the exact build that was run (see Lessons). The crash stack:

   ```text
   __wpad_eventCB   (wiiuse/wpad.c:744)
   <- __wiiuse_receive (io_wii.c:85)
   <- bte_process_data / l2cap_input   (Bluetooth stack)
   <- __usbv0_messageCB <- __ipc_replyhandler / __ipc_interrupthandler
   <- PPCExcptIrqHandler               (interrupt)
   ```

   The thread running was libogc's idle thread, so none of OpenShop's code was executing: a Bluetooth packet arrived by interrupt and was processed against freed memory.

### Root cause

A use-after-free in libogc 3.2.1's exit path.

- During exit, libogc's reset function for WPAD calls `WPAD_Shutdown`.
- `WPAD_Shutdown` frees every Wiimote's `wiimote_t` (`wiiuse_cleanup`) but does not clear the pointer to it, `__wpads_listen[i].wm`. Only the disconnect handler `__wiiuse_disconnected` does that.
- `WPAD_Shutdown` then shuts down the Bluetooth stack (`BTE_Shutdown`) with interrupts enabled.
- If a still-connected Wiimote sends a packet in that window, `__wiiuse_receive` follows the stale pointer, copies into the freed buffer and calls `__wpad_eventCB` on freed memory.
- This is harmless while the freed block still holds its old contents and crashes when the block has been reused. In run 36 the detached install worker was still allocating, so the block was reused. Later runs showed the crash also happens on ordinary exits with no install running.

### Fix

Before handing over to the loader, disconnect every Wiimote, then shut WPAD down ourselves. Active in all builds (Wii only; a no-op on the PC build).

- `platform::probeWiimotes()` (`src/platform/Platform.cpp`) checks `WPAD_GetStatus()` and then `WPAD_Probe` per channel, giving a mask of connected channels and a mask of channels still in their handshake.
- `platform::disconnectAndShutdownWiimotes(probe, handshakeCapMs, pollCapMs)` then:
  1. Polls channels still handshaking (cap 500 ms, every 10 ms), because `WPAD_Disconnect` does nothing on a channel whose handshake has not finished. A channel that does not finish is left connected and logged.
  2. Installs a disconnect callback, calls `WPAD_Disconnect` on each connected channel (each call blocks up to about 150 ms waiting for the Bluetooth chip), then polls up to 1000 ms for every callback to have run. Each callback means `__wiiuse_disconnected` has already cleared the stale pointer, so `__wiiuse_receive` returns early.
  3. Calls `WPAD_Shutdown()` itself.
- libogc's later `WPAD_Shutdown` from its reset function is then a repeat that finds nothing to do (checked against the 3.2.1 source: the Bluetooth calls return at once, the config-save thread is gone, `wiiuse_cleanup` is skipped).
- Call sites: `App::handOver` (`src/App.cpp`), which covers the normal, power-off and detached paths. On the normal and power-off paths it runs after the main loop, SDL and App teardown; on the detached path (exiting while a job's worker is still running) nothing is torn down first and `handOver` is called from inside `App::shutdown`; and the failed-init path in `src/main.cpp`, which also ends in libogc's WPAD shutdown.
- Side effects: the screen is already black by this point, so the Wiimote lights go out before the loader appears. libogc's `__wiiuse_disconnected` disables the console Power button for 200 ms, and our disconnect callback replaces libogc's power/battery callbacks for the rest of the exit. Both are harmless because the exit is already under way.

### Evidence

Hardware A/B on an RVL-001, 52 exits, alternating the fixed exit (odd runs) with the old exit with no disconnect (even runs), using the exit-test mode:

| Variant | Exits | Red screens |
| --- | --- | --- |
| Wiimotes disconnected first (fix) | 26 | 0 |
| Old exit | 26 | 3 |

- All three crashes were ordinary HOME -> Exit exits with no install running, so the bug is not specific to the detached path.
- Counted on its own, 0/26 against 3/26 is modest evidence (Fisher one-sided p of about 0.12). The stronger evidence is the symbolized crash, which points at exactly the stale pointer that the fix removes, together with an A/B result in the expected direction.
- On hardware the Wiimote step took 154-209 ms in total (`WPAD_Disconnect` calls 80-134 ms, `WPAD_Shutdown` 73-76 ms). It was always one Wiimote on channel 0, never handshaking, and no cap was hit.
- The control app above was later seen to show the same crash on exit. It returns from `main` and lets libogc shut WPAD down, as OpenShop's old exit did. That points at libogc's exit path rather than OpenShop.
- Dolphin: the fixed exit runs cleanly and stops by itself, but this only checks the code path. Dolphin's emulated Wiimote disconnects in 2-3 ms and cannot reproduce the Bluetooth timing.

### Remaining risks / open items

- A Wiimote that connects or sends in the few ms between our disconnect and `WPAD_Shutdown` still reaches the old window. The window is much smaller, not zero.
- The handshake wait (500 ms) and poll cap (1000 ms) are untested guesses. A cap hit is logged, and that Wiimote is then shut down underneath as before. The cap paths, the multi-Wiimote case and the failed-init path have not been exercised on hardware.
- A crash after the HBC loader has taken over (the textless red screen) is in memory the loader owns and is out of reach of OpenShop's code. If one of those appears with the fix in place, it is a separate problem.
- The detached install worker can still write to the SD card while the console shuts down. This is a separate open item and was not changed by this fix.
- The bug has not been reported upstream to libogc.
- The project owner accepted the fix for production code and will report if the symptom returns.

### Lessons and tips

- **Symbolizing a panic address.** libogc's panic screen prints PC, LR and DAR. Resolve them against the debug ELF of the same build with `powerpc-eabi-addr2line -f -e <build>.elf 0x804B4354`. A rebuild only counts if it is byte-identical to the build that was run (compare checksums of the `.dol`). Photograph the panic screen before touching the console.
- **Dolphin and invalid memory.** Dolphin only detects invalid memory accesses with the MMU on, which has to be set on every launch: `-C Dolphin.Core.MMU=True`. Without it a bad load silently returns garbage. Add `-C Dolphin.Interface.UsePanicHandlers=False` to suppress the modal popups.
- **Emulators and Bluetooth.** Dolphin cannot reproduce real Bluetooth timing, so a bug that depends on packets arriving at the wrong moment needs real hardware. With a failure rate near 1 in 17, a before/after A/B has to alternate variants on the same console across tens of runs, and a single clean streak means little.
- **Blanked video hides panics.** If an app blanks the video output before exit, a libogc panic screen is invisible. Keep this in mind when reading "black screen" reports.
- **SD logging at exit.** Logging through the SD card goes through IOS and may not work late in the shutdown. A direct framebuffer colour probe gets around that.
