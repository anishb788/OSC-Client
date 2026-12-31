// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/CreditsContent.h"

#include "core/I18n.h"
#include "core/Version.h"

namespace creditscontent {

creditslayout::Header header() {
	return {kAppName, trf("credits.header_sub", {OPENSHOP_VERSION})};
}

const std::vector<creditslayout::Block>& blocks() {
	// BUILT WITH names what the Wii build links directly (devkitPro with libogc, the SDL2 family, jansson) and what M3 added (libzip, bzip2 and the MD5
	// code). The other libraries the build pulls in (FreeType, HarfBuzz, libpng, ...) are in Licenses > Libraries, the whole THIRD_PARTY_NOTICES.txt.
	static std::vector<creditslayout::Block> b;
	static unsigned made = 0; // the texts it was built from (i18n::generation starts at 1)
	if (made != i18n::generation()) {
		made = i18n::generation();
		const auto text = [](const char* key) { return std::string(tr(key)); };
		b = {
			{text("credits.catalog.label"), text("credits.catalog.text")},
			{text("credits.apps.label"), text("credits.apps.text")},
			{text("credits.font.label"), text("credits.font.text")},
			{text("credits.built.label"), text("credits.built.text")},
			{text("credits.cursors.label"), text("credits.cursors.text")},
		};
	}
	return b;
}

const char* fineLine() { return trc("credits.fine"); }

} // namespace creditscontent
