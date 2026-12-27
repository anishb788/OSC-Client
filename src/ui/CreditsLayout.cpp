// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/CreditsLayout.h"

#include <algorithm>
#include <cmath>

#include "gfx/TextSize.h"
#include "gfx/Wrap.h"

namespace creditslayout {

StyleSpec spec(Style s) {
	using textsize::Role;
	switch (s) {
	case Style::Title: return {true, textsize::pt(Role::Headline)};
	case Style::Version: return {false, textsize::pt(Role::Body)};
	case Style::Label: return {true, textsize::pt(Role::Caption)};
	case Style::Body: return {false, textsize::pt(Role::Body)};
	case Style::Fine: return {false, textsize::pt(Role::Hint)};
	}
	return {false, textsize::pt(Role::Body)};
}

float lineHeight(Style s) { return std::round((float)spec(s).pt * 1.4f); }

namespace {
std::vector<std::string> wrapped(const MeasureFn& m, Style st, std::string_view text, float w) {
	// Measured whole near the edge: the word sums run short, and a line of the FONT block ran 2 px past its column.
	textwrap::Wrapper wr([&](std::string_view s) { return m(st, s); }, text, std::max(1, (int)w), 0, true);
	wr.step();
	return wr.lines();
}
} // namespace

Doc build(const Header& header, const std::vector<Block>& blocks, std::string_view fine, float width, const MeasureFn& m) {
	Doc d;
	float y = 0;

	// Header: the name, then the version line on the same baseline when it fits beside it, else under it.
	const float tl = lineHeight(Style::Title), vl = lineHeight(Style::Version);
	d.runs.push_back({0, 0, Style::Title, header.title});
	const float titleW = (float)m(Style::Title, header.title);
	y = tl;
	if (!header.sub.empty()) {
		const float subW = (float)m(Style::Version, header.sub);
		if (titleW + kTitleGap + subW <= width) {
			d.runs.push_back({titleW + kTitleGap, tl - vl - 2, Style::Version, header.sub});
		} else {
			float yy = tl + 2;
			for (const std::string& ln : wrapped(m, Style::Version, header.sub, width)) {
				d.runs.push_back({0, yy, Style::Version, ln});
				yy += vl;
			}
			y = yy;
		}
	}
	y += 8;
	d.rules.push_back({0, y, width, 1});
	y += 1 + kSectionGap;

	// Two columns of labeled blocks; a row is as tall as its taller block.
	const float colW = std::floor((width - kColGap) / 2);
	const float bl = lineHeight(Style::Body), ll = lineHeight(Style::Label);
	for (size_t i = 0; i < blocks.size(); i += 2) {
		float rowH = 0;
		for (size_t c = 0; c < 2 && i + c < blocks.size(); c++) {
			const Block& b = blocks[i + c];
			const float x = c ? colW + kColGap : 0;
			d.runs.push_back({x, y, Style::Label, b.label});
			float yy = y + ll + kLabelGap;
			for (const std::string& ln : wrapped(m, Style::Body, b.text, colW)) {
				d.runs.push_back({x, yy, Style::Body, ln});
				yy += bl;
			}
			rowH = std::max(rowH, yy - y);
		}
		y += rowH + kRowGap;
	}

	// The fine print, the full width.
	if (!fine.empty()) {
		y += kSectionGap - kRowGap;
		d.rules.push_back({0, y, width, 1});
		y += 1 + 8;
		const float fl = lineHeight(Style::Fine);
		for (const std::string& ln : wrapped(m, Style::Fine, fine, width)) {
			d.runs.push_back({0, y, Style::Fine, ln});
			y += fl;
		}
	} else {
		y -= kRowGap;
	}
	d.height = y;
	return d;
}

} // namespace creditslayout
