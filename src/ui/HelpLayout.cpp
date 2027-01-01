// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/HelpLayout.h"

#include <algorithm>
#include <cmath>

#include "core/I18n.h"
#include "gfx/GlyphText.h"
#include "gfx/TextSize.h"
#include "gfx/Wrap.h"

namespace helplayout {

StyleSpec spec(Style s) {
	using textsize::Role;
	switch (s) {
	case Style::Heading: return {true, textsize::pt(Role::Control)};
	case Style::Para: return {false, textsize::pt(Role::Body)};
	case Style::Note: return {false, textsize::pt(Role::Hint)};
	case Style::TableHead: return {true, textsize::pt(Role::Caption)};
	case Style::Cap: return {true, textsize::pt(Role::Caption)};
	case Style::Cell: return {false, textsize::pt(Role::Caption)};
	case Style::Muted: return {false, textsize::pt(Role::Caption)};
	}
	return {false, textsize::pt(Role::Body)};
}

float lineHeight(Style s) { return std::round((float)spec(s).pt * 1.4f); }

namespace {
std::vector<std::string> wrapped(const MeasureFn& m, Style st, std::string_view text, float w) {
	textwrap::Wrapper wr([&](std::string_view s) { return m(st, s); }, text, std::max(1, (int)w));
	wr.step();
	return wr.lines();
}

// The pitch of one line: the style's, or more (by an even number of px) when a button glyph in it is taller (M5 H6b). Its text sits in the middle.
struct Pitch { float h, pad; };
Pitch pitch(Style st, std::string_view line) {
	const float base = lineHeight(st), need = (float)glyphtext::glyphLineHeight(line, spec(st).pt);
	const float pad = need > base ? std::ceil((need - base) / 2) : 0.0f;
	return {base + 2 * pad, pad};
}

// Wrapped lines one under another from (x, y); returns the height they took.
float stack(Doc& d, Style st, const std::vector<std::string>& lines, float x, float y) {
	float yy = y;
	for (const std::string& ln : lines) {
		const Pitch p = pitch(st, ln);
		d.runs.push_back({x, yy + p.pad, st, ln});
		yy += p.h;
	}
	return yy - y;
}

void table(Doc& d, float& y, const std::vector<helpcontent::ControlRow>& rows, float width, const MeasureFn& m) {
	// The Button column is as wide as its widest cell (in one line) or its header's longest word, at most a little over half; Action gets the rest.
	auto buttonW = [&] {
		float w = 0;
		const std::string_view header = tr(helpcontent::kControlHeaderKeys[0]);
		for (size_t at = 0; at < header.size();) {
			const size_t sp = std::min(header.find(' ', at), header.size());
			w = std::max(w, (float)m(Style::TableHead, header.substr(at, sp - at)));
			at = sp + 1;
		}
		for (const helpcontent::ControlRow& r : rows) {
			const std::vector<std::string>& list = r.buttons;
			float cell = 0;
			for (size_t i = 0; i < list.size(); i++) cell += (float)m(Style::Cap, list[i]) + 2 * kCapPadX + (i ? (float)m(Style::Muted, tr("help.table.or")) + 2 * kCapGap : 0.0f);
			w = std::max(w, cell);
		}
		return std::ceil(w);
	};
	const float w0 = std::min(buttonW(), std::floor(width * 0.55f)), w1 = width - w0 - kColGap;
	const float cx[2] = {0, w0 + kColGap}, cw[2] = {w0, w1};
	auto rule = [&](float at) { d.rules.push_back({0, at, width, 1}); };

	// Header: each title wraps inside its column.
	float hh = 0;
	for (int c = 0; c < 2; c++) {
		float yy = y;
		yy += stack(d, Style::TableHead, wrapped(m, Style::TableHead, tr(helpcontent::kControlHeaderKeys[c]), cw[c]), cx[c], yy);
		hh = std::max(hh, yy - y);
	}
	y += hh + 6;
	rule(y);
	y += 6;

	// Key caps flow left to right inside their column and wrap to a new line when the next one would not fit. A cap wider than the column by itself
	// (a whole gesture, "Hold B and drag Pointer") wraps its text and grows taller.
	// A cell that shows a button's glyph (M5 H6b) has no key cap around it: the glyph is the button. `first` is the height the row's first line
	// takes in both columns: capH, or more for a tall glyph.
	auto caps = [&](const std::vector<std::string>& list, float x0, float w, float top, float first) {
		if (list.empty()) {
			const float lh = lineHeight(Style::Muted);
			d.runs.push_back({x0, top + (first - lh) / 2, Style::Muted, std::string(tr("help.table.none"))});
			return first;
		}
		float x = 0, yy = top, rowH = first; // rowH: the tallest cap on the current line
		for (size_t i = 0; i < list.size(); i++) {
			std::vector<std::string> text{list[i]};
			float cwid = (float)m(Style::Cap, list[i]) + 2 * kCapPadX;
			if (cwid > w) {
				text = wrapped(m, Style::Cap, list[i], w - 2 * kCapPadX);
				cwid = 0;
				for (const std::string& ln : text) cwid = std::max(cwid, (float)m(Style::Cap, ln) + 2 * kCapPadX);
			}
			float orW = 0;
			if (i) orW = (float)m(Style::Muted, tr("help.table.or")) + 2 * kCapGap;
			if (i && x + orW + cwid > w) { x = 0; yy += rowH + 4; rowH = first; orW = 0; }
			else if (i) {
				const float lh = lineHeight(Style::Muted);
				d.runs.push_back({x0 + x + kCapGap, yy + (first - lh) / 2, Style::Muted, std::string(tr("help.table.or"))});
				x += orW;
			}
			const float lh = lineHeight(Style::Cap);
			const float down = (first - capH()) / 2; // centred on a row that a glyph made taller
			float more = 0;                         // of the lines after the first
			for (size_t k = 1; k < text.size(); k++) more += pitch(Style::Cap, text[k]).h;
			const float h = capH() + more;
			rowH = std::max(rowH, h + 2 * down);
			if (!glyphtext::hasMarks(list[i])) d.caps.push_back({x0 + x, yy + down, cwid, h});
			float ty = yy + down + (capH() - lh) / 2;
			for (size_t k = 0; k < text.size(); k++) {
				d.runs.push_back({x0 + x + kCapPadX, ty, Style::Cap, text[k]});
				if (k + 1 < text.size()) ty += (pitch(Style::Cap, text[k]).h + pitch(Style::Cap, text[k + 1]).h) / 2;
			}
			x += cwid;
		}
		return yy + rowH - top;
	};

	for (const helpcontent::ControlRow& r : rows) {
		const float top = y;
		float first = capH();
		for (const std::string& cell : r.buttons) first = std::max(first, (float)glyphtext::glyphLineHeight(cell, spec(Style::Cap).pt));
		float h = caps(r.buttons, cx[0], cw[0], top, first);
		const std::vector<std::string> act = wrapped(m, Style::Cell, r.action, cw[1]);
		float ah = 0;
		for (const std::string& ln : act) ah += pitch(Style::Cell, ln).h;
		const float off = ah < first ? (first - ah) / 2 : 0;
		stack(d, Style::Cell, act, cx[1], top + off);
		h = std::max(h, off + ah);
		y += h + 6;
		rule(y - 3);
	}
}
} // namespace

Doc build(const std::vector<helpcontent::Block>& blocks, const std::vector<helpcontent::ControlRow>& rows, float width, const MeasureFn& measure) {
	using helpcontent::BlockKind;
	Doc d;
	float y = 0;
	bool first = true;
	for (const helpcontent::Block& b : blocks) {
		switch (b.kind) {
		case BlockKind::Heading: {
			if (!first) y += kHeadingGapAbove;
			y += stack(d, Style::Heading, wrapped(measure, Style::Heading, b.text, width), 0, y);
			y += 2;
			break;
		}
		case BlockKind::Para:
		case BlockKind::Note: {
			const Style st = b.kind == BlockKind::Para ? Style::Para : Style::Note;
			y += stack(d, st, wrapped(measure, st, b.text, width), 0, y);
			y += kParaGap;
			break;
		}
		case BlockKind::Table:
			if (!first) y += 4;
			table(d, y, rows, width, measure);
			y += 4;
			break;
		}
		first = false;
	}
	d.height = y;
	return d;
}

} // namespace helplayout
