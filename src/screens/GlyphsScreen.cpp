// SPDX-License-Identifier: GPL-3.0-or-later
// Debug builds only (DEBUGTOOLS=1), M5 H6a: every button glyph at the Help table and hint sizes, Normal and Large, on a light and a dark
// ground, so the set can be looked at on a TV before H6b puts it into text. Opened by `./dev run --screen glyphs`.
#ifdef OPENSHOP_DEBUGTOOLS
#include <cmath>
#include <memory>
#include <string>

#include "App.h"
#include "gfx/Glyphs.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {

class GlyphsScreen : public Screen {
public:
	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width();
		app.topBar(ui, "Glyphs", "dev only");
		// Both text sizes at once, whatever the setting: the point sizes are worked out here.
		auto large = [](Role r) { return (int)std::lround((float)textsize::basePt(r) * textsize::kLargeScale); };
		const struct { const char* name; int pt; } sizes[] = {{"Help", textsize::basePt(Role::Caption)}, {"Hint", textsize::basePt(Role::Hint)},
		                                                      {"Help, Large", large(Role::Caption)}, {"Hint, Large", large(Role::Hint)}};
		constexpr float kRowH = 38, kPanelH = 4 * kRowH + 12, kGap = 10;
		const int labelPt = textsize::pt(Role::Micro);
		float y = (float)theme::topBarH + 8;
		for (const bool dark : {false, true}) {
			const Rect panel{theme::margin, y, W - 2 * theme::margin, kPanelH};
			ui.g.fillRoundRect(panel, 10, dark ? theme::text : theme::card);
			float rowY = y + 6;
			for (const auto& s : sizes) {
				ui.t.drawIn(Font::Medium, labelPt, s.name, {panel.x + 12, rowY, 108, kRowH}, dark ? theme::white : theme::textMuted);
				float x = panel.x + 132;
				for (int i = 0; i < glyphs::kButtons; i++) {
					const auto button = (glyphs::Button)i;
					const glyphs::Extent e = glyphs::extent(glyphs::ControllerFamily::WiiRemote, button, s.pt);
					ui.g.glyph(glyphs::ControllerFamily::WiiRemote, button, s.pt, x, std::round(rowY + (kRowH - (float)e.h) / 2));
					x += (float)e.w + 14;
				}
				rowY += kRowH;
			}
			y += kPanelH + kGap;
		}
		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
	}
};
} // namespace

std::unique_ptr<Screen> makeGlyphsScreen() { return std::make_unique<GlyphsScreen>(); }
#endif
