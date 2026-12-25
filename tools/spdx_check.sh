#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# M3 Increment 17 (AC 27): every source file ADDED since the end of M2 (git commit 5be9989, "M2 review fixes, GPL-3.0 licence") carries an
# SPDX-License-Identifier line in its first 5 lines. Vendored sources (src/third_party), fixtures, data files and documents are not checked
# (they keep their own licence texts). The M2 sources predate the per-file headers and are covered by LICENSE.
# Added means added or renamed/copied to a new path (a moved file is checked at its new name), staged or not, plus untracked files.
# The base is the commit given, else the commit whose subject is the M2 closing one (found by message, so a rebased history still works),
# else 5be9989.
#   tools/spdx_check.sh [base-commit]      exit 0 = none missing
cd "$(dirname "$0")/.." || exit 2
base="${1:-}"
[[ -n "$base" ]] || base="$(git log --format=%H --grep='^M2 review fixes, GPL-3.0 licence' -n1 2>/dev/null)"
[[ -n "$base" ]] || base=5be9989
git rev-parse --verify -q "$base^{commit}" >/dev/null || { echo "spdx_check: unknown commit $base"; exit 2; }
missing=0 count=0
while IFS= read -r f; do
	case "$f" in src/third_party/*|tests/fixtures/*|VERSION|*.png|*.ttf|*.gitkeep|*.md|*.json|*.txt|*.xml) continue ;; esac
	[[ -f "$f" ]] || continue
	count=$((count + 1))
	head -5 "$f" | grep -q "SPDX-License-Identifier: GPL-3.0-or-later" || { echo "missing: $f"; missing=$((missing + 1)); }
done < <({ git diff --name-status -M -C "$base" | awk '$1=="A"{print $2} $1~/^[RC]/{print $3}'; git ls-files --others --exclude-standard; } | sort -u)
echo "spdx_check: $count files checked, $missing without the header"
[[ $missing -eq 0 ]]
