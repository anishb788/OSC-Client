// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/CreditsContent.h"

#include "core/Version.h"

namespace creditscontent {

creditslayout::Header header() {
	return {kAppName, std::string(OPENSHOP_VERSION) + " \xC2\xB7 an Open Shop Channel client"};
}

const std::vector<creditslayout::Block>& blocks() {
	// BUILT WITH names what the Wii build links directly (devkitPro with libogc, the SDL2 family, jansson) and what M3 added (libzip, bzip2 and the MD5
	// code). The other libraries the build pulls in (FreeType, HarfBuzz, libpng, ...) are in Licenses > Libraries, the whole THIRD_PARTY_NOTICES.txt.
	static const std::vector<creditslayout::Block> b = {
		{"APP CATALOG", "The Open Shop Channel and the OSC Team, via Repository Manager"},
		{"APPS", "Every app, icon and description belongs to its authors"},
		{"FONT", "M PLUS Rounded 1c, M+ FONTS Project (SIL Open Font License 1.1). Also in fonts/fallback.ttf, for Japanese and other text."},
		{"BUILT WITH", "devkitPro, libogc, SDL2, SDL2_ttf, SDL2_mixer, SDL2_image, jansson, libzip (BSD-3-Clause), bzip2, the MD5 code and the libraries listed under Licenses"},
	};
	return b;
}

const char* fineLine() { return "OpenShop is a fan project and is not affiliated with or endorsed by Nintendo."; }

} // namespace creditscontent
