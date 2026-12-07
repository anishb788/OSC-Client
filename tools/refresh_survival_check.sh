#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# M3 Increment 13b: the ASan check for "a catalog Refresh never cancels or corrupts M3 work", on the REAL app (PC build, headless SDL, mock catalog).
#
#   tools/refresh_survival_check.sh [seconds per pass]      (default 22)
#
# Builds the app with SAN=1 (AddressSanitizer + UBSan, build-pc-san/; plus the DEBUGTOOLS variant build-pc-san-debug/ for the fifth pass), then runs it five times with SDL's dummy video/audio drivers, a throw-away
# SD card and data dir, the mock catalog and autorefresh (a Refresh every ~600 ms, which is far more than a person would press) while 5 dev jobs run
# through download / check / extract / finish (the last one carries the app "cavex", which the mock catalog DROPS from Refresh 3 on, and one
# job fails on purpose), with a different screen open for the FIRST Refresh in each pass (every Refresh lands on Home): Home, Downloads, Detail of cavex, and My apps (Increment 14: a seeded card with updates and "Not in catalog" folders; this pass claims ONLY that the screen is dropped cleanly by the first Refresh, with its rows cached and the index being re-scanned: no ASan / UBSan report, same job checks. It does not exercise the screen after a Refresh, which lands on Home). The fifth pass
# (DEBUGTOOLS build, devjobask=1) makes the last dev job PAUSE in AwaitingConfirmation through the Installer's own gate, so a job question is pending at
# every Refresh: it is dropped with the screens ("Refresh: the question of job N is dropped"), nothing answers it, and after the next catalog is accepted it is
# raised again for the same job ("Confirm: raising the question of job N"). It then checks the log:
#   - no AddressSanitizer / UBSan report, the process left by its own shutdown (exit 0 after SIGINT);
#   - at least 8 Refreshes were accepted (generations went up), the index re-matched for each one;
#   - every dev job finished (Done / Failed on purpose), none was Cancelled, (ids and counts come from the app's own job log lines); the run is long
#     enough for the last job (seconds = max(argument, jobs x job ms + 12)), so the shutdown never cancels it. In the question pass the question job
#     stays pending by design and may end Cancelled by the shutdown, only that one.
#   - a hang is escalated (timeout -k 15: INT, then KILL), and a killed run (rc 137) is reported as a problem.
# Exit code 0 = all passes clean. Needs the packages Makefile.pc lists (it runs inside the openshop-uitest container in the project's workflow).
set -u
SECS="${1:-22}"
cd "$(dirname "$0")/.."
make -f Makefile.pc SAN=1 WERROR=1 -j"$(nproc)" >/dev/null || { echo "build failed"; exit 2; }
make -f Makefile.pc SAN=1 DEBUGTOOLS=1 WERROR=1 -j"$(nproc)" >/dev/null || { echo "build (DEBUGTOOLS) failed"; exit 2; }
BIN=build-pc-san/openshop
JOBS=5
JOBMS=1500
need=$(( JOBS * JOBMS / 1000 + 12 )) # the jobs run one after the other; the margin covers start-up and the last Refresh
(( SECS >= need )) || SECS=$need
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
fail=0

ASKPASS=0
run_pass() { # <name> <start screen> <extra env...>   (ASKPASS=1: the last job asks a question and stays pending; BIN is the DEBUGTOOLS binary)
	local name="$1" screen="$2"; shift 2
	local dir="$WORK/$name"
	mkdir -p "$dir/sd/apps" "$dir/usb/apps" "$dir/data"
	# The My apps pass (Increment 14): a card with updates, up-to-date apps and "Not in catalog" folders, so the screen has rows (and an Update all button) at every Refresh.
	if [[ "$screen" == myapps ]]; then
		python3 tools/make_fake_apps.py --root "$dir/sd" --hand cavex:0.0.1 --hand wiimc:0.1 --hand flapwii:0.1 --hand snes9xgx:0.1 --count 12 >/dev/null || { echo "could not seed the card for the myapps pass"; fail=1; }
	fi
	local log="$WORK/$name.log"
	env SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
		OPENSHOP_SD="$dir/sd" OPENSHOP_USB="$dir/usb" OPENSHOP_DATA="$dir/data" OPENSHOP_MOCK=1 OPENSHOP_MOCKDELAY=150 OPENSHOP_RATELIMIT=0 \
		OPENSHOP_AUTOREFRESH=600 OPENSHOP_AUTOREFRESHANY=1 OPENSHOP_MOCKDROP=cavex:3 OPENSHOP_MOCKBUMP=flapwii \
		OPENSHOP_DEVJOBS=$JOBS OPENSHOP_DEVJOBMS=$JOBMS OPENSHOP_DEVJOBFAIL=1 OPENSHOP_DEVJOBSLUG=cavex OPENSHOP_START="$screen" "$@" \
		timeout -k 15 --preserve-status -s INT "$SECS" "$BIN" >"$log" 2>&1
	local rc=$?
	# --preserve-status: rc is the app's own exit status after the INT (SDL turns it into a quit), so 0 is a clean shutdown (ASan's exit code 1 would show here too).
	local problems=""
	if grep -qE "AddressSanitizer|runtime error:|LeakSanitizer" "$log"; then problems+=" sanitizer-report"; fi
	if [[ $rc -eq 137 ]]; then problems+=" hung-and-killed"; elif [[ $rc -ne 0 ]]; then problems+=" exit=$rc"; fi
	local accepted refreshes rematched cancelled done failed
	accepted=$(grep -c "installCatalog accepted" "$log")
	refreshes=$(grep -c "Refresh: starting with" "$log")
	rematched=$(grep -c "index: re-matched for catalog generation" "$log")
	cancelled=$(grep -cE "job [0-9]+ \[.*\] Cancelled" "$log")
	done=$(grep -cE "job [0-9]+ \[.*\] Done" "$log")
	failed=$(grep -cE "job [0-9]+ \[.*\] Failed" "$log")
	(( accepted >= 9 )) || problems+=" only-$accepted-catalogs"
	(( rematched >= accepted - 1 )) || problems+=" index-rematched-$rematched-times" # the last catalog may arrive in the frame the INT ends the run
	local want=$JOBS maxcancel=0 qinfo=""
	if (( ASKPASS )); then want=$((JOBS - 1)); maxcancel=1; fi # the question job never finishes by itself; the shutdown may cancel it
	(( cancelled <= maxcancel )) || problems+=" $cancelled-cancelled-jobs"
	(( done + failed >= want )) || problems+=" only-$((done + failed))-of-$want-jobs-finished"
	if (( ASKPASS )); then
		# Per question drop: the next "Screen stack reset" and "installCatalog accepted" must come, then the SAME job's question is raised again, and
		# nothing ever answers it ("Confirm: job N answered").
		local q
		q=$(awk '
			/Refresh: the question of job [0-9]+ is dropped/ { match($0, /job [0-9]+/); id = substr($0, RSTART + 4, RLENGTH - 4); pend[id] = 1; reset[id] = 0; acc[id] = 0; drops++; next }
			/Screen stack reset: 1 screen/ { for (i in pend) if (pend[i]) reset[i] = 1; next }
			/installCatalog accepted/ { for (i in pend) if (pend[i] && reset[i]) acc[i] = 1; next }
			/Confirm: raising the question of job [0-9]+/ { match($0, /job [0-9]+/); id = substr($0, RSTART + 4, RLENGTH - 4); raises++
				if (pend[id]) { if (reset[id] && acc[id]) again++; else early++; pend[id] = 0 } next }
			/Confirm: job [0-9]+ answered/ { answered++ }
			END { printf "%d %d %d %d %d", drops, again, early, answered, raises }' "$log")
		set -- $q
		local drops=${1:-0} again=${2:-0} early=${3:-0} answered=${4:-0} raises=${5:-0}
		qinfo=" question: dropped=$drops raised-again=$again raised-too-early=$early answered=$answered raises=$raises"
		(( drops >= 3 )) || problems+=" question-dropped-only-$drops-times"
		(( again >= drops - 1 )) || problems+=" question-not-raised-again($again-of-$drops)"
		(( early == 0 )) || problems+=" question-raised-before-the-catalog-was-in"
		(( answered == 0 )) || problems+=" question-answered-by-the-drop"
	fi
	echo "pass $name (screen=$screen): catalogs=$accepted refreshes=$refreshes rematches=$rematched jobs done=$done failed=$failed cancelled=$cancelled rc=$rc$qinfo${problems:+ PROBLEMS:$problems}"
	if [[ -n "$problems" ]]; then fail=1; grep -nE "AddressSanitizer|runtime error:|ERROR" "$log" | head -5; fi
	# A failing pass always keeps its log; KEEP_DIR=<dir> keeps every pass's.
	if [[ -n "$problems" || -n "${KEEP_DIR:-}" ]]; then cp "$log" "${KEEP_DIR:-/tmp}/refresh_survival_$name.log"; echo "  log kept: ${KEEP_DIR:-/tmp}/refresh_survival_$name.log"; fi
}

run_pass home home
run_pass downloads downloads
run_pass detail detail:cavex
run_pass myapps myapps
ASKPASS=1
BIN=build-pc-san-debug/openshop
# Increment 16: with a job in line (here the paused question job) a SIGINT / window close now ASKS "Stop them and exit?" instead of quitting, and nothing answers it in
# a headless run. So this pass leaves through the dev close trigger (closeafter=, the same path: the question opens, the trigger answers it, the job is cancelled, exit 0).
run_pass question home OPENSHOP_DEVJOBASK=1 OPENSHOP_CLOSE_AFTER=$(( (SECS - 4) * 1000 ))
(( fail == 0 )) && echo "refresh survival check: OK" || echo "refresh survival check: FAILED"
exit $fail
