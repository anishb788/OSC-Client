// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::versionLabel: THE rule for showing a catalog or installed version (M3 Increment 11): trim blanks, and add a "v" only when the
// version starts with a digit ("1.2.3" -> "v1.2.3"; "v2.0", "r1283", "Beta 3", "Alpha 0.3.0" stay as they are; "" stays ""). Header-only
// and dependency-free so the Detail label (ProgressText) and the "updated" toast (Toasts) share one rule with no extra link deps.
#include <string>

namespace install {

inline std::string versionLabel(const std::string& version) {
	size_t b = 0, e = version.size();
	while (b < e && (version[b] == ' ' || version[b] == '\t')) b++;
	while (e > b && (version[e - 1] == ' ' || version[e - 1] == '\t')) e--;
	if (b == e) return {};
	const std::string t = version.substr(b, e - b);
	return t[0] >= '0' && t[0] <= '9' ? "v" + t : t;
}

} // namespace install
