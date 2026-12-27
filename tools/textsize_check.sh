#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# M4 Increment 8: every font size comes from gfx/TextSize.h (textsize::pt(Role) / the icon sizes), so Large text (Increment 9) can scale them all.
# It is a line-by-line grep for the usual ways a number gets written where a size goes: an argument of a Text method, a size-named variable or field
# (also as an arm of a ?:), a StyleSpec return and a few of our own helpers. It does not parse C++, so it can miss a size: a call or expression split
# over lines, a positional aggregate (PillSpec{..., 15}), a variable with another name, a computed value, a helper it does not list.
# `make test` runs it, and so does tools/source_check.sh.
#   tools/textsize_check.sh [dir]        dir = the source folder (default: src next to this script). Exit 0 = clean.
# Allow-list: a line that must keep a number ends with "// textsize-ok: <why>". Nothing uses it today.
set -u
SRC="${1:-$(cd "$(dirname "$0")/.." && pwd)/src}"
[[ -d "$SRC" ]] || { echo "textsize_check: no folder $SRC" >&2; exit 2; }
# A literal arm of a ?: (the other arm may be a pt() call), in an expression with no ; , { } before it.
ARM='[^;,{}]*[?:][[:space:]]*[0-9]+[[:space:]]*'
NAMES='(fontSize|iconFontSize|bodyPt|updateFont|pt|fs|bs|kSize|titleSize|detailSize|nameSize|[A-Za-z0-9_]*(Pt|Font|FontSize))'
PATTERNS=(
	# Text's methods: draw, drawIn, width, lineHeight, ellipsize, wrap(Font, size, ...)
	'Font::(Medium|Bold)[[:space:]]*,[[:space:]]*[0-9]'
	'(draw|drawIn|width|lineHeight|ellipsize|wrap|font|fit)\(([^;()]*,)?[[:space:]]*(f|font)[[:space:]]*,[[:space:]]*[0-9]'
	# ... and the same with a ?: as the size: f(Font::Bold, wide ? 16 : 14, ...)
	"Font::(Medium|Bold)[[:space:]]*,${ARM}[,)?:]"
	"(draw|drawIn|width|lineHeight|ellipsize|wrap|font|fit)\(([^;()]*,)?[[:space:]]*(f|font)[[:space:]]*,${ARM}[,)?:]"
	# PillSpec::fontSize, Dialog::bodyPt and size variables or constants: a plain literal, or a ?: arm
	"(^|[^A-Za-z0-9_])${NAMES}[[:space:]]*=[[:space:]]*[0-9]+[[:space:]]*([;,})]|\$)"
	"(^|[^A-Za-z0-9_])${NAMES}[[:space:]]*=${ARM}([;,})?:]|\$)"
	"(^|[^A-Za-z0-9_])(int|auto)[[:space:]]+size[[:space:]]*=[[:space:]]*[0-9]+"
	"(^|[^A-Za-z0-9_])(int|auto)[[:space:]]+size[[:space:]]*=${ARM}([;,})?:]|\$)"
	# a StyleSpec in the pure layouts
	'return[[:space:]]*\{[[:space:]]*(true|false)[[:space:]]*,[[:space:]]*[0-9]'
	# sizes handed to our own helpers
	'(progressCapsule|arrowButton)\(.*(,|[^:]:|\?)[[:space:]]*[0-9]+\)\)*[[:space:]]*(;|&&|\|\||\)|$)'
	'(linesNeeded|replaceWidthUpperBound)\([^;]*,[[:space:]]*[0-9]+[[:space:]]*[,)]'
)
args=(); for p in "${PATTERNS[@]}"; do args+=(-e "$p"); done
hits="$(grep -rnE "${args[@]}" --include='*.cpp' --include='*.h' --exclude=TextSize.h --exclude-dir=third_party "$SRC" | grep -v 'textsize-ok:')"
if [[ -n "$hits" ]]; then
	echo "$hits"
	echo "textsize_check: FAILED - write font sizes as textsize::pt(textsize::Role::...) (src/gfx/TextSize.h)"
	exit 1
fi
# M4 Increment 9, the start-up order: "Text size" is applied once, after the settings are loaded and before the Text object (which measures) starts and before
# the first screen exists. Line numbers in App.cpp, and no other caller of setScale() anywhere.
if [[ -f "$SRC/App.cpp" ]]; then
	line() { grep -nE "$1" "$SRC/App.cpp" | grep -vE '^[0-9]+:[[:space:]]*//' | head -n1 | cut -d: -f1; }
	load="$(line 'settings_ = Settings::load\(')"; set_="$(line 'textsize::setScale\(')"; text="$(line 'text\.init\(')"; first="$(line 'makeLoadingScreen\(startup\)')"
	others="$(grep -rnE '(^|[^A-Za-z0-9_])setScale\(' --include='*.cpp' --include='*.h' --exclude=TextSize.h --exclude-dir=third_party "$SRC" | grep -c .)"
	if [[ -z "$load" || -z "$set_" || -z "$text" || -z "$first" || "$others" != 1 ]] || ! (( load < set_ && set_ < text && text < first )); then
		echo "textsize_check: FAILED - App.cpp must call textsize::setScale() once, after Settings::load and before text.init and the first screen (load=$load setScale=$set_ text.init=$text screen=$first calls=$others)"
		exit 1
	fi
fi
echo "textsize_check: no literal font size outside gfx/TextSize.h; the text size is applied at start-up"
