// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/Messages.h"

#include "core/I18n.h"
#include "gfx/GlyphText.h"
#include "gfx/TextSize.h"
#include "gfx/TextRuns.h"
#include "gfx/Wrap.h"
#include "install/Rules.h" // foldKey

#include <algorithm>
#include <vector>

namespace install {

const char* deviceName(Device d) { return deviceLabel(d); }

std::string megabytes(uint64_t bytes) {
	constexpr uint64_t kMb = 1024 * 1024;
	uint64_t mb = bytes / kMb + (bytes % kMb ? 1 : 0);
	if (mb < 1) mb = 1;
	return trf("size.mb", {std::to_string(mb)});
}

std::string freeMegabytes(uint64_t bytes) {
	constexpr uint64_t kMb = 1024 * 1024;
	if (bytes < kMb) return std::string(tr("size.mb_less_than_one"));
	return trf("size.mb", {std::to_string(bytes / kMb)});
}

namespace {
// An untrusted (already validated) archive name, made safe to show: C0, DEL and C1 (U+0080..U+009F, "C2 80".."C2 9F") controls
// become '?', invisible direction / zero-width characters are removed, and (unless `cut60` is false: the replace question names everything in full) the result is cut to 60 bytes with "..." without ever ending inside a UTF-8 sequence.
std::string shown(const std::string& n, bool cut60 = true) {
	std::string s;
	for (size_t i = 0; i < n.size(); i++) {
		const unsigned char c = static_cast<unsigned char>(n[i]);
		const unsigned char c1 = i + 1 < n.size() ? static_cast<unsigned char>(n[i + 1]) : 0, c2 = i + 2 < n.size() ? static_cast<unsigned char>(n[i + 2]) : 0;
		// Invisible formatting characters are dropped (review 2026-12-05): U+200B..U+200F (zero-width, direction marks), U+202A..U+202E and U+2066..U+2069 (bidi
		// embeddings, overrides and isolates: a name could make the text around it read backwards) and U+FEFF (BOM / zero-width no-break space).
		if (c == 0xE2 && c1 == 0x80 && ((c2 >= 0x8B && c2 <= 0x8F) || (c2 >= 0xAA && c2 <= 0xAE))) i += 2;
		else if (c == 0xE2 && c1 == 0x81 && c2 >= 0xA6 && c2 <= 0xA9) i += 2;
		else if (c == 0xEF && c1 == 0xBB && c2 == 0xBF) i += 2;
		else if (c < 0x20 || c == 0x7f) s += '?';
		else if (c == 0xC2 && i + 1 < n.size() && static_cast<unsigned char>(n[i + 1]) >= 0x80 && static_cast<unsigned char>(n[i + 1]) <= 0x9F) {
			s += '?';
			i++;
		} else s += static_cast<char>(c);
	}
	s = glyphtext::stripReserved(s); // a name can't draw a button (M5 H6b)
	if (cut60 && s.size() > 60) {
		size_t cut = 57;
		while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--; // s[cut] continues a character: drop the whole character
		s = s.substr(0, cut) + "...";
	}
	return s;
}

// The installer joins several folder names with ", " (a single name seldom has one): "folders ... (a, b)" against "a folder ... (a)".
bool listsSeveral(const std::string& names) { return names.find(", ") != std::string::npos; }
} // namespace

std::string installErrorText(InstallError e, Device device, uint64_t needed, uint64_t freeBytes, const std::string& name) {
	const std::string dev = device == Device::None ? "the card" : std::string("the ") + deviceName(device);
	switch (e) {
	case InstallError::Damaged: return "The download was damaged. Please try again.";
	case InstallError::ListingMismatch: return "The shop's file doesn't match its listing right now. Try again later.";
	case InstallError::NoSpace:
		return "Not enough space on " + dev + ": about " + megabytes(needed) + " is needed, " + freeMegabytes(freeBytes) + " is free.";
	case InstallError::NoAppsDevice: return "No SD card or USB drive found.";
	case InstallError::NotOurServer: return "This app can't be downloaded from here.";
	case InstallError::CantInstall: return "This app can't be installed.";
	case InstallError::NetworkDown: return "The Wii isn't connected to the internet. Check your network settings.";
	case InstallError::WriteFailed: return "Couldn't write to " + dev + ". It may be full, locked or removed.";
	case InstallError::Unavailable: return "Downloads aren't available right now.";
	case InstallError::DiskUnreadable: return "Couldn't read how much space is left on " + dev + ".";
	case InstallError::UnreadableArchive: return "This app's download couldn't be unpacked.";
	case InstallError::UnsupportedArchive: return "This app's download has contents OpenShop won't install.";
	case InstallError::FolderExists:
		return name.empty() ? "A folder with this app's name already exists on " + dev + "."
		                    : "A folder " + shown(name) + " already exists on " + dev + ".";
	case InstallError::FolderOwned:
		return "Another app you installed uses a folder this app needs, and that changed while OpenShop was checking. Nothing was changed. Press Download again to be asked.";
	case InstallError::ReplaceShared:
		return (name.empty() ? std::string("The app that uses this folder") : shown(name)) +
		       " can't be removed completely, because another app you installed also uses a folder or file of it. Nothing was changed.";
	case InstallError::ReplaceBlocked:
		return (name.empty() ? std::string("The app that uses this folder") : shown(name)) +
		       " can't be removed completely, because a folder or file of it isn't one OpenShop created and may remove, or couldn't be read. Nothing was changed.";
	case InstallError::ReplaceFileOnly:
		return (name.empty() ? std::string("Another app") : shown(name)) + " also keeps files in a folder this app needs. Delete it first, then try again. Nothing was changed.";
	case InstallError::ReplaceTooLong: return replaceTooLongText();
	case InstallError::UndeclaredFolders:
		return name.empty() ? "This app wants to add folders the shop didn't list, so it can't be installed yet."
		                    : listsSeveral(name)
		                          ? "This app wants to add folders the shop didn't list (" + shown(name) + "), so it can't be installed yet."
		                          : "This app wants to add a folder the shop didn't list (" + shown(name) + "), so it can't be installed yet.";
	case InstallError::RecordsUnreadable: return "Couldn't read the list of installed apps on " + dev + ".";
	case InstallError::TooManyFiles: return "This app has too many files to update.";
	case InstallError::CommitFailed: return "The app couldn't be installed on " + dev + ".";
	case InstallError::Interrupted: return "The install was interrupted. OpenShop finishes or undoes it the next time it starts.";
	}
	return "Something went wrong.";
}

std::string installErrorSummary(InstallError e) {
	switch (e) {
	case InstallError::Damaged: return "download damaged";
	case InstallError::ListingMismatch: return "shop file doesn't match its listing";
	case InstallError::NoSpace: return "not enough space";
	case InstallError::NoAppsDevice: return "no SD card or USB drive";
	case InstallError::NotOurServer: return "can't be downloaded from here";
	case InstallError::CantInstall: return "can't be installed";
	case InstallError::NetworkDown: return "no internet connection";
	case InstallError::WriteFailed: return "couldn't write to the card";
	case InstallError::Unavailable: return "downloads aren't available";
	case InstallError::DiskUnreadable: return "couldn't read the free space";
	case InstallError::UnreadableArchive: return "download couldn't be unpacked";
	case InstallError::UnsupportedArchive: return "contents not accepted";
	case InstallError::FolderExists: return "a folder with this name exists";
	case InstallError::FolderOwned: return "another app uses this folder";
	case InstallError::ReplaceShared: return "old app is shared with another app";
	case InstallError::ReplaceBlocked: return "old app can't be removed completely";
	case InstallError::ReplaceFileOnly: return "another app keeps files in the folder";
	case InstallError::ReplaceTooLong: return "the replace question is too long to show";
	case InstallError::UndeclaredFolders: return "it adds folders the shop didn't list";
	case InstallError::RecordsUnreadable: return "records can't be read";
	case InstallError::TooManyFiles: return "too many files";
	case InstallError::CommitFailed: return "couldn't be installed";
	case InstallError::Interrupted: return "install interrupted";
	}
	return kSummaryGeneric;
}

std::string journalBlockerSummary(const std::string& reasonText) {
	if (reasonText == kJournalRestartText) return "an unfinished install is in the way";
	if (reasonText == kJournalUnreadableText) return "an unfinished install can't be read";
	return {};
}

std::string refusalText(InstallRefusal r, uint64_t archiveSize) {
	switch (r) {
	case InstallRefusal::None: return "";
	case InstallRefusal::NoArchiveUrl: return "This app has no download.";
	case InstallRefusal::BadMd5: return "This app's download information is incomplete.";
	case InstallRefusal::UnknownPackage: return "This kind of app can't be installed.";
	case InstallRefusal::BadArchiveSize:
		return archiveSize == 0 ? "This app's download information is incomplete." : "This app's download is too large.";
	case InstallRefusal::ArchiveTooLarge: return "This app's download is too large.";
	case InstallRefusal::BadInstallSize: return "This app's download information is incomplete.";
	case InstallRefusal::InstallTooLarge: return "This app is too large to install.";
	case InstallRefusal::NoAppDir: return "This app's download information is incomplete.";
	}
	return "This app can't be installed.";
}

uint32_t confirmFlags(const AppEntry& app) {
	return (app.hasFlag("WRITES_TO_NAND") ? kFlagNand : 0u) | (app.hasFlag("DEPRECATED") ? kFlagDeprecated : 0u);
}

uint32_t confirmFlags(const AppEntry& app, Console console) {
	return confirmFlags(app) | (consolerules::unsupported(app.platforms, console) ? kFlagConsole : 0u);
}

std::string consoleWarningText(Console console) {
	return std::string("This app isn't made for your ") + consoleName(console) + ". It may not start, or may not work properly.";
}

std::string shownName(const std::string& n) { return shown(n); }

std::string installsToLine(Device device) {
	return std::string(tr(device == Device::Sd ? "install.to_sd" : device == Device::Usb ? "install.to_usb" : "install.to_any"));
}

namespace {
// `s` (already made safe by shown()) cut to `limit` bytes on a character boundary, "..." appended when cut.
std::string cutTo(std::string s, size_t limit) {
	if (s.size() > limit) {
		size_t cut = limit - 3;
		while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;
		s = s.substr(0, cut) + "...";
	}
	return s;
}
// The title's app name: short enough for one line of the dialog (also used for the app in the body).
std::string titleName(const std::string& name) { return cutTo(shown(name), 24); }
// "<verb> the existing <dir> folder?" when that fits the dialog's title line (about 35 characters at 640x480, the body names the folder in
// full), else the same question without the name.
std::string folderTitle(const char* verb, const std::string& dir) {
	const std::string named = std::string(verb) + " the existing " + shown(dir) + " folder?";
	return named.size() <= 35 ? named : std::string(verb) + " the existing folder?";
}
// EVERY name in full with `prefix` in front, never cut and never "and N more" (the replace question must say all that is removed).
std::string listAll(const std::vector<std::string>& v, const std::string& prefix) {
	std::string s;
	for (size_t i = 0; i < v.size(); i++) s += (i ? ", " : "") + prefix + shown(v[i], false);
	return s;
}

// Up to three names (each cut to 24 bytes, `prefix` in front), then "and N more": "a, b, c and 2 more". The list never grows with the archive.
std::string listNames(const std::vector<std::string>& v, const std::string& prefix) {
	constexpr size_t kMaxNames = 3;
	std::string s;
	const size_t n = std::min(v.size(), kMaxNames);
	for (size_t i = 0; i < n; i++) s += (i ? ", " : "") + prefix + cutTo(shown(v[i]), 24);
	if (v.size() > n) s += " and " + std::to_string(v.size() - n) + " more";
	return s;
}
} // namespace

ConfirmText flagConfirmText(uint32_t flags, const std::string& name, Device device, bool update, Console console) {
	ConfirmText t;
	t.title = std::string(update ? "Update " : "Install ") + titleName(name) + "?";
	if (flags & kFlagNand)
		t.warning = "This app can change your console's system memory. Using it incorrectly can make your Wii stop working.";
	if (flags & kFlagDeprecated) t.message = "This app is marked as deprecated. It may be out of date or no longer work.";
	if (flags & kFlagConsole) t.message += (t.message.empty() ? "" : "\n\n") + consoleWarningText(console);
	t.footnote = installsToLine(device);
	t.confirmLabel = std::string(update ? "Update" : "Install") + (flags & kFlagConsole ? " anyway" : "");
	return t;
}

ConfirmText folderConfirmText(const ConfirmRequest& req, const std::string& name, Device device, const std::string& deviceIdText) {
	if (!req.replaceApps.empty()) return replaceConfirmText(name, req.replaceApps[0], device, deviceIdText, true, req.replacePos, req.replaceCount); // the job-time replace question (Increment 19), asked on its own
	ConfirmText t;
	const std::string app = titleName(name);
	const std::string card = device == Device::None ? "card" : deviceName(device);
	const std::string pre = deviceIdText + ":/apps/";
	const size_t nRep = req.replaceDirs.size(), nUnsure = req.unsureDirs.size();
	std::string rep, unsure, add;
	if (nRep == 1) {
		rep = pre + shown(req.replaceDirs[0]) + " is already on your " + card + " and doesn't look like part of " + app + ". Files that " + app +
		      " also has will be replaced. Other files in the folder are kept.";
	} else if (nRep > 1) {
		rep = "These folders are already on your " + card + " and don't look like part of " + app + ": " + listNames(req.replaceDirs, pre) +
		      ". Files that " + app + " also has will be replaced. Other files in the folders are kept.";
	}
	// A folder named like the app whose owner cannot be ruled out because some app records could not be read.
	if (nUnsure == 1) {
		unsure = "OpenShop can't tell whether " + pre + shown(req.unsureDirs[0]) +
		         " belongs to another app, because some app records couldn't be read. Files that " + app + " also has will be replaced. Other files in the folder are kept.";
	} else if (nUnsure > 1) {
		unsure = "OpenShop can't tell whether these folders belong to another app, because some app records couldn't be read: " +
		         listNames(req.unsureDirs, pre) + ". Files that " + app + " also has will be replaced. Other files in the folders are kept.";
	}
	if (!req.undeclared.empty())
		add = app + " wants to add " + (req.undeclared.size() == 1 ? "a folder" : "folders") + " the shop didn't list: " + listNames(req.undeclared, "/") +
		      ". Files already there with the same names will be replaced.";
	if (nRep == 1 && nUnsure == 0) t.title = folderTitle("Replace", req.replaceDirs[0]);
	else if (nRep == 0 && nUnsure == 1) t.title = folderTitle("Use", req.unsureDirs[0]);
	else if (nRep + nUnsure > 1) t.title = "Replace existing folders?";
	else t.title = req.undeclared.size() == 1 ? "Add a new folder?" : "Add new folders?";
	for (const std::string* para : {&rep, &unsure, &add})
		if (!para->empty()) t.message += (t.message.empty() ? "" : "\n\n") + *para;
	t.footnote = installsToLine(device);
	t.confirmLabel = nRep ? "Replace" : "Continue";
	return t;
}

// ---- Replace (Increment 19) ----
namespace {
// A width that is never LESS than the real one (the dialog's Medium font, hinted, kerning ignored): the advance of each ASCII character at 15 pt measured
// from the font's glyph metrics (TTF_GlyphMetrics, hinted light; not TTF_SizeUTF8, which gives the ink width of a single glyph) (+ 1 px of slack per 4
// characters and 3 px flat, rounded up). Any other character counts 16 px (a box is at most one em: gfx/TextRuns.h), except the glyphs below, which one of
// the two fonts draws wider than that and which count 23 px. Scaled for other sizes. A button's mark (M5 H6b) counts its glyph's width at `pt`,
// or its bracketed name's if that is wider (what is written when the glyph can't be drawn). ConfirmText that "fits" by this measure fits when drawn.
constexpr unsigned char kAdv15[95] = {4, 5, 6, 10, 9, 13, 11, 4, 6, 6, 8, 11, 5, 7, 5, 7, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 6, 6, 10, 11, 10, 9, 12, 10, 9, 9, 10, 9, 9, 10,
                                      10, 5, 8, 9, 9, 12, 10, 11, 9, 11, 9, 8, 10, 10, 10, 13, 9, 9, 9, 7, 7, 7, 9, 9, 4, 8, 9, 7, 9, 8, 8, 9, 9, 5, 5, 8, 5, 12, 9, 8, 9, 9, 7, 8, 8, 9, 8, 12, 8, 8, 8, 8, 5, 8, 10};
// Every non-ASCII character that the built-in Medium font or the fallback font draws wider than 16 px at 15 pt (or 16 pt / 15 at the Large body size).
// widget_test scans both fonts and fails if this list lacks one; `OPENSHOP_WIDE_GLYPHS=1 build-pc*/widget_test` prints the list anew.
constexpr uint32_t kWideGlyphs[] = {
    0x01C4, 0x01C5, 0x01C6, 0x01C7, 0x01CA, 0x01F1, 0x01F2, 0x01F3, 0x0478, 0x0479, 0x0508, 0x2031, 0x20AF, 0x2166, 0x2167, 0x216B, 0x2177, 0x222D,
    0x2230, 0x26A7, 0x26AF, 0x2A0C};
} // namespace
int replaceCharAdvance15(uint32_t cp) {
	if (cp >= 32 && cp < 127) return kAdv15[cp - 32];
	return std::binary_search(std::begin(kWideGlyphs), std::end(kWideGlyphs), cp) ? 23 : 16;
}
int replaceWidthUpperBound(std::string_view s, int pt) {
	int w = 0, buttons = 0;
	size_t chars = 0;
	for (size_t i = 0; i < s.size(); i = textwrap::charEnd(s, i), chars++) {
		if (const int b = glyphtext::markAt(s, i); b >= 0) {
			const glyphs::Button button = (glyphs::Button)b;
			const std::string name = std::string("[") + glyphs::glyphName(glyphs::ControllerFamily::WiiRemote, button) + "]";
			buttons += std::max(glyphs::extent(glyphs::ControllerFamily::WiiRemote, button, pt).w, replaceWidthUpperBound(name, pt));
			continue;
		}
		size_t at = i;
		w += replaceCharAdvance15(textruns::next(s, at));
	}
	w += (int)(chars / 4) + 3;
	return (w * pt + 14) / 15 + buttons;
}
namespace {
// The lines `message` (paragraphs separated by "\n\n") takes at `pt` in a body `maxW` wide, with no line limit. `added` collects the px that lines
// with a tall button glyph are taller than the others.
size_t linesNeeded(const std::string& message, int pt, int maxW, int* added = nullptr) {
	size_t total = 0, at = 0;
	for (;;) {
		const size_t br = message.find("\n\n", at);
		const std::string part = message.substr(at, br == std::string::npos ? br : br - at);
		if (!part.empty()) {
			textwrap::Wrapper w([pt](std::string_view t) { return replaceWidthUpperBound(t, pt); }, part, maxW, 0, false);
			w.step();
			total += w.lines().size();
			if (added)
				for (const std::string& line : w.lines()) *added += glyphtext::glyphLineGrowth(line, pt, glyphtext::fontLineHeight(pt));
		}
		if (br == std::string::npos) break;
		at = br + 2;
	}
	return total;
}
} // namespace

ConfirmText replaceConfirmText(const std::string& newName, const ReplaceOwner& o, Device device, const std::string& deviceIdText, bool downloaded, size_t index, size_t count) {
	ConfirmText t;
	// The title line is short, so the title may cut a name; the body always names both apps in full.
	const std::string app = shown(newName, false), old = shown(o.name, false);
	const std::string pre = deviceIdText + ":/apps/";
	t.title = trf("replace.title", {titleName(o.name)});
	// Only the folder(s) the two apps share are named; the rest of the old app's folders go too (the second paragraph says so) but are not listed.
	const std::string p1 = trf(o.shared.size() == 1 ? "replace.shares.one" : "replace.shares.other", {app, old, listAll(o.shared, pre)});
	t.message = p1 + "\n\n" + trf(downloaded ? "replace.downloaded" : "replace.after_download", {app, old});
	t.footnote = installsToLine(device);
	if (count > 1) t.footnote = trf("replace.footnote_count", {t.footnote, std::to_string(index + 1), std::to_string(count)});
	t.confirmLabel = tr("replace.confirm");
	return t;
}

namespace {
// Paragraphs beyond the English question's two (a lang file's text may have more): the dialog puts a gap before each, so each counts as a line.
size_t extraParagraphs(const std::string& message) {
	size_t breaks = 0;
	for (size_t at = message.find("\n\n"); at != std::string::npos; at = message.find("\n\n", at + 2)) breaks++;
	return breaks > 1 ? breaks - 1 : 0;
}
bool fitsAt(const ConfirmText& t, int pt, int width, int lines) {
	int added = 0; // what tall button glyphs add, in the message and the footnote alike: compared as height with the lines the body may take
	const size_t message = linesNeeded(t.message, pt, width, &added) + extraParagraphs(t.message);
	return linesNeeded(t.footnote, pt, width, &added) <= 1 && (int)message * glyphtext::fontLineHeight(pt) + added <= lines * glyphtext::fontLineHeight(pt);
}
} // namespace

bool replaceShownLarge(const ConfirmText& t) {
	return textsize::large() && fitsAt(t, textsize::pt(textsize::Role::Body), kReplaceLargeBodyW, kReplaceLargeBodyLines);
}

bool replaceTextFits(const ConfirmText& t) {
	return replaceShownLarge(t) || fitsAt(t, textsize::basePt(textsize::Role::Body), kReplaceBodyW, kReplaceBodyLines);
}

ReplaceStep nextReplaceStep(const std::string& newName, const std::vector<ReplaceOwner>& owners, const std::vector<std::string>& confirmed, Device device, const std::string& deviceIdText) {
	ReplaceStep st;
	st.next = owners.size();
	for (size_t i = 0; i < owners.size() && st.next == owners.size(); i++)
		if (std::none_of(confirmed.begin(), confirmed.end(), [&](const std::string& c) { return foldKey(c) == foldKey(owners[i].slug); })) st.next = i;
	if (st.next == owners.size()) return st; // Proceed
	// A question is never shown trimmed: every popup still to come must fit in full, or nothing is asked.
	for (size_t i = st.next; i < owners.size(); i++)
		// Both wordings: the job later shows the "downloaded" one, which is longer, and must not find it too long after the download.
		if (!replaceTextFits(replaceConfirmText(newName, owners[i], device, deviceIdText, false, i, owners.size())) ||
		    !replaceTextFits(replaceConfirmText(newName, owners[i], device, deviceIdText, true, i, owners.size()))) {
			st.action = ReplaceStep::Action::TooLong;
			return st;
		}
	st.action = ReplaceStep::Action::Ask;
	st.text = replaceConfirmText(newName, owners[st.next], device, deviceIdText, false, st.next, owners.size());
	return st;
}

std::string replaceTooLongText() {
	return std::string(tr("replace.too_long"));
}

std::string replaceFileOnlyText(const std::vector<ReplaceOwner>& claimants, const std::string& deviceIdText) {
	const std::string pre = deviceIdText + ":/apps/";
	std::string s, names;
	for (size_t i = 0; i < claimants.size(); i++) {
		const std::string n = shown(claimants[i].name, false);
		s += (i ? " " : "") + n + " also keeps files in " + listAll(claimants[i].shared, pre) + ".";
		names += (i == 0 ? "" : i + 1 == claimants.size() ? " and " : ", ") + n;
	}
	s += std::string(" Delete ") + (claimants.size() == 1 ? names : "them") + " first, then try again. Nothing was changed.";
	// As the notice dialog shows it at Normal size (17 pt, 6 lines). Large text's wider dialog holds as much, so the text is the same at both.
	if (linesNeeded(s, textsize::basePt(textsize::Role::Control), kReplaceBodyW) <= 6) return s;
	// One message, said without the names when they would not fit.
	return (claimants.size() == 1 ? std::string("Another app also keeps files in a folder this app needs. Delete it")
	                              : std::to_string(claimants.size()) + " apps also keep files in folders this app needs. Delete them") +
	       " first, then try again. Nothing was changed.";
}

std::string replaceSkipText(const std::vector<ReplaceOwner>& owners) {
	std::string names;
	for (size_t i = 0; i < std::min<size_t>(owners.size(), 3); i++) names += (i ? ", " : "") + titleName(owners[i].name);
	if (owners.size() > 3) names += " and " + std::to_string(owners.size() - 3) + " more";
	return "It would replace " + names + ". Open the app and press Update to be asked first.";
}

// ---- Delete (Increment 12) ----
std::string unreadableRecordsText(const std::vector<std::string>& records) {
	std::string s;
	const size_t n = std::min<size_t>(records.size(), 3);
	for (size_t i = 0; i < n; i++) s += (i ? ", " : "") + cutTo(shown(records[i]), 48);
	if (records.size() > n) s += " and " + std::to_string(records.size() - n) + " more";
	return s;
}

std::string damageText(const DeleteDamage& d) {
	std::string s;
	auto add = [&](const std::string& t) { s += (s.empty() ? "" : " ") + t; };
	if (!d.records.empty()) add("Can't read: " + unreadableRecordsText(d.records) + ".");
	if (d.listing) add("The app records folder couldn't be listed.");
	if (d.tooMany) add("There are too many app records to read.");
	if (d.journal) add("An unfinished install's journal couldn't be read.");
	return s;
}

std::string deleteErrorText(DeleteError e, Device device, const DeleteDamage& damage) {
	const std::string card = device == Device::None ? "card" : deviceName(device);
	const std::string named = damage.any() ? " " + damageText(damage) : std::string();
	switch (e) {
	case DeleteError::RecordsUnreadable:
		if (damage.records.size() == 0 && !damage.listing && !damage.tooMany && !damage.journal)
			return "OpenShop can't read all of its app records on your " + card + ", so it can't tell which files other apps share. Nothing was deleted.";
		if (damage.records.empty() && !damage.listing && !damage.tooMany) // only the journal
			return "OpenShop can't tell which files other apps share on your " + card + ", because an unfinished install can't be read. Nothing was deleted." + named;
		return "OpenShop can't read all of its app records on your " + card + ", so it can't tell which files other apps share. Nothing was deleted." + named;
	case DeleteError::NoRecord: return "OpenShop has no record of this app any more. Nothing was deleted." + named;
	case DeleteError::FolderOwned: return "Another app you installed uses this folder too. Nothing was deleted." + named;
	case DeleteError::RecordChanged: return "This app changed while you were deciding. Nothing was deleted; please try again.";
	case DeleteError::Incomplete: return "Some files or folders couldn't be deleted. Try again.";
	case DeleteError::Unavailable: return "Deleting isn't available right now.";
	case DeleteError::Busy: return "Another question is waiting for your answer.";
	case DeleteError::AlreadyDeleting: return "This app is already being deleted.";
	case DeleteError::NotReady: return "OpenShop is still checking this app's files. Try again in a moment.";
	case DeleteError::NotInstalled: return "This app isn't on your " + card + " any more.";
	case DeleteError::Stopped: return "Deleting was stopped before it finished. Delete the app again to finish.";
	case DeleteError::JournalPending: return kJournalRestartText;
	case DeleteError::JournalNamesApp:
		return "An unfinished install on your " + card + " may be about this app, and OpenShop can't read it. Nothing was deleted. "
		       "Remove apps/OpenShop/installed/.journal, or use the other device.";
	}
	return "Something went wrong.";
}

std::string deleteErrorSummary(DeleteError e) {
	switch (e) {
	case DeleteError::RecordsUnreadable: return "records can't be read";
	case DeleteError::NoRecord: return "no record of this app";
	case DeleteError::FolderOwned: return "another app uses this folder";
	case DeleteError::RecordChanged: return "the app changed";
	case DeleteError::Incomplete: return "some files couldn't be deleted";
	case DeleteError::Unavailable: return "deleting isn't available";
	case DeleteError::Busy: return "another question is open";
	case DeleteError::AlreadyDeleting: return "already being deleted";
	case DeleteError::NotReady: return "still checking its files";
	case DeleteError::NotInstalled: return "not on the card any more";
	case DeleteError::Stopped: return "deleting was stopped";
	case DeleteError::JournalPending: return "an unfinished install is in the way";
	case DeleteError::JournalNamesApp: return "an unfinished install is in the way";
	}
	return kSummaryGeneric;
}

std::string deleteErrorText(DeleteError e, Device device, const std::vector<std::string>& records) {
	DeleteDamage d;
	d.records = records;
	return deleteErrorText(e, device, d);
}

std::string deleteFolderLine(const std::vector<std::string>& dirs, const std::string& deviceIdText) {
	if (dirs.empty()) return deviceIdText + ":/apps";
	std::string s = deviceIdText + ":/apps/" + cutTo(shown(dirs[0]), 28);
	if (dirs.size() > 1) s += " and " + std::to_string(dirs.size() - 1) + " more folder" + (dirs.size() > 2 ? "s" : "");
	return s;
}

DeleteConfirmText deleteConfirmText(const DeleteDialogInput& in) {
	DeleteConfirmText t;
	const std::string app = titleName(in.appName);
	const std::string where = deleteFolderLine(in.dirs, in.deviceIdText);
	t.title = "Delete " + app + "?";
	t.confirmLabel = "Delete";
	if (in.damaged()) {
		// Something the ownership of files depends on could not be read (user decisions 2026-12-02): who owns what is unknown, so only the app's own
		// folder can go, as a whole, and nothing else.
		DeleteDamage dm;
		dm.records = in.unreadableRecords;
		dm.listing = in.listingFailed;
		dm.tooMany = in.tooManyRecords;
		dm.journal = in.journalUnreadable;
		const bool onlyRecords = dm.records.size() && !dm.listing && !dm.tooMany && !dm.journal;
		t.lead = onlyRecords ? "Some of OpenShop's app records couldn't be read." : std::string("OpenShop couldn't check everything on your ") + deviceName(in.device) + ".";
		t.message = "OpenShop can't tell which files are the app's. The whole " + where +
		            " folder will be deleted, including any saves or settings in it, or files another app keeps there.\n\n" + damageText(dm);
		if (in.leavesElsewhere) t.message += "\n\nFiles " + app + " put in other folders stay on your " + deviceName(in.device) + ".";
		return t;
	}
	if (!in.hasManifest) {
		// A hand install or a "Not in catalog" folder (user decision 2026-11-26): the whole folder goes, and OpenShop says it cannot tell what is the app's.
		if (in.leftover) {
			t.lead = app + " isn't installed any more; only your own files are left.";
			t.message = "The whole " + where + " folder will be deleted, including any saves or settings in it.";
			return t;
		}
		t.lead = app + " wasn't installed with OpenShop.";
		t.message = "OpenShop didn't install this app, so it can't tell which files are the app's. The whole " + where +
		            " folder will be deleted, including any saves or settings in it.";
		if (in.notInCatalogFolder) {
			t.title = "Delete folder?";
			t.confirmLabel = "Delete folder";
			if (!in.versionText.empty()) t.message += "\n\nVersion found: " + shown(in.versionText);
		}
		return t;
	}
	t.message = "This deletes " + app + " from " + where + (in.sizeText.empty() ? std::string() : " (" + in.sizeText + ")") + "." +
	            (in.inCatalog ? " You can download it again later." : "");
	if (in.outsideFiles > 0)
		t.message += "\n\nIt also removes " + std::to_string(in.outsideFiles) + (in.outsideFiles == 1 ? " file" : " files") + " OpenShop installed in other folders.";
	if (in.everythingDirs.empty()) t.message += "\n\nFiles the app saved in its folder are kept.";
	return t;
}

DeleteScopeText deleteScopeText(const DeleteDialogInput& in) {
	DeleteScopeText t;
	const std::string app = titleName(in.appName);
	const std::string where = deleteFolderLine(in.everythingDirs, in.deviceIdText);
	t.title = "How much should be deleted?";
	t.message = app + " may have saved files in " + where + ", such as saves or settings. \"Only what OpenShop installed\" keeps them. "
	            "\"Everything in the app's folder\" deletes them too, and they can't be recovered.";
	t.onlyLabel = "Only what OpenShop installed";
	t.everythingLabel = "Everything in the app's folder";
	t.cancelLabel = "Cancel";
	return t;
}

std::string downloadErrorText(HttpError e, int status) {
	switch (e) {
	case HttpError::None: return "";
	case HttpError::NoNetwork: return "The Wii isn't connected to the internet. Check your network settings.";
	case HttpError::Dns: return "Couldn't find the server. Check your internet connection and DNS settings.";
	case HttpError::Connect: return "Couldn't connect to the server.";
	case HttpError::Timeout: return "The server took too long to respond.";
	case HttpError::HttpStatus:
		return status > 0 ? "The server couldn't provide this app (HTTP " + std::to_string(status) + ")." : "The server couldn't provide this app.";
	case HttpError::Redirects: // a 3xx: the shop's archive URLs never redirect, so this is an answer we do not follow
	case HttpError::TlsRequired:
	case HttpError::Parse: return "The shop's server sent an unexpected answer.";
	case HttpError::TooLarge: return "The download was not the size the shop said it would be.";
	case HttpError::Io: return "The download was interrupted or couldn't be saved.";
	case HttpError::Cancelled: return "Cancelled.";
	}
	return "Something went wrong.";
}

std::string downloadErrorSummary(HttpError e) {
	switch (e) {
	case HttpError::None: return "";
	case HttpError::NoNetwork: return "no internet connection";
	case HttpError::Dns: return "server not found";
	case HttpError::Connect: return "couldn't connect to the server";
	case HttpError::Timeout: return "the server took too long";
	case HttpError::HttpStatus: return "the server couldn't provide it";
	case HttpError::Redirects:
	case HttpError::TlsRequired:
	case HttpError::Parse: return "unexpected answer from the server";
	case HttpError::TooLarge: return "the download isn't the expected size";
	case HttpError::Io: return "download interrupted";
	case HttpError::Cancelled: return "cancelled";
	}
	return kSummaryGeneric;
}

bool isRetryable(HttpError e, int status) {
	switch (e) {
	case HttpError::NoNetwork:
	case HttpError::Dns:
	case HttpError::Connect:
	case HttpError::Timeout: return true;
	case HttpError::HttpStatus: return status >= 500 && status <= 599;
	default: return false;
	}
}

} // namespace install
