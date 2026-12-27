// SPDX-License-Identifier: GPL-3.0-or-later
// The Help screen's text layout (M4 Increment 4c). Pure: the caller supplies the width measure, so tests use a fake monospace font. A topic's blocks
// (screens/HelpContent.h) become a flat list of text runs, key-cap and rule rectangles at fixed offsets from the top of the content, so the screen
// scrolls by shifting them and draws only what is in view. Long text is wrapped, never trimmed.
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/Types.h"
#include "core/HelpTypes.h"
#include "gfx/TextSize.h"

namespace helplayout {

enum class Style { Heading, Para, Note, TableHead, Cap, Cell, Muted };
struct StyleSpec { bool bold; int pt; };
StyleSpec spec(Style s);
float lineHeight(Style s);              // the line pitch the layout uses for this style

using MeasureFn = std::function<int(Style, std::string_view)>;

struct Run { float x, y; Style style; std::string text; };   // (x, y) is the top-left of the line
struct Doc {
	std::vector<Run> runs;
	std::vector<Rect> caps;     // rounded key-cap backgrounds (the Cap runs sit inside them)
	std::vector<Rect> rules;    // 1 px lines under the table's header and rows
	float height = 0;           // from the top of the first line to the bottom of the last, plus a small tail
};

// kScrollGap (clear space before the scroll bar) is in ui/ScrollPane.h.
// The key caps are 20 px (24 with Large text); the line pitches follow spec().pt.
inline constexpr float kCapH = 20, kCapPadX = 7, kCapGap = 6, kColGap = 10, kHeadingGapAbove = 14, kParaGap = 6;

inline float capH() { return textsize::box(kCapH, 24); }

// B inside the scrolling card goes back to the topics only when the D-pad is in use. A pointer resting on the card focuses it, and there B must leave.
inline bool backReturnsToTopics(bool focusInCard, bool pointerMode) { return focusInCard && !pointerMode; }

// Lays out `blocks` for a column `width` wide. The Table block uses `rows` and helpcontent::kControlHeaders.
Doc build(const std::vector<helpcontent::Block>& blocks, const std::vector<helpcontent::ControlRow>& rows, float width, const MeasureFn& measure);

} // namespace helplayout
