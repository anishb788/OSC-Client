// SPDX-License-Identifier: GPL-3.0-or-later
// The Credits screen's layout (M4 Increment 4d). Pure: the caller supplies the width measure, so tests use a fake monospace font. A header (the name and a
// muted version line on the same baseline), a thin rule, labeled blocks in two columns, a rule, and one full-width fine-print line become a flat list of
// text runs and rules at fixed offsets from the top of the content. The screen scrolls by shifting them. Text wraps inside its column and is never trimmed.
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/Types.h"

namespace creditslayout {

enum class Style { Title, Version, Label, Body, Fine };
struct StyleSpec { bool bold; int pt; };
StyleSpec spec(Style s);
float lineHeight(Style s);

using MeasureFn = std::function<int(Style, std::string_view)>;

struct Header { std::string title, sub; };
struct Block { std::string label, text; };   // label in capitals, as drawn

struct Run { float x, y; Style style; std::string text; };   // (x, y) is the top-left of the line
struct Doc {
	std::vector<Run> runs;
	std::vector<Rect> rules;   // 1 px lines
	float height = 0;          // from the top of the header to the bottom of the last line
};

// kScrollGap (clear space before the scroll bar) is in ui/ScrollPane.h.
inline constexpr float kColGap = 28, kRowGap = 12, kSectionGap = 12, kLabelGap = 4, kTitleGap = 12;

// Lays the content out in a column `width` wide. Blocks fill two columns, left then right, row by row; a column is (width - kColGap) / 2 wide.
Doc build(const Header& header, const std::vector<Block>& blocks, std::string_view fine, float width, const MeasureFn& measure);

} // namespace creditslayout
