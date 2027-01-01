// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DialogLayout.h"

#include <algorithm>

#include "gfx/TextSize.h"

using textsize::Role;

namespace dialoglayout {
namespace {

Laid layAt(Text& text, const Content& d, float W, bool large) {
	Laid L;
	L.large = large;
	L.normal = textsize::large() && !large;
	const auto at = [&](int pt) { return L.normal ? textsize::normalPt(pt) : pt; };
	// The Normal size wraps as it does without Large text (summed word widths), so the fallback has Normal's lines.
	const auto wrap = [&](Font f, int pt, std::string_view s, int w, int maxLines) { return text.wrap(f, pt, s, w, maxLines, large); };
	L.pw = large ? std::min(W - 64, 576.0f) : std::min(W - 80, 480.0f);
	const int bodyW = (int)L.pw - 64;
	// The message is wrapped paragraph by paragraph ("\n\n" separates them, with a small gap instead of a blank line). When all of them do
	// not fit maxBodyLines, the longest paragraph gives up a line at a time (down to two), so every paragraph stays visible.
	auto& paras = L.paras;
	const int bodyPt = L.bodyPt = at(d.bodyPt);
	{
		std::vector<std::string_view> parts;
		size_t pos = 0;
		for (;;) {
			const size_t br = d.message.find("\n\n", pos);
			parts.push_back(d.message.substr(pos, br == std::string_view::npos ? br : br - pos));
			if (br == std::string_view::npos) break;
			pos = br + 2;
		}
		for (std::string_view part : parts)
			if (!part.empty()) paras.push_back(wrap(Font::Medium, bodyPt, part, bodyW, 0));
		auto total = [&] { size_t n = 0; for (auto& v : paras) n += v.size(); return n; };
		while (!d.noTrim && total() > (size_t)std::max(1, d.maxBodyLines)) {
			size_t big = 0;
			for (size_t i = 1; i < paras.size(); i++) if (paras[i].size() > paras[big].size()) big = i;
			if (paras.empty()) break;
			const size_t keep = paras[big].size() > 2 || paras.size() == 1 ? paras[big].size() - 1 : 0;
			if (keep == 0) break; // every paragraph is at its minimum: draw them all
			std::string joined;
			for (const std::string& l : paras[big]) joined += (joined.empty() ? "" : " ") + l;
			paras[big] = wrap(Font::Medium, bodyPt, joined, bodyW, (int)keep);
			L.trimmed = true;
		}
	}
	if (!d.progress) {
		if (!d.lead.empty()) L.leadLines = wrap(Font::Bold, at(textsize::pt(Role::Control)), d.lead, bodyW - 30, 3);
		if (!d.warning.empty()) L.warnLines = wrap(Font::Medium, at(textsize::pt(Role::Control)), d.warning, bodyW, 6);
		if (!d.footnote.empty()) L.footLines = wrap(Font::Medium, at(textsize::pt(Role::Body)), d.footnote, bodyW, 2);
	}
	L.lh = (float)text.lineHeight(Font::Medium, bodyPt);
	L.lhFoot = (float)text.lineHeight(Font::Medium, at(textsize::pt(Role::Body)));
	// Paragraph gaps only between paragraphs that exist.
	size_t msgLines = 0;
	for (auto& v : paras) msgLines += v.size();
	const float gapParas = paras.size() > 1 ? 10.0f * (float)(paras.size() - 1) : 0.0f;
	L.gapWarn = (!paras.empty() && !L.warnLines.empty()) ? 10.0f : 0.0f;
	L.gapFoot = (!paras.empty() || !L.warnLines.empty()) && !L.footLines.empty() ? 12.0f : 0.0f;
	L.gapLead = !L.leadLines.empty() && !paras.empty() ? 10.0f : 0.0f;
	// A line with a tall button glyph is taller than the others (M5 H6b).
	float glyphRoom = 0;
	const auto room = [&](Font f, int pt, const std::vector<std::string>& lines) {
		for (const std::string& l : lines) glyphRoom += 2.0f * (float)text.bleed(f, pt, l);
	};
	for (auto& v : paras) room(Font::Medium, bodyPt, v);
	room(Font::Bold, at(textsize::pt(Role::Control)), L.leadLines);
	room(Font::Medium, at(textsize::pt(Role::Control)), L.warnLines);
	room(Font::Medium, at(textsize::pt(Role::Body)), L.footLines);
	const float bodyH = L.leadLines.size() * L.lh + L.gapLead + msgLines * L.lh + gapParas + L.warnLines.size() * L.lh + L.footLines.size() * L.lhFoot + L.gapWarn + L.gapFoot +
	                    (d.progress ? 56 : 0) + glyphRoom;
	L.buttonsH = d.stacked && !d.progress ? d.buttons * 46.0f + (d.buttons - 1) * 10.0f : 46.0f;
	// The title box is 34 px at Normal (40 with Large text) and the buttons 46 px; the body follows lineHeight.
	L.titleH = large ? 40.0f : 34.0f;
	L.ph = 34 + L.titleH + 12 + bodyH + 26 + L.buttonsH + 24;
	if (d.progress && !d.cancellable) L.ph -= 46;
	return L;
}

} // namespace

Laid layout(Text& text, const Content& c, float canvasW) {
	const bool wantLarge = textsize::large() && !c.normalSize;
	Laid L = layAt(text, c, canvasW, wantLarge);
	// A tall Large dialog first gives up 16 px of padding (a replace question of ten lines needs it), then falls back to Normal size.
	if (wantLarge) {
		if (L.ph > 476) {
			L.tight = true;
			L.ph -= 16;
		}
		if (L.trimmed || L.ph > 478) L = layAt(text, c, canvasW, false);
	}
	// A message that is never trimmed and still does not fit the screen (only a much longer translation can do that) is drawn smaller, never cut.
	// The Replace question never gets here: the queue check refuses it first (install::replaceTextFits).
	if (c.noTrim && !c.progress)
		for (Content smaller = c; L.ph > 480 && smaller.bodyPt > 10;) {
			smaller.bodyPt--;
			L = layAt(text, smaller, canvasW, false);
		}
	return L;
}

} // namespace dialoglayout
