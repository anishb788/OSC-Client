#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# M3 Increment 17 (AC 27): checks the SOURCE.txt logic of `./dev package` in a throw-away git repo (no build, no container):
# a release needs a remote and a clean tree, credentials are stripped from the URL, the scp form becomes https, --dev marks the file.
# Also runs tools/textsize_check.sh (M4 Increment 8), tools/timing_check.sh (M4 Increment 17) and tools/i18n_check.py (M4 Increment 16).
#   tools/source_check.sh        exit 0 = all checks passed
set -u
HERE="$(cd "$(dirname "$0")/.." && pwd)"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
fails=0
check() { if "$@"; then :; else echo "FAIL: $*"; fails=$((fails + 1)); fi; }
check "$HERE/tools/textsize_check.sh" # M4 Increment 8: no literal font size outside gfx/TextSize.h
check "$HERE/tools/timing_check.sh"   # M4 Increment 17: no animation timing outside gfx/Theme.h
check python3 -I "$HERE/tools/i18n_check.py" # M4 Increment 16: no user-visible literal left in the converted files
cp "$HERE/dev" "$HERE/app.mk" "$HERE/VERSION" "$T/"
cd "$T"
git init -q . && git config user.email t@example.invalid && git config user.name t
printf 'build/\n' > .gitignore
git add -A && git commit -qm one
export DEVKITPPC=/nonexistent # no container query: "native devkitPro"
unset SOURCE_DATE_EPOCH       # SOURCE.txt then records the commit's time
run() { ./dev source "$@" 2>&1; }

# no remote: refused, nothing invented
out="$(run)"; rc=$?
check test $rc -ne 0; check grep -q "origin" <<<"$out"; check test -z "$(grep -i 'project:' <<<"$out")"

git remote add origin 'https://user:secret-token@example.invalid/owner/repo.git'
# HEAD is not on any remote-tracking branch yet: a release is refused (exit 4), --dev says so in the file
out="$(run)"; rc=$?; check test $rc -eq 4
out="$(run --dev)"; rc=$?; check test $rc -eq 0; check grep -q "not on any remote-tracking branch" <<<"$out"
git update-ref refs/remotes/origin/main HEAD
out="$(run)"; rc=$?
check test $rc -eq 0
check test -z "$(grep 'remote-tracking' <<<"$out")"
check grep -qx "OpenShop $(cat VERSION) - where to get the source" <<<"$out"
check grep -q "Project:  https://example.invalid/owner/repo" <<<"$out"
check test -z "$(grep -c 'secret-token' <<<"$out" | grep -v '^0$')"
check grep -q "Commit:   $(git rev-parse HEAD)" <<<"$out"
check grep -q "Tag:      none" <<<"$out"
check grep -q "Build time: $(git log -1 --format=%ct) (SOURCE_DATE_EPOCH)" <<<"$out"
check grep -q "run SOURCE_DATE_EPOCH=$(git log -1 --format=%ct) ./dev package" <<<"$out"
check grep -q "Build time: 12345 (SOURCE_DATE_EPOCH)" <<<"$(SOURCE_DATE_EPOCH=12345 run)"
check test -z "$(grep 'DEV PACKAGE' <<<"$out")"
git tag v9.9.9
out="$(run)"; check grep -q "Version:  v9.9.9" <<<"$out"; check grep -q "Tag:      v9.9.9" <<<"$out"

git remote set-url origin 'git@example.invalid:owner/repo.git'
out="$(run)"; check grep -q "Project:  https://example.invalid/owner/repo" <<<"$out"

# an origin that is not an http(s) URL names nowhere to download from: a local path, file://, and a bare word are all refused, even for --dev
for bad in /some/local/path file:///some/local/path ../relative repo.git; do
	git remote set-url origin "$bad"
	out="$(run --dev)"; rc=$?; check test $rc -ne 0; check grep -q "not an http(s) URL" <<<"$out"
done
git remote set-url origin 'ssh://git@example.invalid:2222/owner/repo.git'
out="$(run)"; check grep -q "Project:  https://example.invalid/owner/repo" <<<"$out"
git remote set-url origin 'http://example.invalid/owner/repo.git'
out="$(run)"; check grep -q "Project:  http://example.invalid/owner/repo" <<<"$out"
git remote set-url origin 'git@example.invalid:owner/repo.git'

# a tracked change, then a new file: dirty both times; a release is refused, --dev is marked
echo x >> .gitignore
out="$(run)"; rc=$?; check test $rc -eq 3; check grep -q -- "-dirty" <<<"$out"
out="$(run --dev)"; rc=$?; check test $rc -eq 0; check grep -q "DEV PACKAGE - NOT A RELEASE" <<<"$out"; check grep -q "UNCOMMITTED" <<<"$out"
git checkout -q .gitignore
touch newfile
out="$(run)"; rc=$?; check test $rc -eq 3 # git describe --dirty alone would miss this one
rm newfile
out="$(run)"; rc=$?; check test $rc -eq 0

# a new local commit: not on the remote-tracking branch until it is pushed (simulated by moving the ref)
echo y > file2; git add file2; git commit -qm two
out="$(run)"; rc=$?; check test $rc -eq 4
git update-ref refs/remotes/origin/main HEAD
out="$(run)"; rc=$?; check test $rc -eq 0

if [[ $fails -eq 0 ]]; then echo "source_check: all checks passed"; else echo "source_check: $fails FAILED"; exit 1; fi
