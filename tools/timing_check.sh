#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# M4 Increment 17: every animation timing is a theme::anim constant in gfx/Theme.h. It is a line-by-line grep for the usual ways a number gets
# written where a timing goes: the speed of approach() / ease(), a time multiplied into a phase, a level stepped by dt, and a constant named after a
# motion or ending in Sec / Rate / Speed. It does not parse C++, so it can miss one: a call split over lines, a constant with another name.
# Network, job and input delays (names ending in Ms) are not animations and are not looked at; nor are the audio, net, install and catalog folders.
# `make test` runs it, and so does tools/source_check.sh.
#   tools/timing_check.sh [dir]        dir = the source folder (default: src next to this script). Exit 0 = clean.
# Allow-list: a line that must keep a number ends with "// timing-ok: <why>". Used for waits that are not motion: the toast queue, an icon retry, key repeat.
set -u
SRC="${1:-$(cd "$(dirname "$0")/.." && pwd)/src}"
[[ -d "$SRC" ]] || { echo "timing_check: no folder $SRC" >&2; exit 2; }
NUM='([0-9]+(\.[0-9]*)?|\.[0-9]+)f?'
PATTERNS=(
	# approach(current, target, speed, dt) and Ui::ease(id, target, speed)
	"(^|[^A-Za-z0-9_])approach\([^;]*,[[:space:]]*${NUM}[[:space:]]*,[[:space:]]*[A-Za-z0-9_.]*dt[[:space:]]*\)"
	"(^|[^A-Za-z0-9_])ease\([^;]*,[^;]*,[[:space:]]*${NUM}[[:space:]]*\)"
	"float[[:space:]]+speed[[:space:]]*=[[:space:]]*${NUM}"
	# a phase or a level driven by time
	"(^|[^A-Za-z0-9_])(dt|frameDt|time|now)[[:space:]]*\*[[:space:]]*${NUM}"
	"${NUM}[[:space:]]*\*[[:space:]]*(ui\.)?(dt|frameDt)([^A-Za-z0-9_]|\$)"
	"(^|[^A-Za-z0-9_])since[[:space:]]*/[[:space:]]*0?\.[0-9]+f?"
	"fmod\(([A-Za-z0-9_]+\.)?(time|now)[[:space:]]*,[[:space:]]*${NUM}"
	# constants named after a motion: the name ends in Sec / Rate / Speed, or holds Fade, Slide, Stagger, Squash or Duration
	"(^|[^A-Za-z0-9_])[A-Za-z0-9_]*((Sec|Rate|Speed|FlipTime)_?|(Fade|Slide|Stagger|Squash|Duration)[A-Za-z0-9_]*)[[:space:]]*(=|\{)[[:space:]]*([1-9][0-9]*(\.[0-9]*)?|0?\.[0-9]*[1-9][0-9]*)f?[[:space:]]*[;,}]"
)
args=(); for p in "${PATTERNS[@]}"; do args+=(-e "$p"); done
hits="$(grep -rnE "${args[@]}" --include='*.cpp' --include='*.h' --exclude=Theme.h --exclude-dir=third_party --exclude-dir=audio --exclude-dir=net --exclude-dir=install --exclude-dir=catalog "$SRC" | grep -v 'timing-ok:' | sed 's/dt \* 1000\.0\([^0-9]\|$\)/dt_to_ms\1/g' | grep -E "${args[@]}")" # dt * 1000.0 is seconds to ms: only that expression is let through
if [[ -n "$hits" ]]; then
	echo "$hits"
	echo "timing_check: FAILED - write animation timings as theme::anim constants (src/gfx/Theme.h)"
	exit 1
fi
echo "timing_check: no animation timing outside gfx/Theme.h"
