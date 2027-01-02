#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""M4 Increment 16: the converted files hold no user-visible literal, and the text table matches what the sources ask for.

    python3 -I tools/i18n_check.py          exit 0 = clean
    python3 -I tools/i18n_check.py --list   also print every literal the allow-list let through
    python3 -I tools/i18n_check.py --lang FILE   check that lang file's button placeholders (besides lang/*.ini and hbc/lang/*.ini)

1. In every file of CONVERTED, a string literal with a letter in it is reported unless it is a text key (the key of tr / trc / trf, or a
   dotted name that is in the table), part of a LOG call, an id (makeId, `.id =`), an #include, or listed in ALLOW with its reason.
   Comments are skipped.
2. Every key the sources name (tr / trc / trf, anywhere under src/) is in core/I18nStrings.cpp.
3. Every key in the table is named somewhere under src/ (no dead entries), is lower case, appears once, and its text neither starts nor ends
   with a space (a lang file's values are trimmed).
4. Button placeholders (M5 H6b): every {btn:NAME} in the table and in a lang file is whole and names a button of gfx/GlyphText.h, and a lang
   file's text names the same buttons as the English text of its key (the app then shows the English one).

Files still to convert (Increment 29) are NOT in CONVERTED: install/ except the Replace question and the installs-to line (in install/Messages.cpp,
checked by its functions below), ui/Toasts.cpp, the Downloads, My apps and Loading screens, and the error texts in net/Sinks.cpp, catalog/OscApi.cpp and catalog/NetLoader.cpp
(they fill {0} of "Couldn't refresh" and show on the Loading screen's error). The debug overlay
(core/Diag.cpp) and the DEBUGTOOLS screens stay English for good.
"""
import glob
import re
import sys

CONVERTED = [
    "src/App.cpp", "src/App.h", "src/catalog/Catalog.cpp", "src/core/HelpTypes.h", "src/core/QuitFlow.h",
    "src/screens/HomeScreen.cpp", "src/screens/HomeMenu.cpp", "src/screens/HomeMenu.h", "src/core/HomeMenu.h", "src/screens/ListScreen.cpp", "src/screens/DetailScreen.cpp", "src/screens/SearchScreen.cpp",
    "src/screens/SettingsScreen.cpp", "src/screens/HelpScreen.cpp", "src/screens/HelpContent.cpp", "src/screens/HelpContent.h",
    "src/screens/CreditsScreen.cpp", "src/screens/CreditsContent.cpp", "src/screens/CreditsContent.h",
    "src/screens/LicensesScreen.cpp", "src/screens/LicenseContent.cpp", "src/screens/LicenseContent.h",
    "src/screens/MusicScreen.cpp", "src/screens/MusicPickerScreen.cpp",
    "src/ui/Widgets.cpp", "src/ui/Widgets.h", "src/ui/SettingsRows.cpp", "src/ui/SettingsRows.h", "src/ui/HelpLayout.cpp", "src/ui/HelpLayout.h",
    "src/ui/CreditsLayout.cpp", "src/ui/LicenseLayout.cpp", "src/ui/DetailLayout.cpp", "src/ui/DialogLayout.cpp", "src/ui/PlayerModel.cpp",
    "src/ui/Ui.cpp", "src/ui/HomeLayout.h", "src/ui/TopBarLayout.h",
]
# Functions of a file that is otherwise left for Increment 29, converted now (the Replace question is measured for its fit).
CONVERTED_FUNCTIONS = {"src/install/Messages.cpp": ["installsToLine", "replaceConfirmText", "replaceTooLongText", "megabytes", "freeMegabytes"]}

# (file, literal or regex) -> why a user never reads it, or why it is not translated. Keep it narrow.
ALLOW = {
    "src/App.cpp": {
        r"not there|read|too large \(over 256 KB\), ignored|could not be read, ignored": "the lang file's status, debug log only",
        # start-up, errors and files: log or file-format text
        r"/(debuglog|exitwatch|nettest)\.txt": "file names", r"/exittest.*|/counter\.txt|r?b|wb|%d\\n": "exit-test files and modes",
        r"/cache|/fonts/fallback\.ttf|/lang|-|\.ini": "paths", r"debuglog|exitwatch": "file name stems", r"/:": "path separators",
        r"unknown|%Y-%m-%d %H:%M:%S UTC": "the build time in the log",
        r"bg:|nettest=.*": "net test script",
        r"Games|games": "the list the dev start screen 'list' opens",
        r"home|search|list|detail|detail:|downloads|myapps|settings|music|musicpicker|help|credits|licenses|dialog|widgets|glyphs|settingsend|settingsreset|sfxtest": "dev start screen names",
        r"yes|installed|everything|whole|failed|app": "dev option values and made-up toast slugs",
        r"BLUE.*|not started.*|yes|no.*": "exit-test log",
        r"\[nettest\] .*": "net test log", r"exit|power off|reset": "log words",
        r"App|Snes9x GX|snes9xgx|CavEX|cavex|WiiMC|wiimc|Flapwii Bird|flapwiibird|long|The Extraordinarily Long .*": "made-up apps of devtoast= (DEBUGTOOLS)",
        r"updated|deleted|longname|mixed|summaryfail|summary": "devtoast= kinds",
        r"before job window|job window|periodic| \(commit\)| \(internal job\)": "perf / audio log labels",
        r"vol|sfx|next|prev|toggle|track|mode": "musicdemo= verbs",
        r"entry|Latin café .*": "testtext= (DEBUGTOOLS), a font test string",
    },
    "src/core/QuitFlow.h": {r"job|download|extract|commit|question|delete": "triggerat= dev values"},
    "src/screens/ListScreen.cpp": {r"v": "the version prefix, as in v1.2", r"WRITES_TO_NAND": "catalog flag"},
    "src/screens/DetailScreen.cpp": {r":/apps/": "a path on the card", r"WRITES_TO_NAND|DEPRECATED|AI_ASSISTED": "catalog flags"},
    "src/ui/Widgets.cpp": {r"games|emulators|utilities|media|demos": "category identifiers", r"topbar:(downloads|refresh|settings)": "focus ids"},
    "src/ui/Widgets.h": {r"TopBarAction, the icon .*": "static_assert message"},
    "src/catalog/Catalog.cpp": {
        r"wii_remote|nunchuk|classic_controller|gamecube_controller|usb_keyboard|wii_zapper|sdhc|wii|vwii|wii_mini": "catalog identifiers",
        r"DEPRECATED|WRITES_TO_NAND": "catalog flags",
        r"http://|https://|/apps/": "URL and path prefixes",
        r"demos|emulators|games|media|utilities|Demos|Emulators|Games|Media|Utilities": "categoryTitle: the names it recognizes (shown from the table)",
    },
    "src/screens/SearchScreen.cpp": {
        r"1234567890|qwertyuiop|asdfghjkl'|zxcvbnm-\.\+": "the on-screen keyboard's keys",
    },
    "src/screens/LicenseContent.cpp": {r"gpl|ofl|notices|C": "entry ids and extern \"C\""},
    "src/screens/CreditsContent.cpp": {},
    "src/ui/SettingsRows.cpp": {
        r"music|help|credits|textsize|appsdevice|checkdownloads|showdeprecated|showunsupported|debugoverlay|musicvolume|sfxvolume|playmode|reset": "row ids",
        r"music/": "path prefix",
    },
    "src/ui/LicenseLayout.cpp": {r"Copyright|\(c\)|\(C\)|a\) |\\xC2\\xA9": "how the (English, legal) licence files are reflowed"},
    "src/install/Messages.cpp": {r":/apps/": "a path on the card"},
}

KEY_CALL = re.compile(r'\b(?:tr|trc|trf)\(\s*(?:[^()"]*\?\s*)?"([a-z0-9_.]+)"(?:\s*:\s*"([a-z0-9_.]+)")?')
LITERAL = re.compile(r'"((?:\\.|[^"\\\n])*)"')
LOGGERS = re.compile(r'\b(LOG|DLOG|EXIT_STEP|asm)\s*\(')


def strip_comments(src):
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if c in "\"'":
            j = i + 1
            while j < n and src[j] != c and src[j] != "\n":
                j += 2 if src[j] == "\\" else 1
            out.append(src[i:j + 1])
            i = j + 1
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * src.count("\n", i, j))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def blank_calls(src, pattern):
    """Blanks every call matched by `pattern` (up to its closing parenthesis), keeping the line numbers."""
    pos = 0
    while True:
        m = pattern.search(src, pos)
        if not m:
            return src
        depth, i = 1, m.end()
        while i < len(src) and depth:
            c = src[i]
            if c == '"' or c == "'":
                i += 1
                while i < len(src) and src[i] != c:
                    i += 2 if src[i] == "\\" else 1
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            i += 1
        src = src[:m.start()] + re.sub(r"[^\n]", " ", src[m.start():i]) + src[i:]
        pos = m.start()


def function_body(src, name):
    m = re.search(r"^[\w:<>, ]+\b%s\([^;{]*\)\s*\{" % name, src, re.M)
    if not m:
        return None
    end = src.find("\n}", m.end())
    return "\n" * src.count("\n", 0, m.start()) + src[m.start():end]


def table():
    src = strip_comments(open("src/core/I18nStrings.cpp", encoding="utf-8").read())
    out = []
    for m in re.finditer(r'\{\s*"((?:\\.|[^"\\])*)"\s*,\s*((?:"(?:\\.|[^"\\])*"\s*)+)\}', src):
        out.append((m.group(1), "".join(LITERAL.findall(m.group(2)))))
    return out


# gfx/GlyphText.h's kPlaceholders.
BUTTONS = ("POINT", "A", "B", "PLUS", "MINUS", "1", "2", "HOME", "DPAD")


def buttons(text):
    """(the buttons a text names, sorted; the placeholders that name none or are not closed)"""
    text = text.replace("{{", "  ")
    good, bad = [], []
    for m in re.finditer(r"\{btn:([^{}]*)(\}?)", text):
        (good if m.group(2) and m.group(1) in BUTTONS else bad).append(m.group(1) if m.group(2) and m.group(1) in BUTTONS else m.group(0))
    return sorted(good), bad


def check_lang(path, english, problems):
    try:
        lines = open(path, encoding="utf-8-sig", errors="replace").read().split("\n")
    except OSError:
        problems.append("missing file: " + path)
        return
    for n, line in enumerate(lines, 1):
        key, eq, value = line.partition("=")
        key, value = key.strip().lower(), value.strip()
        if not eq or key.startswith((";", "#")) or key not in english or not value:
            continue
        named, bad = buttons(value)
        for b in bad:
            problems.append("%s:%d: %s: \"%s\" is not a button placeholder" % (path, n, key, b))
        if not bad and named != buttons(english[key])[0]:
            problems.append("%s:%d: %s: names the buttons %s, English %s (the app shows the English text)" % (path, n, key, named, buttons(english[key])[0]))


def main():
    verbose = "--list" in sys.argv
    problems, allowed, checked = [], [], 0
    entries = table()
    keys = [k for k, _ in entries]
    known = set(keys)
    for k, text in entries:
        if keys.count(k) > 1:
            problems.append("table: key %s appears twice" % k)
        if k != k.lower():
            problems.append("table: key %s is not lower case" % k)
        if not text or text != text.strip(" "):
            problems.append("table: %s is empty or starts / ends with a space" % k)

    for k, text in entries:
        for b in buttons(text)[1]:
            problems.append("table: %s: \"%s\" is not a button placeholder" % (k, b))
    english = dict(entries)
    langs = sorted(glob.glob("lang/*.ini") + glob.glob("hbc/lang/*.ini"))
    langs += [sys.argv[i + 1] for i, a in enumerate(sys.argv[:-1]) if a == "--lang"]
    for path in langs:
        check_lang(path, english, problems)

    everything = ""
    for path in sorted(glob.glob("src/**/*.cpp", recursive=True) + glob.glob("src/**/*.h", recursive=True)):
        if path in ("src/core/I18nStrings.cpp", "src/core/I18n.h"):
            continue
        src = strip_comments(open(path, encoding="utf-8").read())
        everything += src
        for m in KEY_CALL.finditer(src):
            for k in m.groups():
                if k and k not in known and not k.endswith("."):
                    problems.append("%s: key %s is not in the table" % (path, k))
    for k in sorted(known):
        if '"%s"' % k not in everything:
            problems.append("table: key %s is not used" % k)

    targets = [(p, None) for p in CONVERTED] + [(p, f) for p, fs in CONVERTED_FUNCTIONS.items() for f in fs]
    for path, function in targets:
        try:
            src = strip_comments(open(path, encoding="utf-8").read())
        except OSError:
            problems.append("missing file: " + path)
            continue
        if function:
            src = function_body(src, function)
            if src is None:
                problems.append("%s: function %s not found" % (path, function))
                continue
        src = blank_calls(src, LOGGERS)
        src = blank_calls(src, re.compile(r"\bmakeId\s*\("))
        for n, line in enumerate(src.split("\n"), 1):
            if re.match(r"\s*#\s*include", line) or re.search(r"\.id\s*=\s*\"", line):
                continue
            for m in LITERAL.finditer(line):
                s = m.group(1)
                checked += 1
                # what is left once escapes and printf / {0} holes are gone must hold no letter
                bare = re.sub(r"\\x[0-9A-Fa-f]{2}|\\.|%[-0-9.]*[a-zA-Z]+|\{\d\}", "", s)
                if not any(ch.isalpha() for ch in bare) or s in known:
                    continue
                rule = next((r for r in ALLOW.get(path, {}) if re.fullmatch(r, s)), None)
                if rule:
                    allowed.append("%s:%d: \"%s\" (%s)" % (path, n, s, ALLOW[path][rule]))
                    continue
                problems.append("%s:%d: literal \"%s\" is not behind tr()" % (path, n, s[:70]))
    if verbose:
        print("\n".join(allowed))
    for p in problems:
        print(p)
    print("i18n_check: %d keys, %d literals in %d converted files, %d allowed, %d problems"
          % (len(known), checked, len(CONVERTED) + len(CONVERTED_FUNCTIONS), len(allowed), len(problems)))
    return 1 if problems else 0


sys.exit(main())
