// SPDX-License-Identifier: GPL-3.0-or-later
// Detail's fixed column and chips (M4 Increment 9): the caption under the capsule, the Delete block below it, the warning chips and the size of
// the Update label. Pure: the caller supplies the text measures, so the host tests run it with the real Text for every message.
//
// Large text never shows less than Normal: whatever would be cut, or would reach too far down, is drawn at Normal size instead.
#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "install/ProgressText.h"

namespace detaillayout {

// Medium text at `pt`. wrap is Text::wrap: at most maxLines lines (0 = all), the last one ellipsised when text is left over.
struct Measure {
	std::function<int(int pt, std::string_view)> width;
	std::function<float(int pt)> lineH; // the caption's line pitch
	std::function<std::vector<std::string>(int pt, std::string_view, int w, int maxLines, bool measureWhole)> wrap;
};

struct BlockInput {
	std::vector<install::CaptionLine> caption;
	bool hasDelete = false;    // the app is installed: Delete and the folder line go under the caption
	std::string deleteFailure; // under the folder line ("" = none)
	int colW = 0;
	float capTop = 0;  // the caption's first line
	float bottom = 0;  // where the screen's content ends: Large text must end here or above
	float barTop = 0;  // where the bottom bar begins: nothing may go past it at either size
	int normalPt{}, pt{};       // the caption's size at Normal, and the size in use (larger with Large text)
};

struct Block {
	int pt{};          // the size everything in the block is drawn at (the Delete pill keeps its own)
	float lineH = 0;
	std::vector<std::pair<std::string, bool>> lines; // the caption: text, warning colour
	bool cut = false;                                // a required line or the delete failure lost text
	int optionalLost = 0;                            // optional lines that did not fit
	float deleteY = 0, deleteH = 0, whereY = 0, failureY = 0, end = 0;
	std::vector<std::string> failure;
};

Block layoutBlock(const BlockInput& in, const Measure& m);

// The height the description has to scroll through: the panel's own height while the lines fit (10 px above them and below), else every line plus
// that padding. A panel too short for one line shows it and does not scroll a single line.
inline float descriptionHeight(int lines, float lineH, float panelH) {
	const int visible = std::max(1, (int)((panelH - 20) / lineH));
	return lines > visible ? (float)lines * lineH + 20 : panelH;
}

// The flag chips flow left to right and wrap inside the right column, under the facts and above the description, which keeps at least
// kMinDescription. `large` and `normal` are each chip's width at the two sizes (the same without Large text). With Large text the facts above
// end lower, so chips that fall back to Normal size may leave the description only kMinDescriptionFallback (one line).
inline constexpr float kMinDescription = 56, kMinDescriptionFallback = 52, kChipGap = 6, kChipPitch = 26, kChipPitchLarge = 30;
struct Chips {
	bool normalSize = false;                  // draw them at Normal size (a row would not fit at Large)
	std::vector<std::pair<float, float>> at;  // one per chip that is shown, in order
	float end = 0;                            // where the description starts
};
Chips layoutChips(const std::vector<float>& large, const std::vector<float>& normal, float x, float w, float top, float bottom, bool isLarge);

// The Update pill's label size: `usual`, else one step `smaller`, else `toCaption` (the full label then leads the caption). With Large text a
// size whose label only fits at its Normal size is kept: the pill draws it at Normal size.
int updateLabelPt(const std::function<bool(int pt)>& fits, int usual, int smaller, bool isLarge, bool& toCaption);

// The full Update label leads the caption when the pill cuts it (updateLabelPt's toCaption), except under a failed delete: the reason needs
// that room to stay above the bar, and the Version field shows the number anyway.
void addLabelLine(std::vector<install::CaptionLine>& caption, const std::string& label, bool deleteFailed);

} // namespace detaillayout
