// SPDX-License-Identifier: GPL-3.0-or-later
// Line layout of a long, plain licence text for the Licenses screen (M4 Increment 4d). Pure: the caller supplies the width measure, so tests use a fake
// monospace font. The text is the words of the file, verbatim; only the line breaks follow the card's width. The file is read one paragraph at a time,
// so the layout can run a few milliseconds per frame (step with a `yield`) and a 51 KB file never stalls a frame on the Wii, the way Detail's long
// descriptions are wrapped. Nothing here keeps a copy of the whole text: the source is a view of the embedded file, and only the wrapped lines of the
// paragraphs done so far are stored.
//
// Reflow: the licence files are hard-wrapped at about 78 columns, which would leave a ragged second line after every line on a narrow card. Lines
// of one paragraph are joined again when the line is nearly full (at least kJoinMinCols columns), the next line is not blank, has the same indent (the second line may differ by up to kMaxIndentChange: an indented first line, a hanging indent), and
// the next line does not start a list item ("* ", "- ", "o ", "1. ", "a) ") or a copyright line ("Copyright", "(c)", "©"), neither line is a table row (one run of three or more spaces inside, no other run of two) or a rule (a run of "=" or "-"). Everything else keeps its own line.
#pragma once
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include "gfx/TextSize.h"

namespace licenselayout {

using MeasureFn = std::function<int(std::string_view)>;

inline int pointSize() { return textsize::pt(textsize::Role::Hint); } // the screen draws the text at this size (the measure must use the same)
inline float lineH() { return std::round((float)pointSize() * 1.4f); } // the line pitch (20 at Normal)
inline constexpr int kJoinMinCols = 60;
inline constexpr int kMaxIndentCols = 8;       // deeper indents (centred titles) are drawn at this many spaces' width
inline constexpr int kMaxIndentChange = 4;     // how much the second line of a paragraph may differ in indent from its first
inline constexpr int kMaxRewraps = 8;          // tries to bring a paragraph inside the column when a measured line is wider than the sum of its words said
inline constexpr int kMaxBlankRun = 2;         // more blank lines in a row in the file show as this many

// B inside the scrolling card goes back to the list of entries only when the D-pad is in use. A pointer resting on the card focuses it, and there B must
// leave the screen (the same rule as the Help screen's).
inline bool backReturnsToList(bool focusInCard, bool pointerMode) { return focusInCard && !pointerMode; }

// One paragraph of the source: its text with leading and trailing spaces removed, tabs as four spaces, and the leading indent in columns. A blank
// paragraph (text empty) is one blank line of the file.
struct Paragraph { int indent = 0; std::string text; };
// Reads the paragraph that starts at byte `pos` of `src` and moves `pos` past it (and past its line break). False when `pos` is at the end.
bool nextParagraph(std::string_view src, size_t& pos, Paragraph& out);

// indent in layout units; a blank line has empty text; a rule line (a run of "=" or "-" in the file, a separator) has empty text too and is drawn as a thin
// line across the column.
struct Line { float indent = 0; std::string text; bool rule = false; };

class Flow {
public:
	// `width` is the width of the text column; `measure` gives the width of a string at pointSize(). `source` is only viewed, never copied: it must outlive the Flow
	// (the screen passes the embedded file).
	Flow(std::string_view source, float width, MeasureFn measure);

	// Lays out paragraphs until the text is finished or `yield` (checked after each paragraph) returns true. Returns done().
	bool step(const std::function<bool()>& yield = nullptr);
	bool done() const { return done_; }
	const std::vector<Line>& lines() const { return lines_; }
	float height() const { return (float)lines_.size() * lineH(); }
	// How much of the source has been laid out, 0..1 (by bytes), and the height the whole text is expected to have (the lines so far scaled by
	// the progress). The screen sizes its scroll thumb with it while the layout is still running.
	float progress() const;
	float estimatedHeight() const;

private:
	std::string_view src_;
	float width_;
	MeasureFn measure_;
	float spaceW_ = 0;
	size_t pos_ = 0;
	bool done_ = false;
	int blankRun_ = 0;
	std::vector<Line> lines_;
	void addWrapped(const std::string& text, float indent);
};

} // namespace licenselayout
