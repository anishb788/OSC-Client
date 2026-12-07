#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fills a device folder with fake Homebrew Channel apps, to test OpenShop's installed-apps scan (M3 Increment 11).

  tools/make_fake_apps.py --root sdcard --count 250        250 folders apps/fakeapp-0001 ... each with boot.dol and meta.xml
  tools/make_fake_apps.py --root sdcard --hand TinyLoad:0.1  a "hand install" of a REAL catalog app: apps/TinyLoad with an old meta.xml
                                                           version (OpenShop then shows "Update available"); repeat --hand for more
  tools/make_fake_apps.py --root sdcard --clean            removes everything this script created (see below)

Safety rules (a real app is never touched):
  * It refuses to write into a folder that already exists WITHOUT the `.openshop-fake` marker (nothing at all is written; exit status 2).
    Re-running over its own folders is fine.
  * --prefix and --hand slugs must be plain folder names: not empty, no '/' or '\\', not starting with '.'.
  * Every folder it creates holds a file named `.openshop-fake`. --clean removes ONLY a folder that holds the marker AND whose meta.xml
    carries this tool's `<coder>OpenShop test</coder>` line. A hand install that OpenShop has since updated still holds the marker, but
    its meta.xml now comes from the archive, so --clean leaves it (and says so); remove such a folder by hand.
Stdlib only.
"""
import argparse
import os
import shutil
import sys

MARKER = ".openshop-fake"

META = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<app version="1">
  <name>{name}</name>
  <coder>OpenShop test</coder>
  <version>{version}</version>
  <release_date>20200101000000</release_date>
  <short_description>{name}</short_description>
  <long_description>Fake app made by tools/make_fake_apps.py</long_description>
</app>
"""


CODER_LINE = "<coder>OpenShop test</coder>"


def bad_name(s):
    """True when `s` is not a plain folder name this tool may create."""
    return not s or "/" in s or "\\" in s or s.startswith(".")


def conflict(apps, dirname):
    """The folder exists and is not ours (no marker): the caller must refuse."""
    d = os.path.join(apps, dirname)
    return os.path.lexists(d) and (os.path.islink(d) or not os.path.isfile(os.path.join(d, MARKER)))


def make(apps, dirname, name, version):
    """Writes one fake app; returns False and writes NOTHING when the folder exists without our marker."""
    d = os.path.join(apps, dirname)
    if conflict(apps, dirname):
        return False
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "meta.xml"), "w", encoding="utf-8") as f:
        f.write(META.format(name=name, version=version))
    with open(os.path.join(d, "boot.dol"), "wb") as f:
        f.write(b"\0" * 64)
    with open(os.path.join(d, MARKER), "w") as f:
        f.write("made by tools/make_fake_apps.py\n")
    return True


def ours(d):
    """A folder --clean may remove: a real folder with the marker and the tool's coder line in meta.xml."""
    if os.path.islink(d) or not os.path.isdir(d) or not os.path.isfile(os.path.join(d, MARKER)):
        return False
    try:
        with open(os.path.join(d, "meta.xml"), encoding="utf-8", errors="replace") as f:
            return CODER_LINE in f.read(65536)
    except OSError:
        return False


def clean(apps):
    """Removes the folders that are ours; returns (removed, kept) where kept = marked folders whose meta.xml is no longer ours."""
    n = kept = 0
    if not os.path.isdir(apps):
        return 0, 0
    for entry in sorted(os.listdir(apps)):
        d = os.path.join(apps, entry)
        if ours(d):
            shutil.rmtree(d)
            n += 1
        elif os.path.isfile(os.path.join(d, MARKER)):
            kept += 1
            print("kept %s (it has the marker but its meta.xml is not the tool's)" % d, file=sys.stderr)
    return n, kept


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default="sdcard", help="device folder (default ./sdcard; ./usbdrive for the USB drive)")
    ap.add_argument("--count", type=int, default=0, help="how many fakeapp-NNNN folders to make")
    ap.add_argument("--prefix", default="fakeapp-", help="folder name prefix (default fakeapp-)")
    ap.add_argument("--hand", action="append", default=[], metavar="SLUG[:VERSION[:NAME]]",
                    help="a hand install of a catalog app: apps/<SLUG> with a meta.xml of that version (default 0.0.1)")
    ap.add_argument("--clean", action="store_true", help="remove the folders this script made")
    a = ap.parse_args()
    apps = os.path.join(a.root, "apps")
    if a.clean:
        n, kept = clean(apps)
        print("removed %d folder(s) from %s%s" % (n, apps, "; kept %d marked folder(s) with a different meta.xml" % kept if kept else ""))
        return 0
    if a.count < 0 or a.count > 5000:
        print("--count must be 0..5000", file=sys.stderr)
        return 2
    if not os.path.isdir(a.root):
        print("%s is not a folder (run from the repo root; ./sdcard is the Dolphin SD card)" % a.root, file=sys.stderr)
        return 2
    if a.count > 0 and bad_name(a.prefix):
        print("bad --prefix %r (empty, '/', '\\\\' or a leading '.')" % a.prefix, file=sys.stderr)
        return 2
    plan = [("%s%04d" % (a.prefix, i), "Fake app %d" % i, "1.%d" % (i % 10)) for i in range(1, a.count + 1)]
    for h in a.hand:
        parts = h.split(":", 2)
        slug = parts[0]
        if bad_name(slug):
            print("bad slug in --hand %r (empty, '/', '\\\\' or a leading '.')" % h, file=sys.stderr)
            return 2
        plan.append((slug, parts[2] if len(parts) > 2 else slug, parts[1] if len(parts) > 1 and parts[1] else "0.0.1"))
    # Check everything first: one real folder in the way means NOTHING is written.
    clash = [d for d, _, _ in plan if conflict(apps, d)]
    if clash:
        print("refusing: %d target folder(s) exist without the %s marker (a real app?): %s%s" %
              (len(clash), MARKER, ", ".join(clash[:5]), " ..." if len(clash) > 5 else ""), file=sys.stderr)
        return 2
    os.makedirs(apps, exist_ok=True)
    for d, name, version in plan:
        make(apps, d, name, version)
    print("made %d fake folder(s) and %d hand install(s) in %s; folders now: %d" % (a.count, len(a.hand), apps, len(os.listdir(apps))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
