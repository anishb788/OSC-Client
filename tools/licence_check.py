#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""M3 Increment 17 (AC 27, AC 15): every library the Wii link pulled in has a notice, and the link uses only what the devkitppc image offers.

    python3 -I tools/licence_check.py [build/OpenShop.elf.map] [THIRD_PARTY_NOTICES.txt]

Reads the archive members the linker included (the "Archive member included to satisfy reference" part of the map), groups them by library
and checks (1) that the library is known and its name is a section title (or a row of the summary table) of THIRD_PARTY_NOTICES.txt, (2) that nothing outside the image's
toolchain / libogc / portlibs trees was linked, (3) that none of the libraries libzip could drag in (lzma, zstd, an SSL or crypto library)
is there, (4) that the vendored MD5 object was linked, (5) that the embedded third-party artwork has its notice, README and images. Prints the table; exit 0 = all good, 1 = a problem. Build first: ./dev build
"""
import os
import re
import sys

# archive file name -> (what it is, keyword that must appear in THIRD_PARTY_NOTICES.txt)
KNOWN = {
    "libSDL2.a": ("SDL2", "SDL2"), "libSDL2main.a": ("SDL2", "SDL2"), "libSDL2_image.a": ("SDL2_image", "SDL2_image"),
    "libSDL2_mixer.a": ("SDL2_mixer", "SDL2_mixer"), "libSDL2_ttf.a": ("SDL2_ttf", "SDL2_ttf"),
    "libfreetype.a": ("FreeType", "FreeType"), "libharfbuzz.a": ("HarfBuzz", "HarfBuzz"), "libpng16.a": ("libpng", "libpng"),
    "libz.a": ("zlib", "zlib"), "libbz2.a": ("bzip2", "bzip2"), "libbrotlicommon.a": ("Brotli", "Brotli"), "libbrotlidec.a": ("Brotli", "Brotli"),
    "libzip.a": ("libzip", "libzip"), "libjansson.a": ("jansson", "jansson"), "libogg.a": ("libogg", "libogg"), "libopus.a": ("Opus", "Opus"),
    "libopusfile.a": ("opusfile", "opusfile"), "libmodplug.a": ("libmodplug", "libmodplug"),
    "libogc.a": ("libogc", "libogc"), "libfat.a": ("libfat", "libfat"), "libwiiuse.a": ("wiiuse", "wiiuse"), "libbte.a": ("bte (lwBT)", "bte"),
    "libwiikeyboard.a": ("libwiikeyboard", "wiikeyboard"), "libaesnd.a": ("aesnd", "aesnd"),
    "libc.a": ("newlib", "newlib"), "libm.a": ("newlib (libm)", "libm"), "libsysbase.a": ("newlib (libsysbase)", "libsysbase"),
    "libstdc++.a": ("libstdc++", "libstdc++"), "libgcc.a": ("libgcc", "libgcc"),
}
# third-party artwork built into the binary: (the folder it is in, keyword that must appear in a notices title)
ASSETS = (("assets/cursors", "Wii Homebrew Cursors"),)
# trees the image provides; anything else would be a library the image does not have
ALLOWED_PREFIXES = ("/opt/devkitpro/",)
FORBIDDEN = ("lzma", "zstd", "ssl", "crypto", "nettle", "gnutls", "mbedtls", "gcrypt", "xz")


def headings(lines):
    """The places a library is NAMED as a notice: a section title (the line between two ==== rules) or the first column of a row of the summary
    table at the top (two spaces, a name, a gap of two or more spaces). Body text does not count: a licence text that merely mentions "zlib"
    is not a notice for zlib."""
    out = []
    for i, line in enumerate(lines):
        if 0 < i < len(lines) - 1 and lines[i - 1].startswith("====") and lines[i + 1].startswith("===="):
            out.append(line)
        else:
            m = re.match(r"^  (\S.*?)\s{2,}\S", line)
            if m:
                out.append(m.group(1))
    return out


def has_title(titles, keyword):
    """keyword as a whole name (not inside another word) in one of the titles, case-insensitive."""
    pat = re.compile(r"(?<![\w+])" + re.escape(keyword) + r"(?![\w+])", re.I)
    return any(pat.search(t) for t in titles)


def main():
    mapfile = sys.argv[1] if len(sys.argv) > 1 else "build/OpenShop.elf.map"
    notices = sys.argv[2] if len(sys.argv) > 2 else "THIRD_PARTY_NOTICES.txt"
    text = open(mapfile, errors="replace").read()
    start = text.index("Archive member included")
    stop = text.find("Discarded input sections", start)
    section = text[start:stop if stop > 0 else len(text)]
    members = {}
    for m in re.finditer(r"^(/\S+?\.a)\(([^)]+)\)", section, re.M):
        members.setdefault(m.group(1), set()).add(m.group(2))
    notice_lines = open(notices, errors="replace").read().split("\n")
    titles = headings(notice_lines)
    problems = []
    print("%-26s %-8s %s" % ("archive", "members", "notice"))
    for path, objs in sorted(members.items()):
        name = path.rsplit("/", 1)[-1]
        kind = KNOWN.get(name)
        if not path.startswith(ALLOWED_PREFIXES):
            problems.append("%s is outside the devkitPro image trees" % path)
        if any(f in name.lower() for f in FORBIDDEN):
            problems.append("%s is a library the plan keeps out (lzma, zstd, SSL, crypto)" % name)
        if not kind:
            problems.append("%s has no entry in the licence table of this script (add it, and its notice)" % name)
            print("%-26s %-8d %s" % (name, len(objs), "UNKNOWN"))
            continue
        ok = has_title(titles, kind[1])
        if not ok:
            problems.append("%s: no '%s' in %s" % (name, kind[1], notices))
        print("%-26s %-8d %s %s" % (name, len(objs), "ok " if ok else "MISSING", kind[0]))
    # vendored sources: their objects are in the map as plain object files
    md5 = re.search(r"^\s*\.text\S*\s+0x\S+\s+0x\S+\s+\S*md5\S*\.o", text, re.M) or re.search(r"\bmd5\.o\b", text)
    print("%-26s %-8s %s" % ("src/third_party/md5", "linked" if md5 else "ABSENT", "ok  MD5 (public domain)" if has_title(titles, "MD5") else "MISSING"))
    if not md5:
        problems.append("the vendored MD5 object is not in the map")
    if not has_title(titles, "MD5"):
        problems.append("no MD5 entry in " + notices)
    for folder, title in ASSETS:
        ok = has_title(titles, title) and all(os.path.isfile(os.path.join(folder, f)) for f in ("README.txt", "generic_point.png", "generic_b-button.png", "shadow_point.png", "shadow_b-button.png"))
        if not ok:
            problems.append("%s: no '%s' section in %s, or its README.txt / images are missing" % (folder, title, notices))
        print("%-26s %-8s %s %s" % (folder, "embedded", "ok " if ok else "MISSING", title))
    for p in problems:
        print("PROBLEM:", p)
    print("licence_check: %s (%d archives)" % ("FAILED" if problems else "all linked libraries have a notice, nothing outside the image", len(members)))
    return 1 if problems else 0


sys.exit(main())
