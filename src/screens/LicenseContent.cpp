// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/LicenseContent.h"

#include <cstddef>

// Embedded by src/assets.S.
extern "C" {
extern const char asset_license_gpl[], asset_license_gpl_end[];
extern const char asset_license_ofl[], asset_license_ofl_end[];
extern const char asset_license_notices[], asset_license_notices_end[];
}

namespace licensecontent {

namespace {
std::string_view span(const char* begin, const char* end) { return std::string_view(begin, (size_t)(end - begin)); }

// Order is the order of the pills: OpenShop's own licence first. THIRD_PARTY_NOTICES.txt holds the texts of libzip (BSD-3-Clause), bzip2, the MD5
// code and every other library the Wii build links, plus the FreeType acknowledgement.
const Entry kEntries[] = {
	{"gpl", "OpenShop", "OpenShop: GNU GPL 3.0 or later", span(asset_license_gpl, asset_license_gpl_end)},
	{"ofl", "Fonts", "Fonts: SIL Open Font License 1.1", span(asset_license_ofl, asset_license_ofl_end)},
	{"notices", "Libraries", "Libraries: third-party notices", span(asset_license_notices, asset_license_notices_end)},
};
} // namespace

int count() { return (int)(sizeof kEntries / sizeof kEntries[0]); }
const Entry& entry(int i) { return kEntries[i]; }

} // namespace licensecontent
