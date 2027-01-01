#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""M3 Increment 17 (AC 25): the integrity wording rule, checked on the source.

    python3 -I tools/wording_check.py        exit 0 = clean

A string literal the user can read must not call anything "secure", "verified", "safe", an "encrypted" or "https" connection or a "tamper"
check (the transfer is plain HTTP; the MD5 only detects corruption). Only "damaged" may describe a failed MD5 or size check. This scans the
string literals of every UI-facing source (all of src/install, src/ui and src/screens, headers included, plus App.cpp, core/Diag.cpp, net/Sinks.cpp and core/I18nStrings.cpp, the English text table of M4 Increment 16)
for those words; LOG(...) lines, comments and #include lines are skipped (code comments and logs may name the facts: Md5Sink.h says
"MD5 detects corruption, not tampering"). A line with snprintf / printf is NOT skipped: its format string is usually the user's text.
The text files in TEXTS (the music folder's README) are checked line by line.
Literals that are not text anybody reads (file names, JSON keys, record formats) are listed in ALLOW, with the reason. The built messages are also checked by the host tests
(install_test, toasts_test), which run the real functions; this check catches a new literal nobody tested.
"""
import glob
import re
import sys

WORDS = ("secure", "security", "verif", "tamper", "safe", "https", "encrypt")
FILES = sorted(set(glob.glob("src/install/*.cpp") + glob.glob("src/install/*.h") + glob.glob("src/ui/*.cpp") + glob.glob("src/ui/*.h") +
                   glob.glob("src/screens/*.cpp") + glob.glob("src/screens/*.h") + ["src/App.cpp", "src/core/Diag.cpp", "src/core/I18nStrings.cpp", "src/net/Sinks.cpp"]))
TEXTS = ["hbc/music-README.txt"]
# (file, literal) pairs that contain a word but are not user-visible. Keep this list short and give the reason.
ALLOW = {
    ("src/install/JobQueue.cpp", "Verifying"): "the JobState enum's name, used by LOG lines only; the user reads ProgressText's 'Checking the download'",
    ("src/install/Rules.cpp", "unsafe Unicode character"): "describe(NameReject): a log line about a refused archive entry name",
    ("src/install/ZipExtract.cpp", "encrypted entry"): "describe(ZipError): a log line; says the ZIP entry is password-protected",
    ("src/install/ZipExtract.cpp", "encrypted"): "the failure detail of such an entry (log only); not a claim about the connection",
}
LITERAL = re.compile(r'"((?:\\.|[^"\\])*)"')
# {btn:NAME} (M5 H6b) is a button's picture, not words.
PLACEHOLDER = re.compile(r"\{btn:[A-Za-z0-9_]*\}")


def strip_comment(line):
    out, i, in_str = [], 0, False
    while i < len(line):
        c = line[i]
        if in_str:
            out.append(c)
            if c == "\\" and i + 1 < len(line):
                out.append(line[i + 1]); i += 1
            elif c == '"':
                in_str = False
        elif c == '"':
            in_str = True; out.append(c)
        elif line.startswith("//", i):
            break
        else:
            out.append(c)
        i += 1
    return "".join(out)


def main():
    bad, checked = [], 0
    for path in FILES:
        try:
            lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
        except OSError:
            print("missing file:", path); return 2
        in_block = False
        for n, raw in enumerate(lines, 1):
            line = raw
            if in_block:
                if "*/" in line: line = line.split("*/", 1)[1]; in_block = False
                else: continue
            if "/*" in line and "*/" not in line.split("/*", 1)[1]:
                line = line.split("/*", 1)[0]; in_block = True
            line = strip_comment(line)
            if re.match(r"\s*#\s*include", line) or re.search(r"\b(LOG|DLOG)\s*\(", line):
                continue
            for m in LITERAL.finditer(line):
                s = m.group(1); checked += 1
                low = PLACEHOLDER.sub(" ", s).lower()
                if (path, s) in ALLOW:
                    continue
                for w in WORDS:
                    if w in low:
                        bad.append("%s:%d: \"%s\" contains \"%s\"" % (path, n, s[:70], w))
    # Text files that ship to the user: every line counts.
    for path in TEXTS:
        try:
            lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
        except OSError:
            print("missing file:", path); return 2
        for n, line in enumerate(lines, 1):
            checked += 1
            for w in WORDS:
                if w in PLACEHOLDER.sub(" ", line).lower():
                    bad.append("%s:%d: \"%s\" contains \"%s\"" % (path, n, line[:70], w))
    for b in bad:
        print(b)
    print("wording_check: %d literals in %d files, %d problems" % (checked, len(FILES) + len(TEXTS), len(bad)))
    return 1 if bad else 0


sys.exit(main())
