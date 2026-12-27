// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DetailLayout.h"

#include <algorithm>

#include "gfx/TextSize.h"

namespace detaillayout {
namespace {

// One caption line broken into screen lines: at its "\n"s, then (when a part is too wide for the column) at its " · " ("11.0 MB
// download" over "34.0 MB on SD card"), then by word wrap, in at most `maxLines` lines.
std::vector<std::string> breakCaption(const Measure& m, int pt, bool whole, const std::string& text, int w, int maxLines) {
	std::vector<std::string> parts, out;
	for (size_t at = 0, nl = 0; at <= text.size(); at = nl + 1) {
		nl = text.find('\n', at);
		if (nl == std::string::npos) nl = text.size();
		const std::string seg = text.substr(at, nl - at);
		if (m.width(pt, seg) > w) {
			for (size_t b = 0, e = 0; b <= seg.size(); b = e + 4) {
				e = seg.find(" · ", b);
				if (e == std::string::npos) e = seg.size();
				parts.push_back(seg.substr(b, e - b));
				if (e == seg.size()) break;
			}
		} else {
			parts.push_back(seg);
		}
		if (nl == text.size()) break;
	}
	for (const std::string& part : parts)
		for (std::string& ln : m.wrap(pt, part, w, std::max(1, maxLines - (int)out.size()), whole))
			if ((int)out.size() < maxLines) out.push_back(std::move(ln));
	return out;
}

constexpr int kAllLines = 99;

// The Delete block's spacing: above the pill, the pill's height, between the pill and the folder line.
struct Spacing { float above, pill, below; };
constexpr Spacing kUsual{10, 44, 5}, kTight{7, 44, 3};

// The block at one size.
Block attempt(const BlockInput& in, const Measure& m, int pt, bool whole, const Spacing& s) {
	Block b;
	b.pt = pt;
	b.lineH = m.lineH(pt);
	// Required lines first (each keeps room for the required lines after it), then the optional ones that still fit whole.
	std::vector<std::vector<std::string>> broken(in.caption.size());
	int budget = install::kCaptionMaxLines, required = 0;
	for (const install::CaptionLine& l : in.caption) required += l.optional ? 0 : 1;
	for (size_t i = 0; i < in.caption.size(); i++) {
		if (in.caption[i].optional) continue;
		required--;
		const int room = std::max(1, budget - required);
		broken[i] = breakCaption(m, pt, whole, in.caption[i].text, in.colW, room);
		if ((int)breakCaption(m, pt, whole, in.caption[i].text, in.colW, kAllLines).size() > room) b.cut = true;
		budget -= (int)broken[i].size();
	}
	for (size_t i = 0; i < in.caption.size(); i++) {
		if (!in.caption[i].optional) continue;
		std::vector<std::string> lines = breakCaption(m, pt, whole, in.caption[i].text, in.colW, install::kCaptionMaxLines);
		if ((int)lines.size() <= budget) {
			budget -= (int)lines.size();
			broken[i] = std::move(lines);
		} else {
			b.optionalLost++;
		}
	}
	for (size_t i = 0; i < in.caption.size(); i++)
		for (std::string& ln : broken[i]) b.lines.push_back({std::move(ln), in.caption[i].warn});

	b.end = in.capTop + b.lineH * (float)b.lines.size();
	if (!in.hasDelete) return b;
	b.deleteY = b.end + s.above;
	b.deleteH = s.pill;
	b.whereY = b.deleteY + b.deleteH + s.below;
	b.failureY = b.whereY + b.lineH;
	if (!in.deleteFailure.empty()) {
		b.failure = m.wrap(pt, in.deleteFailure, in.colW, 2, whole);
		if (m.wrap(pt, in.deleteFailure, in.colW, 0, whole).size() > 2) b.cut = true;
	}
	b.end = b.failureY + b.lineH * (float)b.failure.size();
	return b;
}

} // namespace

Block layoutBlock(const BlockInput& in, const Measure& m) {
	// Normal size wraps exactly as it does without Large text (summed word widths), so the fallback is what Normal shows.
	Block normal = attempt(in, m, in.normalPt, false, kUsual);
	if (in.pt != in.normalPt) {
		Block large = attempt(in, m, in.pt, true, kUsual);
		if (!large.cut && large.optionalLost <= normal.optionalLost && large.end <= in.bottom) return large;
	}
	if (normal.end <= in.barTop) return normal;
	// Too tall even so (five caption lines and the folder line): the gaps close up.
	return attempt(in, m, in.normalPt, false, kTight);
}

Chips layoutChips(const std::vector<float>& large, const std::vector<float>& normal, float x, float w, float top, float bottom, bool isLarge) {
	const auto flow = [&](const std::vector<float>& widths, float pitch, float minBox) {
		Chips c;
		c.end = top;
		float fx = x, fy = top - 4;
		for (float cw : widths) {
			if (fx > x && fx + cw > x + w) { fx = x; fy += pitch; }
			if (bottom - (fy + pitch + 2) < minBox) continue; // skipped (the confirmation dialogs carry every warning)
			c.at.push_back({fx, fy});
			fx += cw + kChipGap;
			c.end = std::max(c.end, fy + pitch + 2);
		}
		return c;
	};
	Chips c = flow(large, isLarge ? kChipPitchLarge : kChipPitch, kMinDescription);
	if (isLarge && c.at.size() < large.size()) {
		c = flow(normal, kChipPitch, kMinDescriptionFallback);
		c.normalSize = true;
	}
	return c;
}

int updateLabelPt(const std::function<bool(int pt)>& fits, int usual, int smaller, bool isLarge, bool& toCaption) {
	toCaption = false;
	for (int pt : {usual, smaller}) {
		if (fits(pt)) return pt;
		if (isLarge && fits(textsize::normalPt(pt))) return pt;
	}
	toCaption = true;
	return smaller;
}

void addLabelLine(std::vector<install::CaptionLine>& caption, const std::string& label, bool deleteFailed) {
	if (!deleteFailed) caption.insert(caption.begin(), install::CaptionLine{label});
}

} // namespace detaillayout
