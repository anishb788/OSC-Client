// SPDX-License-Identifier: GPL-3.0-or-later
// The size and wrapped lines of a dialog (App::drawDialog draws them). Its own file so the host tests can run the Large text fallback (M4
// Increment 9) through the real Text.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "gfx/Text.h"

namespace dialoglayout {

struct Content {
	bool progress = false;    // a progress dialog (no lead, warning or footnote; a bar, and a Cancel pill when cancellable)
	bool cancellable = false;
	std::string_view message, lead, warning, footnote;
	int bodyPt{}, maxBodyLines = 6;
	bool noTrim = false;      // never shortened to fit maxBodyLines
	bool normalSize = false;  // Large text: draw at Normal size (asked for up front)
	bool stacked = false;     // the buttons one under another
	int buttons = 1;
};

struct Laid {
	bool large = false;  // the Large panel and boxes
	bool normal = false; // Large text is on, but this dialog is drawn at Normal size
	bool tight = false;  // Large: 16 px less padding
	bool trimmed = false;
	float pw = 0, ph = 0, lh = 0, lhFoot = 0, gapWarn = 0, gapFoot = 0, gapLead = 0, buttonsH = 0, titleH = 0;
	int bodyPt{};
	std::vector<std::vector<std::string>> paras;
	std::vector<std::string> warnLines, footLines, leadLines;
};

// For a canvas `canvasW` wide. With Large text: a wider panel, and when the text would then be trimmed or not fit the screen, the whole
// dialog at Normal size, so Large never cuts what Normal shows.
Laid layout(Text& text, const Content& c, float canvasW);

} // namespace dialoglayout
