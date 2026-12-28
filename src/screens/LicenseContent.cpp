// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/LicenseContent.h"

#include <cstddef>

#include "core/I18n.h"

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
constexpr int kCount = 3;
const Entry* entries() {
	static Entry e[kCount];
	static unsigned made = 0; // the texts it was built from (i18n::generation starts at 1)
	if (made != i18n::generation()) {
		made = i18n::generation();
		e[0] = {"gpl", trc("licenses.gpl.pill"), trc("licenses.gpl.subtitle"), span(asset_license_gpl, asset_license_gpl_end)};
		e[1] = {"ofl", trc("licenses.ofl.pill"), trc("licenses.ofl.subtitle"), span(asset_license_ofl, asset_license_ofl_end)};
		e[2] = {"notices", trc("licenses.notices.pill"), trc("licenses.notices.subtitle"), span(asset_license_notices, asset_license_notices_end)};
	}
	return e;
}
} // namespace

int count() { return kCount; }
const Entry& entry(int i) { return entries()[i]; }

} // namespace licensecontent
