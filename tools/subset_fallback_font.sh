#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes a subset of the fallback font (M4 15) from the full M PLUS Rounded 1c Medium. The package ships the FULL file, unmodified
# (assets/fonts/fallback/fallback.ttf, user decision 2026-12-27); this script is for a smaller one, should the size ever matter. pyftsubset runs in a container; nothing is installed on the machine.
#
#   tools/subset_fallback_font.sh <MPLUSRounded1c-Medium.ttf> <out.ttf> [jis12|jis1]
#
# Source (SIL OFL 1.1, no Reserved Font Name, so a subset keeps the name):
#   https://raw.githubusercontent.com/google/fonts/bc0a790ea62a542b47a4ba2478249c0625057ae4/ofl/mplusrounded1c/MPLUSRounded1c-Medium.ttf
#   google/fonts commit bc0a790ea62a542b47a4ba2478249c0625057ae4, version 1.060, sha256 in assets/fonts/fallback/fallback.sha256
#
# jis12 (default): every character of JIS X 0208 (kana, levels 1 and 2 kanji, symbols) and of Windows code page 932 (circled numbers, the
#                  extra name kanji), plus Latin, Greek, Cyrillic, punctuation, arrows, enclosed and full-width forms.
# jis1:            the same without the level 2 and code page 932 extra kanji.
# Characters the source lacks are skipped.
set -euo pipefail
[[ $# -ge 2 ]] || { echo "usage: $0 <source.ttf> <out.ttf> [jis12|jis1]" >&2; exit 1; }
src="$(readlink -f "$1")"; out="$(readlink -f "$2")"; set_name="${3:-jis12}"
[[ "$set_name" == jis12 || "$set_name" == jis1 ]] || { echo "unknown set '$set_name' (jis12 or jis1)" >&2; exit 1; }
want="$(awk '!/^#/ { print $1; exit }' "$(dirname "$0")/../assets/fonts/fallback/fallback.sha256")"
echo "$want  $src" | sha256sum -c --quiet || { echo "$src is not the source file named above" >&2; exit 1; }
runner="$(command -v podman || command -v docker)" || { echo "needs podman or docker" >&2; exit 1; }
image=openshop-fonttools:4.60.1
"$runner" image inspect "$image" >/dev/null 2>&1 || printf 'FROM docker.io/library/python:3.12-slim\nRUN pip install --no-cache-dir fonttools==4.60.1\n' | "$runner" build -q -t "$image" -f - >/dev/null
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
mkdir "$work/in" "$work/out"
cp "$src" "$work/in/source.ttf"
"$runner" run --rm --network none -e SET="$set_name" -v "$work/in:/in:ro,Z" -v "$work/out:/out:Z" "$image" python -I -c '
import os
from fontTools import subset
cps = set()
for lo, hi in ((0x20, 0x36F), (0x370, 0x3FF), (0x400, 0x4FF), (0x1E00, 0x1EFF), (0x2000, 0x27BF), (0x3000, 0x30FF), (0x31F0, 0x33FF), (0xFF00, 0xFFEF)):
    cps.update(range(lo, hi + 1))
def decode(codec, leads, trails):
    for a in leads:
        for b in trails:
            try:
                s = bytes((a, b)).decode(codec)
            except UnicodeDecodeError:
                continue
            cps.update(map(ord, s))
# JIS X 0208 in EUC-JP: row N is byte 0xA0 + N. Rows 1-47 are the symbols, kana and level 1 kanji, rows 48-84 level 2.
full = os.environ["SET"] == "jis12"
decode("euc_jp", range(0xA1, 0xA0 + (85 if full else 48)), range(0xA1, 0xFF))
if full:
    decode("cp932", list(range(0x81, 0xA0)) + list(range(0xE0, 0xFD)), range(0x40, 0xFD))
    cps = {c for c in cps if not 0xE000 <= c <= 0xF8FF}
opts = subset.Options()
opts.name_IDs = ["*"]          # the copyright and licence records stay in the file
opts.notdef_outline = True
opts.recalc_timestamp = False  # the same input gives the same file
font = subset.load_font("/in/source.ttf", opts)
s = subset.Subsetter(opts)
s.populate(unicodes=sorted(cps))
s.subset(font)
subset.save_font(font, "/out/subset.ttf", opts)
print("characters kept:", len(font.getBestCmap()))
'
cp "$work/out/subset.ttf" "$out"
ls -l "$out" | awk '{print "bytes:", $5}'
sha256sum "$out"
