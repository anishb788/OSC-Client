// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/Messages.h"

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

std::string flagRefusalText(const AppEntry& app) {
	if (app.hasFlag("WRITES_TO_NAND"))
		return "This app can change your console's system memory, so it can't be installed from OpenShop yet.";
	if (app.hasFlag("DEPRECATED")) return "This app is marked as deprecated, so it can't be installed from OpenShop yet.";
	return {};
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
