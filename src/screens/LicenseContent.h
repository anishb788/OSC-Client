// SPDX-License-Identifier: GPL-3.0-or-later
// The entries of the Licenses screen (M4 Increment 4d): which licence texts OpenShop shows. The texts are the repository's own files, embedded in the
// binary by src/assets.S (LICENSE, assets/fonts/OFL.txt, THIRD_PARTY_NOTICES.txt), so the viewer works the same on the Wii and on the PC and does not
// depend on how the release package lays its files out. One list, so a later entry (Increment 15's fallback font, if its licence is a different text)
// is one more line in LicenseContent.cpp.
#pragma once
#include <string_view>

namespace licensecontent {

struct Entry {
	const char* id;        // stable, for focus ids and tests
	const char* pill;      // the label on the entry's pill (short: a pill never trims it)
	const char* subtitle;  // shown in the top bar while the entry is open
	std::string_view text; // the whole licence text, verbatim (embedded; never copied)
};

int count();
const Entry& entry(int i);   // 0 <= i < count()

} // namespace licensecontent
