// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/HelpLayout.h"

#include <algorithm>
#include <cmath>

#include "core/I18n.h"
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

void table(Doc& d, float& y, const std::vector<helpcontent::ControlRow>& rows, float width, const MeasureFn& m) {
	// The two button columns are as wide as their widest cell (key caps in one line) or their longest header word; the Action column gets the rest.
	auto colW = [&](int col) {
		float w = 0;
		const std::string_view header = tr(helpcontent::kControlHeaderKeys[col]);
		for (size_t at = 0; at < header.size();) {
			const size_t sp = std::min(header.find(' ', at), header.size());
			w = std::max(w, (float)m(Style::TableHead, header.substr(at, sp - at)));
			at = sp + 1;
		}
		for (const helpcontent::ControlRow& r : rows) {
			const std::vector<std::string>& list = col == 0 ? r.wii : r.classic;
			float cell = 0;
			for (size_t i = 0; i < list.size(); i++) cell += (float)m(Style::Cap, list[i]) + 2 * kCapPadX + (i ? (float)m(Style::Muted, tr("help.table.or")) + 2 * kCapGap : 0.0f);
			w = std::max(w, cell);
		}
		return std::ceil(w);
	};
	const float w0 = std::min(colW(0), std::floor(width * 0.34f)), w1 = std::min(colW(1), std::floor(width * 0.34f)), w2 = width - w0 - w1 - 2 * kColGap;
	const float cx[3] = {0, w0 + kColGap, w0 + w1 + 2 * kColGap}, cw[3] = {w0, w1, w2};
	auto rule = [&](float at) { d.rules.push_back({0, at, width, 1}); };

	// Header: each title wraps inside its column.
	float hh = 0;
	for (int c = 0; c < 3; c++) {
		float yy = y;
		for (const std::string& ln : wrapped(m, Style::TableHead, tr(helpcontent::kControlHeaderKeys[c]), cw[c])) {
			d.runs.push_back({cx[c], yy, Style::TableHead, ln});
			yy += lineHeight(Style::TableHead);
		}
		hh = std::max(hh, yy - y);
	}
	y += hh + 6;
	rule(y);
	y += 6;

	// Key caps flow left to right inside their column and wrap to a new line when the next one would not fit. A cap wider than the column by itself
	// (a whole gesture, "Hold B and drag Pointer") wraps its text and grows taller.
	auto caps = [&](const std::vector<std::string>& list, float x0, float w, float top) {
		if (list.empty()) {
			const float lh = lineHeight(Style::Muted);
			d.runs.push_back({x0, top + (capH() - lh) / 2, Style::Muted, std::string(tr("help.table.none"))});
			return capH();
		}
		float x = 0, yy = top, rowH = capH(); // rowH: the tallest cap on the current line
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
			if (i && x + orW + cwid > w) { x = 0; yy += rowH + 4; rowH = capH(); orW = 0; }
			else if (i) {
				const float lh = lineHeight(Style::Muted);
				d.runs.push_back({x0 + x + kCapGap, yy + (capH() - lh) / 2, Style::Muted, std::string(tr("help.table.or"))});
				x += orW;
			}
			const float lh = lineHeight(Style::Cap);
			const float h = capH() + lh * (float)(text.size() - 1);
			rowH = std::max(rowH, h);
			d.caps.push_back({x0 + x, yy, cwid, h});
			for (size_t k = 0; k < text.size(); k++) d.runs.push_back({x0 + x + kCapPadX, yy + (capH() - lh) / 2 + lh * (float)k, Style::Cap, text[k]});
			x += cwid;
		}
		return yy + rowH - top;
	};

	for (const helpcontent::ControlRow& r : rows) {
		const float top = y;
		float h = std::max(caps(r.wii, cx[0], cw[0], top), caps(r.classic, cx[1], cw[1], top));
		const std::vector<std::string> act = wrapped(m, Style::Cell, r.action, cw[2]);
		const float lh = lineHeight(Style::Cell);
		const float ah = lh * (float)act.size();
		const float off = ah < capH() ? (capH() - ah) / 2 : 0;
		for (size_t i = 0; i < act.size(); i++) d.runs.push_back({cx[2], top + off + lh * (float)i, Style::Cell, act[i]});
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
			for (const std::string& ln : wrapped(measure, Style::Heading, b.text, width)) {
				d.runs.push_back({0, y, Style::Heading, ln});
				y += lineHeight(Style::Heading);
			}
			y += 2;
			break;
		}
		case BlockKind::Para:
		case BlockKind::Note: {
			const Style st = b.kind == BlockKind::Para ? Style::Para : Style::Note;
			for (const std::string& ln : wrapped(measure, st, b.text, width)) {
				d.runs.push_back({0, y, st, ln});
				y += lineHeight(st);
			}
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
