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
- **LWP priority**: the scheduling priority of a libogc thread, 0 (lowest) to 127 (highest). A higher-priority thread that is ready always runs before a lower one, but priority does not help a thread that is waiting on I/O or a lock.
- **Mixer callback**: the function SDL calls from its audio thread whenever the audio device needs more samples. In OpenShop it is SDL_mixer's, and it decodes the music, resamples it from the file's rate (for example 44.1 kHz) to the device's 48 kHz, and mixes in sound effects. It must return before the device runs out of data.
- **Underrun**: the audio hardware needs the next block of samples and the mixer callback has not delivered it yet. The hardware replays stale data, heard as crackle or stutter. In the logs this is counted as a stall: a gap of more than 72 ms between two callbacks.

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

---

## 2. Music crackle and stutter

### Symptom

On a real RVL-001, the background music (a user-provided `bgm.mp3`, MP3, 44.1 kHz stereo, about 3.4 MB) crackled while OpenShop sat idle, and crackled and stuttered heavily during app downloads and installs.

- Not reproducible in Dolphin, the same as the exit crash, so Dolphin results do not count as evidence. Dolphin was used only to check that the build runs and the logging works.

### How it was investigated

1. **Code and disassembly.** SDL_mixer's mixer callback (music decode, 44.1 to 48 kHz resample, sound-effect mix) runs in SDL's audio thread. That thread also reads the music file from the SD card as the music plays. Two suspects followed: the callback is starved of CPU, or a card read inside it blocks.
2. **Debug-only instrumentation** (DEBUGTOOLS builds; the audio thread only touches atomics, and a logger reads them):
   - the LWP priorities of the audio, main, network and install threads (`src/core/ThreadPriority.h`);
   - the music's sample rate against the 48 kHz device;
   - a histogram of the gaps between mixer callbacks, and a stall count (gap above 72 ms);
   - the callback body time, through a `Mix_HookMusic` hook that stamps the start and then calls SDL_mixer's own music mixer;
   - the time of each music read from the card;
   - totals over the whole install or update window.
3. **One-sitting hardware kit** (`output/hwtest-m3-audio/`). Seven Homebrew Channel entries, one SD copy each way, all logs in one folder, and a by-ear checklist:
   - 0: prepare (installs CavEX, the test app; no log, not judged)
   - 1: idle
   - 2: CavEX update, normal settings
   - 3: release build, no log
   - 4: audio buffer 2048
   - 5: audio buffer 4096
   - 6: music held in memory

   Tests 2 to 6 are all updates of the same app, so they are comparable.

Results from the hardware run of 2026-12-17:

| Test | Stalls | Worst callback gap | Longest card read | By ear |
| --- | --- | --- | --- | --- |
| 1 idle | 2, both at start-up | 757 ms | 730 ms at start-up, about 13 ms afterwards | constant crackle |
| 2 update | 23 | 684 ms | 660 ms | crackle and stutter |
| 3 update, release build | not logged | not logged | not logged | slightly better than 2 |
| 4 update, buffer 2048 | 25 | 410 ms | 385 ms | about the same as 2, or slightly worse |
| 5 update, buffer 4096 | 30 | about 1.7 s | about 1.6 s | heavy crackle, delayed sound effects |
| 6 update, music in memory | 0 | 26 ms | none (by design: the in-memory path is not timed) | no crackle |

- In test 1, after the two start-up stalls, there were about 5 slightly late callbacks per 10 s (worst gap about 37 ms), with card reads of about 13 ms.
- In test 6 the callback body averaged 1.37 ms and was 2.0 ms at worst.
- Thread priorities, confirmed on the console: audio thread 80, main 64, network and install workers 0.

### Root cause

The audio thread reads the music file from the SD card during playback, and those reads wait for the card.

- The card is shared. A read waits behind the install worker's card I/O, and possibly a little behind the debug log's writes (one run, by ear). Reads of 660 ms to about 1.6 s were measured during installs.
- While the read blocks, the mixer callback cannot return. When a refill is late the audio hardware replays stale data, which is heard as crackle or stutter (an underrun).
- It was not CPU starvation: the audio thread has priority 80 against 0 for the workers, and the callback body is cheap. Decode and resample take about 1.4 ms per 21 ms chunk.
- Even the idle reads of about 13 ms were audible, so the real slack is smaller than the roughly 72 ms estimated from the disassembly. The 72 ms stall count therefore understates what the ear hears.
- A bigger mixer buffer gave no benefit: 2048 was about the same or slightly worse by ear, and 4096 was clearly worse. A likely mechanism is that each refill then reads more from the card at once; that was not measured.

### Fix

Load the whole music file into memory at start-up in all builds, and decode from that copy, so the audio thread does not touch the card during playback. The code is in `src/audio/Audio.cpp` (`loadTrack`; since the M4 music library, tracks after the first are read the same way on a loader thread).

- The cap is 16 MB (`kMaxMusicRam`).
- It falls back to playing from the card, and logs why, if the file is over the cap, memory runs out, the read is short, or SDL_mixer refuses the in-memory copy.
- The default mixer buffer stays at 1024 frames.

### Evidence

- Test 6 against test 2 on the same hardware, same app, same update: stalls 23 to 0, no crackle by ear. The card-read counter is 0 by construction (the in-memory path is not timed), so the evidence is the 0 stalls, the callback body of about 1.4 ms and the user's ear.
- Test 4 (2048) is within noise of test 2 for one run each (25 stalls against 23; its worst gap and read were lower), and about the same or slightly worse by ear. Only test 5 (4096) is clearly worse (30 stalls, 1674 ms gap, 1577 ms read, heavy crackle and delayed sound effects). A larger buffer gave no benefit; that each refill reads more is a likely mechanism, not measured.
- Test 3 against test 2 suggests the debug log's writes are possibly a minor contributor (one run, by ear), not the cause.
- The thread priorities rule out CPU starvation, and the callback body time rules out decode cost.
- The by-ear result for test 6 comes from the instrumented test build, not yet from the normal default build.

### Remaining risks / open items

- Confirmed by ear with a normal release build on hardware: no crackle at idle, while downloading or installing, or afterwards.
- Music files over 16 MB still stream from the card and can crackle.
- The fix costs RAM equal to the file size.
- Resolved: release builds were smooth on hardware; see entry 3.
- Moving the debug logger off the main thread was deferred, because the release-versus-debug test showed only a small difference.

### Lessons and tips

- **Real-time audio and the SD card.** Anything real-time on the Wii must not touch the SD card during playback. Card I/O is shared and can block for over a second.
- **Counters and ears.** Measure on hardware with counters, not by ear alone, and pair the counters with a by-ear checklist. The counters showed the cause, and the ear showed that 13 ms reads already mattered.
- **Hardware kits.** Design them for one SD copy each way: all test entries and settings on the card at once, all logs in one folder.
- **Priority is not protection.** A high thread priority does not help against shared-lock and I/O waits.
- **Buffer size.** Larger buffers are not automatically safer. If a refill reads from a slow shared device, a bigger buffer means a bigger read.
- **Emulators.** Dolphin does not model SD card contention, so this class of bug needs real hardware.

---

## 3. UI stutter

### Symptom

On a real RVL-001, the UI froze and stuttered during installs and updates.

### Root cause

Most of the stutter came from the audio problem in entry 2 (music reads from the SD card blocking the audio thread). It was not a separate UI fault.

### Fix

None specific to the UI. The music fix in entry 2 (loading the music file into memory) removed most of the stutter.

### Evidence

After the music fix, hardware runs with frame timing showed steady 16.7 ms frames while browsing and during updates. The project owner judged the release build smooth and acceptable.
