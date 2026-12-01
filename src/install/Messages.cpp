// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/Messages.h"

#include <algorithm>
#include <vector>

namespace install {

const char* deviceName(Device d) { return deviceLabel(d); }

std::string megabytes(uint64_t bytes) {
	constexpr uint64_t kMb = 1024 * 1024;
	uint64_t mb = bytes / kMb + (bytes % kMb ? 1 : 0);
	if (mb < 1) mb = 1;
	return std::to_string(mb) + " MB";
}

std::string freeMegabytes(uint64_t bytes) {
	constexpr uint64_t kMb = 1024 * 1024;
	if (bytes < kMb) return "less than 1 MB";
	return std::to_string(bytes / kMb) + " MB";
}

namespace {
// An untrusted (already validated) archive name, made safe to show: C0, DEL and C1 (U+0080..U+009F, "C2 80".."C2 9F") controls
// become '?', and the result is cut to 60 bytes with "..." without ever ending inside a UTF-8 sequence.
std::string shown(const std::string& n) {
	std::string s;
	for (size_t i = 0; i < n.size(); i++) {
		const unsigned char c = static_cast<unsigned char>(n[i]);
		if (c < 0x20 || c == 0x7f) s += '?';
		else if (c == 0xC2 && i + 1 < n.size() && static_cast<unsigned char>(n[i + 1]) >= 0x80 && static_cast<unsigned char>(n[i + 1]) <= 0x9F) {
			s += '?';
			i++;
		} else s += static_cast<char>(c);
	}
	if (s.size() > 60) {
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
	case InstallError::FolderOwned: return "This app would replace a folder that belongs to another app you installed.";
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

std::string shownName(const std::string& n) { return shown(n); }

std::string installsToLine(Device device) {
	return std::string("Installs to: ") + (device == Device::None ? "SD card or USB drive" : deviceName(device));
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

ConfirmText flagConfirmText(uint32_t flags, const std::string& name, Device device, bool update) {
	ConfirmText t;
	t.title = std::string(update ? "Update " : "Install ") + titleName(name) + "?";
	if (flags & kFlagNand)
		t.warning = "This app can change your console's system memory. Using it incorrectly can make your Wii stop working.";
	if (flags & kFlagDeprecated) t.message = "This app is marked as deprecated. It may be out of date or no longer work.";
	t.footnote = installsToLine(device);
	t.confirmLabel = update ? "Update" : "Install";
	return t;
}

ConfirmText folderConfirmText(const ConfirmRequest& req, const std::string& name, Device device, const std::string& deviceIdText) {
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
