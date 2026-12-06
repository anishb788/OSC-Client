// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Which console OpenShop runs on, and whether an app's catalog entry says it is made for it (M3 Increment 15). Pure: no SDL, no libogc,
// host-tested in install_test. platform::console() (platform/Platform.h) tells the app which console it is.
//
// Matching rules against the catalog's `supported_platforms` (AppEntry::platforms; the live catalog uses exactly "wii", "vwii" and "wii_mini"):
//   * every entry is trimmed, lower-cased, and '-' / ' ' become '_', so "Wii-Mini" reads as "wii_mini";
//   * the list is "known" if at least one entry is one of those three ids. A list with none of them (empty, or only values this build does
//     not know such as "gamecube") is Unknown, and Unknown NEVER warns (conservative: a catalog that grows a new value must not make every app
//     look unsupported);
//   * a known list that names the console is Yes; a known list that does not is No (the warning).
// The ids are independent: an app made for "wii" only is No on a vWii and on a Wii mini, and an app that lists only "vwii" is No on a Wii.
#include <cctype>
#include <string>
#include <vector>

enum class Console { Wii, VWii, WiiMini };

inline const char* consoleId(Console c) { return c == Console::VWii ? "vwii" : c == Console::WiiMini ? "wii_mini" : "wii"; }
// How the console is written in the app's own texts.
inline const char* consoleName(Console c) { return c == Console::VWii ? "Wii U (vWii)" : c == Console::WiiMini ? "Wii mini" : "Wii"; }

namespace consolerules {

inline std::string normalise(const std::string& s) {
	size_t b = 0, e = s.size();
	while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) b++;
	while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) e--;
	std::string o;
	for (size_t i = b; i < e; i++) {
		const unsigned char ch = static_cast<unsigned char>(s[i]);
		o += (ch == '-' || ch == ' ') ? '_' : static_cast<char>(std::tolower(ch));
	}
	return o;
}

// "wii", "vwii", "wii_mini" (also "wiimini", "mini" for the dev switches), any case. False for anything else.
inline bool parse(const std::string& text, Console& out) {
	const std::string n = normalise(text);
	if (n == "wii") out = Console::Wii;
	else if (n == "vwii") out = Console::VWii;
	else if (n == "wii_mini" || n == "wiimini" || n == "mini") out = Console::WiiMini;
	else return false;
	return true;
}

// Whether the console= dev override is honoured: always on a non-Wii build (the PC has no real detection, so headless tests and screenshots
// need it) and on a Wii build only when it is a DEBUGTOOLS build. A release Wii build never lets a devstart file change what it believes
// it runs on. (user decision 2026-12-05)
inline bool honourOverride(bool wiiBuild, bool debugTools) { return !wiiBuild || debugTools; }

enum class Support { Yes, No, Unknown };

inline Support supportOf(const std::vector<std::string>& platforms, Console c) {
	bool known = false;
	for (const std::string& p : platforms) {
		Console pc;
		const std::string n = normalise(p);
		if (n == "mini" || n == "wiimini") continue; // not catalog spellings: only the exact ids count as "known"
		if (!parse(n, pc)) continue;
		known = true;
		if (pc == c) return Support::Yes;
	}
	return known ? Support::No : Support::Unknown;
}

// True when the app should carry the "Not made for this console" warning.
inline bool unsupported(const std::vector<std::string>& platforms, Console c) { return supportOf(platforms, c) == Support::No; }

} // namespace consolerules
