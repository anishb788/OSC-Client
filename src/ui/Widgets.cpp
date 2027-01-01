#include "ui/Widgets.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "audio/Audio.h"
#include "catalog/Catalog.h"
#include "core/I18n.h"
#include "gfx/IconCache.h"
#include "gfx/Text.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/TopBarLayout.h"

using textsize::Role;

void drawFocusRing(Ui& ui) {
	Ui::Ring ring;
	if (!ui.movingRing(ring)) return;
	// Where the widget's own ring will be: just outside its grown shape.
	if (ring.clip) ui.g.pushClip(*ring.clip);
	ui.g.roundRectRing(ring.r.inset(-3.5f), ring.radius + 3.5f, 3.0f, theme::accent.withAlpha(0.9f * ring.alpha));
	if (ring.clip) ui.g.popClip();
}

void drawCard(Ui& ui, Rect r, float hov, float radius, Id ringId, std::optional<Rect> ringClip) {
	if (ringId) ui.noteRing(ringId, r, radius, ringClip);
	Rect g = r.inset(-2.5f * hov);
	ui.g.softShadow(g, radius, 1.0f + hov * 0.8f);
	if (hov > 0.01f) ui.g.fillRoundRect(g.inset(-3), radius + 3, theme::accent.withAlpha(0.28f * hov));
	float bw = 1.5f + 1.5f * hov;
	ui.g.roundRectBorder(g, radius, bw, lerp(theme::border, theme::accent, hov), theme::card);
}

namespace {
const theme::Gloss& glossFor(Pill style) {
	switch (style) {
	case Pill::Primary: return theme::glossPrimary;
	case Pill::Selected: return theme::glossSelected;
	case Pill::Destructive: return theme::glossDestructive;
	case Pill::Disabled: return theme::glossDisabled;
	case Pill::Installed: return theme::glossInstalled;
	case Pill::Normal: break;
	}
	return theme::glossNormal;
}
} // namespace

// Every button in the UI but the square ones (drawSquare) is drawn here (pills, arrows, keyboard keys, dialog buttons), so the
// glossy look lives in one place: Gfx::glossyRoundRect with a preset from Theme.h.
int pillLabelPt(Text& t, int size, std::string_view label, float width, bool icon, bool leftAlign) {
	if (!textsize::large()) return size;
	// The icon is sized from the label, so each size is tried with its own icon.
	const auto fits = [&](int pt) { return t.width(Font::Bold, pt, label) <= (int)(width - 24 - (icon ? pt * 1.15f + (leftAlign ? 10 : 8) : 0)); };
	const int normal = textsize::normalPt(size);
	return !fits(size) && fits(normal) ? normal : size;
}

bool pillButton(Ui& ui, Id id, Rect r, std::string_view label, const PillSpec& spec) {
	const bool inert = spec.style == Pill::Disabled || spec.style == Pill::Installed;
	if (inert && !spec.reportInert) ui.silenceNextActivation(); // no click sound for something that does nothing
	bool clicked = ui.item(id, r) && (!inert || spec.reportInert);
	ui.noteRing(id, r, spec.radius >= 0 ? spec.radius : std::min(r.w, r.h) / 2);
	float hov = ui.hover(id);
	const float sq = inert ? 0.0f : ui.squash(id);
	Rect g = r.inset(-2.0f * hov).inset(theme::anim::kPressSquashX * sq, theme::anim::kPressSquashY * sq);
	float rad = spec.radius >= 0 ? std::min(spec.radius, std::min(g.w, g.h) / 2) : std::min(g.w, g.h) / 2;
	const theme::Gloss& gloss = glossFor(spec.style);
	Color fg = spec.labelColor.value_or(gloss.text);
	int fontSize = spec.fontSize;
	const std::optional<Icon>& icon = spec.icon;

	ui.g.softShadow(g, rad, 0.8f + hov * 0.6f);
	if (hov > 0.01f) ui.g.fillRoundRect(g.inset(-3), rad + 3, theme::accent.withAlpha(0.25f * hov));
	ui.g.glossyRoundRect(g, rad, gloss, hov);

	// Optional trailing badge ("2 updates"): white bold text on orange, 8 px from the right edge.
	float badgeW = 0;
	if (!spec.badge.empty()) {
		const int bs = textsize::pt(Role::Caption);
		badgeW = (float)ui.t.width(Font::Bold, bs, spec.badge) + 20;
		Rect b{g.right() - 8 - badgeW, g.cy() - 13 + spec.contentDy, badgeW, 26};
		ui.g.fillRoundRect(b, 13, theme::orange);
		ui.t.drawIn(Font::Bold, bs, spec.badge, b, theme::white, Align::Center);
		badgeW += 8 + 8;
	}

	float dy = spec.contentDy;
	if (!label.empty()) fontSize = pillLabelPt(ui.t, fontSize, label, r.w - badgeW, icon.has_value(), spec.leftAlign);
	int tw = ui.t.width(Font::Bold, fontSize, label);
	float iconSize = icon ? fontSize * 1.15f : 0;
	float gap = icon && !label.empty() ? (spec.leftAlign ? 10 : 8) : 0;
	// Cut to the button at rest (r.w), not to the hover-grown g: the label would otherwise be ellipsized at a new width on each frame of the hover animation,
	// every one a new text texture (Increment 18 Part 4).
	float total = std::min(iconSize + gap + tw, r.w - 24 - badgeW);
	// A left-aligned label is anchored to the button at rest (r.x), so it does not slide 2 px left as the hover grows the pill.
	float x = spec.leftAlign ? r.x + spec.padLeft : g.cx() - total / 2;
	if (icon) {
		ui.g.icon(*icon, {x, g.cy() - iconSize / 2 + dy, iconSize, iconSize}, spec.iconColor.value_or(fg));
		x += iconSize + gap;
	}
	if (!label.empty()) {
		Rect tr{x, g.y + dy, total - iconSize - gap + 1, g.h};
		if (gloss.textShadow.a) ui.t.drawIn(Font::Bold, fontSize, label, tr.offset(0, 1), gloss.textShadow);
		ui.t.drawIn(Font::Bold, fontSize, label, tr, fg);
	}
	return clicked;
}

bool progressCapsule(Ui& ui, Id id, Rect r, std::string_view label, float fraction, std::string_view chip, int fontSize) {
	const bool clicked = ui.item(id, r);
	ui.noteRing(id, r, std::min(r.w, r.h) / 2);
	const float hov = ui.hover(id);
	const float sq = ui.squash(id);
	const Rect g = r.inset(-2.0f * hov).inset(theme::anim::kPressSquashX * sq, theme::anim::kPressSquashY * sq);
	const float rad = g.h / 2;
	ui.g.softShadow(g, rad, 0.8f + hov * 0.6f);
	if (hov > 0.01f) ui.g.fillRoundRect(g.inset(-3), rad + 3, theme::accent.withAlpha(0.25f * hov));
	ui.g.roundRectBorder(g, rad, 1.5f, Color{185, 199, 210}, Color{227, 237, 243}); // #B9C7D2 border, #E3EDF3 track
	const Rect in = g.inset(2.5f);
	if (fraction >= 0) {
		const float f = std::clamp(fraction, 0.0f, 1.0f);
		if (f > 0.0f) {
			const float w = std::max(in.h, in.w * f); // never narrower than the capsule is tall, so the rounded end always shows
			ui.g.glossyRoundRect({in.x, in.y, std::min(w, in.w), in.h}, in.h / 2, theme::glossProgress, 0.0f);
		}
	} else {
		const float segW = in.w * 0.36f;
		const float t = 0.5f + 0.5f * std::sin((float)ui.time * theme::anim::kSweepSpeed); // 0..1..0 about every 2.4 s
		ui.g.glossyRoundRect({in.x + (in.w - segW) * t, in.y, segW, in.h}, in.h / 2, theme::glossProgress, 0.0f);
	}
	float right = g.right() - 14;
	float labelW = r.w - 18 - 14; // the label's width from the capsule at rest, not the hover-grown g (see pillButton)
	if (!chip.empty()) {
		const int cs = std::max(textsize::pt(Role::Micro), fontSize - 3);
		const float cw = std::max(46.0f, (float)ui.t.width(Font::Bold, cs, chip) + 16);
		const Rect c{right - cw, g.cy() - 14, cw, 28};
		ui.g.roundRectBorder(c, 14, 1.5f, Color{185, 199, 210}, theme::white);
		ui.t.drawIn(Font::Bold, cs, chip, c, theme::accentDark, Align::Center);
		right -= cw + 8;
		labelW -= cw + 8;
	}
	ui.t.drawIn(Font::Bold, fontSize, label, {g.x + 18, g.y, std::max(0.0f, labelW), g.h}, theme::glossProgress.text);
	return clicked;
}

namespace {
// `g` with every alpha scaled by `a`, so a glossy badge fades with its toast.
theme::Gloss fadedGloss(const theme::Gloss& g, float a) {
	auto f = [a](Color c) { c.a = (Uint8)std::lround(c.a * a); return c; };
	theme::Gloss r = g;
	r.top = f(g.top); r.mid = f(g.mid); r.bottom = f(g.bottom); r.border = f(g.border);
	r.shineTop = (Uint8)std::lround(g.shineTop * a); r.shineBottom = (Uint8)std::lround(g.shineBottom * a);
	r.textShadow = f(g.textShadow);
	return r;
}
} // namespace

void drawToast(Ui& ui, const toasts::Toast& t, float presence) {
	const float a = std::clamp(presence, 0.0f, 1.0f);
	if (a <= 0.0f) return;
	const float W = (float)ui.g.width(), H = (float)ui.g.height();
	const float kH = textsize::box(48, 58);
	constexpr float kBadge = 32, kPadL = 8, kGap = 12, kPadR = 18;
	const float textX0 = kPadL + kBadge + kGap;
	const float maxW = std::min(W - 2.0f * theme::margin, 600.0f);
	const int textMax = std::max(40, (int)(maxW - textX0 - kPadR));
	const int titleSize = ui.t.fitPt(Font::Bold, textsize::pt(Role::Item), t.title, (float)textMax);
	const int detailSize = ui.t.fitPt(Font::Medium, textsize::pt(Role::Caption), t.detail, (float)textMax);
	const std::string title = ui.t.ellipsize(Font::Bold, titleSize, t.title, textMax);
	const std::string detail = ui.t.ellipsize(Font::Medium, detailSize, t.detail, textMax);
	const float tw = (float)std::max(ui.t.width(Font::Bold, titleSize, title), detail.empty() ? 0 : ui.t.width(Font::Medium, detailSize, detail));
	const float w = std::min(maxW, std::max(200.0f, textX0 + tw + kPadR));
	const float e = easeOutCubic(a);
	const Rect r{std::round(W / 2 - w / 2), std::round(H - theme::bottomBarH - 14 - kH + (1 - e) * 18), w, kH};

	ui.g.softShadow(r, kH / 2, 1.1f * a);
	ui.g.roundRectBorder(r, kH / 2, 1.5f, theme::border.withAlpha(a), theme::card.withAlpha(a));

	const Rect badge{r.x + kPadL, r.y + (kH - kBadge) / 2, kBadge, kBadge};
	const theme::Gloss& base = t.tone == toasts::Tone::Failure ? theme::glossWarning
	                           : t.tone == toasts::Tone::Success ? theme::glossPrimary : theme::glossNormal;
	ui.g.glossyRoundRect(badge, 10, fadedGloss(base, a), 0.0f); // a rounded square, not a circle
	const Icon ic = t.tone == toasts::Tone::Failure ? Icon::Warning : t.tone == toasts::Tone::Success ? Icon::Check : Icon::Info;
	const Color glyph = t.tone == toasts::Tone::Info ? theme::accentDark : theme::white;
	ui.g.icon(ic, badge.inset(6.5f), glyph.withAlpha(a));

	const float tx = r.x + textX0;
	if (detail.empty()) {
		ui.t.drawIn(Font::Bold, titleSize, title, {tx, r.y, tw + 2, kH}, theme::text.withAlpha(a));
	} else {
		ui.t.drawIn(Font::Bold, titleSize, title, {tx, r.y + 4, tw + 2, textsize::box(22, 27)}, theme::text.withAlpha(a));
		ui.t.drawIn(Font::Medium, detailSize, detail, {tx, r.y + textsize::box(25, 31), tw + 2, textsize::box(18, 23)}, theme::textMuted.withAlpha(a));
	}
}

bool iconCapsule(Ui& ui, Id id, Rect r, Icon icon, bool enabled, bool reportInert) {
	return pillButton(ui, id, r, {},
	                  {.style = enabled ? Pill::Normal : Pill::Disabled, .icon = icon, .fontSize = textsize::kIconSmall,
	                   .iconColor = enabled ? theme::accentDark : theme::muted, .reportInert = reportInert});
}

float sectionLabel(Ui& ui, float x, float y, std::string_view text) {
	const int kSize = textsize::pt(Role::Caption);
	constexpr float kSpacing = 1.6f;
	constexpr Color kColour{0, 110, 153}; // #006E99
	float cx = x;
	for (size_t i = 0; i < text.size();) { // one UTF-8 character at a time (the labels are ASCII capitals)
		size_t n = 1;
		while (i + n < text.size() && ((uint8_t)text[i + n] & 0xC0) == 0x80) n++;
		const std::string_view ch = text.substr(i, n);
		cx += ui.t.draw(Font::Bold, kSize, ch, cx, y, kColour) + (ch == " " ? kSpacing + 2 : kSpacing);
		i += n;
	}
	return cx - x - kSpacing;
}

void progressBar(Ui& ui, Rect r, float fraction) {
	const float rad = r.h / 2;
	ui.g.roundRectBorder(r, rad, 1.0f, Color{185, 199, 210}, Color{227, 237, 243}); // the same track as the progress capsule
	const Rect in = r.inset(1.5f);
	if (in.w <= 0 || in.h <= 0) return;
	if (fraction >= 0) {
		const float f = std::clamp(fraction, 0.0f, 1.0f);
		if (f > 0.0f) ui.g.glossyRoundRect({in.x, in.y, std::min(in.w, std::max(in.h, in.w * f)), in.h}, in.h / 2, theme::glossProgress, 0.0f);
	} else {
		const float segW = in.w * 0.30f;
		const float t = 0.5f + 0.5f * std::sin((float)ui.time * theme::anim::kSweepSpeed);
		ui.g.glossyRoundRect({in.x + (in.w - segW) * t, in.y, segW, in.h}, in.h / 2, theme::glossProgress, 0.0f);
	}
}

void drawResultBadge(Ui& ui, Rect r) {
	ui.g.glossyRoundRect(r, std::min(r.w, r.h) * 0.3f, theme::glossInstalled, 0.0f); // a rounded square, not a circle
	ui.g.icon(Icon::Check, r.inset(std::min(r.w, r.h) * 0.2f), theme::white);
}

bool arrowButton(Ui& ui, Id id, Rect r, Icon dir, int iconFontSize) {
	// A capsule like every other button (same hover growth, focus ring and, from Increment 4e, gloss).
	ui.silenceNextActivation(); // every arrow turns a page: the page's sound is the only one
	return pillButton(ui, id, r, {}, {.icon = dir, .fontSize = iconFontSize, .iconColor = theme::accentDark});
}

Color categoryColor(std::string_view c) {
	if (c == "games") return {255, 146, 64};
	if (c == "emulators") return {150, 112, 232};
	if (c == "utilities") return {52, 180, 232};
	if (c == "media") return {238, 92, 146};
	if (c == "demos") return {84, 192, 112};
	return {128, 140, 152};
}

Icon categoryIcon(std::string_view c) {
	if (c == "games") return Icon::Gamepad;
	if (c == "emulators") return Icon::Cartridge;
	if (c == "utilities") return Icon::Wrench;
	if (c == "media") return Icon::Play;
	if (c == "demos") return Icon::Sparkle;
	return Icon::Grid;
}

static void drawIconPlaceholder(Ui& ui, const AppEntry& app, Rect r) {
	Color base = categoryColor(app.category);
	// Vary the hue a little per app so neighbouring placeholders differ.
	uint32_t h = makeId(app.slug);
	Color top = lerp(base, theme::white, 0.25f + (h % 7) * 0.03f);
	Color bottom = lerp(base, Color{0, 0, 0}, 0.08f + (h % 5) * 0.03f);
	float rad = std::min(r.h * 0.22f, 10.0f);
	// Anti-aliased base in the bottom colour, the gradient inside it (gradientRoundRect's own edge is not smoothed).
	ui.g.fillRoundRect(r, rad, bottom);
	const Gfx::GradStop stops[2] = {{0, top}, {1, bottom}};
	ui.g.gradientRoundRect(r.inset(1), std::max(0.0f, rad - 1), stops, 2);
	ui.g.fillRoundRect({r.x + 3, r.y + 2, r.w - 6, r.h * 0.4f}, rad * 0.8f, Color{255, 255, 255, 40});
	int size = std::max(10, (int)(r.h * 0.36f)); // from the icon box, not a role: it follows the box
	const Rect tr = r.inset(r.h * 0.18f, 0); // not drawIn: its Large text fitting is for role sizes
	ui.t.draw(Font::Bold, size, ui.t.ellipsize(Font::Bold, size, app.name, (int)tr.w), tr.cx(), tr.cy() - ui.t.lineHeight(Font::Bold, size) / 2.0f, theme::white, Align::Center);
}

void drawAppIcon(Ui& ui, const AppEntry& app, Rect r) {
	std::optional<IconCache::View> v;
	if (ui.icons) v = ui.icons->get(app.slug, app.iconUrl, app.iconSize, ui.time);
	// The placeholder stays underneath until the fade-in is complete (and for good when there is no icon).
	if (!v || v->alpha < 1.0f) drawIconPlaceholder(ui, app, r);
	if (!v) return;
	// Aspect-fit: the API's icons are 128x48, but nothing here relies on it.
	const float k = std::min(r.w / (float)v->w, r.h / (float)v->h);
	const float dw = v->w * k, dh = v->h * k;
	ui.g.drawTexture(v->tex, {r.cx() - dw / 2, r.cy() - dh / 2, dw, dh}, theme::white.withAlpha(v->alpha));
}

namespace {
int chipFont() { return textsize::pt(textsize::Role::Caption); }
constexpr float kChipPad = 9, kChipIconW = 14, kChipIconGap = 5;
} // namespace

float chipWidth(Ui& ui, std::string_view label, bool hasIcon, bool normalSize) {
	return kChipPad * 2 + (hasIcon ? kChipIconW + kChipIconGap : 0) + ui.t.width(Font::Bold, normalSize ? textsize::normalPt(chipFont()) : chipFont(), label);
}

float drawChip(Ui& ui, float x, float y, std::string_view label, Color c, std::optional<Icon> icon, bool normalSize) {
	const int fs = normalSize ? textsize::normalPt(chipFont()) : chipFont();
	float h = normalSize ? 22.0f : textsize::box(22, 26), iconW = icon ? kChipIconW : 0, pad = kChipPad;
	float w = chipWidth(ui, label, icon.has_value(), normalSize);
	ui.g.fillRoundRect({x, y, w, h}, h / 2, c.withAlpha(0.16f));
	float tx = x + pad;
	if (icon) { ui.g.icon(*icon, {tx, y + (h - iconW) / 2, iconW, iconW}, c); tx += iconW + 5; }
	ui.t.draw(Font::Bold, fs, label, tx, y + h / 2 - ui.t.lineHeight(Font::Bold, fs) / 2.0f, lerp(c, Color{0, 0, 0}, 0.25f));
	return w;
}

namespace {
constexpr Icon kTopBarIcons[topbar::kCount] = {Icon::Download, Icon::SquareRefresh, Icon::SquareSettings};
constexpr const char* kTopBarIds[topbar::kCount] = {"topbar:downloads", "topbar:refresh", "topbar:settings"};
constexpr float kSquareRadius = 9;
constexpr float kBadgeLeft = 32; // the badge's left edge, from the square's (its white rim starts 2 px before)
Rect toRect(const topbar::Box& b) { return {b.x, b.y, b.w, b.h}; }
} // namespace

void drawSquare(Ui& ui, Rect r, Icon icon, const SquareState& st, float hov, float squash) {
	const Rect g = r.inset(-2.0f * hov).inset(theme::anim::kPressSquashX * squash, theme::anim::kPressSquashY * squash);
	ui.g.softShadow(g, kSquareRadius, 0.9f + hov * 0.6f);
	if (hov > 0.01f) ui.g.fillRoundRect(g.inset(-4), kSquareRadius + 4, theme::accent.withAlpha(0.3f * hov));
	if (st.active) ui.g.fillRoundRect(g.inset(-2), kSquareRadius + 2, theme::accent); // peeks out around the border
	ui.g.glossyRoundRect(g, kSquareRadius, st.active ? theme::glossSquareActive : theme::glossSquare, hov);

	// One size and colour for every glyph, active or not (the active state is the border's). With a progress strip the glyph moves up, so
	// the strip has clear space below it.
	constexpr float kGlyph = 28;
	const Rect glyph{g.cx() - kGlyph / 2, g.cy() - kGlyph / 2 - (st.progress ? 4.0f : 0.0f), kGlyph, kGlyph};
	ui.g.icon(icon, glyph.offset(0, 1), theme::white); // a white edge under the glyph, pressed into the body
	ui.g.icon(icon, glyph, theme::squareGlyph);

	if (st.progress) {
		const Rect track{g.x + 7, g.bottom() - 6 - 4, g.w - 14, 4};
		ui.g.fillRoundRect(track, 2, theme::squareTrack);
		if (st.progressSweeps) {
			const float segW = track.w * 0.36f;
			const float t = 0.5f + 0.5f * std::sin((float)ui.time * theme::anim::kSweepSpeed);
			ui.g.fillRoundRect({track.x + (track.w - segW) * t, track.y, segW, track.h}, 2, theme::accentDark);
		} else {
			const float p = std::clamp(*st.progress, 0.0f, 1.0f);
			if (p > 0.01f) ui.g.fillRoundRect({track.x, track.y, std::max(4.0f, track.w * p), track.h}, 2, theme::accentDark);
		}
	}
}

bool squareButton(Ui& ui, Id id, Rect nav, Rect hit, Rect face, Icon icon, const SquareState& st) {
	const bool clicked = ui.item(id, nav, hit);
	ui.noteRing(id, face, kSquareRadius);
	drawSquare(ui, face, icon, st, ui.hover(id), ui.squash(id));
	return clicked;
}

Rect squareBadgeRect(Ui& ui, Rect square, const Badge& badge) {
	// At least 24 px wide for 20 px tall. It starts kBadgeLeft px into the square, right of the Download arrow, and overhangs the
	// corner to the right; its rim's top is the screen's top edge. Two or more characters reach over the next square's left edge.
	const float w = std::max(24.0f, (float)ui.t.width(Font::Bold, textsize::pt(Role::Micro), badge.text) + 14);
	return {square.x + kBadgeLeft, square.y - 3, w, textsize::box(20, 23)};
}

void drawSquareBadge(Ui& ui, Rect square, const Badge& badge) {
	if (badge.text.empty()) return;
	// A glossy rounded square (one character) or capsule (more), never a circle, with a white rim that keeps it apart from the
	// square under it. It is placed clear of the Download arrow (widget_test counts the arrow's pixels).
	const Rect b = squareBadgeRect(ui, square, badge);
	ui.g.fillRoundRect(b.inset(-2), 9, theme::white);
	const theme::Gloss& gloss = badge.warn ? theme::glossWarning : theme::glossPrimary;
	ui.g.glossyRoundRect(b, 7, gloss, 0.0f);
	if (gloss.textShadow.a) ui.t.drawIn(Font::Bold, textsize::pt(Role::Micro), badge.text, b.offset(0, 1), gloss.textShadow, Align::Center);
	ui.t.drawIn(Font::Bold, textsize::pt(Role::Micro), badge.text, b, theme::white, Align::Center);
}

bool anyTopBarFocused(const Ui& ui) {
	for (const char* id : kTopBarIds) if (ui.focused(makeId(id))) return true;
	return false;
}

std::optional<TopBarAction> drawTopBar(Ui& ui, std::string_view title, std::string_view subtitle,
                                       const TopBarButtons* buttons) {
	float W = (float)ui.g.width();
	const float h = theme::topBarH;
	ui.g.gradientV({0, h, W, 10}, Color{0, 40, 80, 26}, Color{0, 40, 80, 0});
	ui.g.gradientV({0, 0, W, h}, theme::white, Color{246, 249, 251});
	ui.g.fillRect({0, h - 3, W, 3}, theme::accent);
	ui.g.fillRect({0, h - 3, W, 1}, Color{140, 220, 248});

	std::array<bool, topbar::kCount> vis{};
	if (buttons) for (int i = 0; i < topbar::kCount; i++) vis[i] = buttons->b[i].visible;
	topbar::Layout lay = topbar::layout(W, theme::margin, vis);

	float x = theme::margin;
	int titlePt = textsize::pt(Role::ScreenTitle);
	int titleW = ui.t.width(Font::Bold, titlePt, title);
	int subW = subtitle.empty() ? 0 : ui.t.width(Font::Medium, textsize::pt(Role::Body), subtitle);
	topbar::Fit fit = topbar::fit(W, theme::margin, lay.titleRight, (float)titleW, (float)subW);
	if (textsize::large() && !subtitle.empty()) {
		// Large text: when the subtitle would be cut even at its Normal size but the title at Normal size makes room for it, the title gives way.
		const int normal = textsize::normalPt(titlePt), sn = ui.t.width(Font::Medium, textsize::normalPt(textsize::pt(Role::Body)), subtitle);
		const float room = lay.titleRight - theme::margin - topbar::kTitleGap;
		const int nw = ui.t.width(Font::Bold, normal, title);
		if (sn > room - titleW && sn <= room - nw) {
			titlePt = normal;
			titleW = nw;
			fit = topbar::fit(W, theme::margin, lay.titleRight, (float)titleW, (float)subW);
		}
	}
	titlePt = ui.t.fitPt(Font::Bold, titlePt, title, fit.titleMaxW);
	std::string t = ui.t.ellipsize(Font::Bold, titlePt, title, (int)fit.titleMaxW);
	x += ui.t.draw(Font::Bold, titlePt, t, x, h / 2 - ui.t.lineHeight(Font::Bold, titlePt) / 2.0f - 1, theme::text);
	if (fit.showSubtitle) {
		x += topbar::kTitleGap;
		ui.t.drawIn(Font::Medium, textsize::pt(Role::Body), subtitle, {x, 0, lay.titleRight - x, h - 2}, theme::textMuted);
	}

	std::optional<TopBarAction> activated;
	for (int i = 0; i < topbar::kCount; i++) {
		if (!lay.visible[i]) continue;
		const topbar::Box &slot = lay.rect[i], sq = topbar::square(slot), hit = topbar::hit(slot);
		// The D-pad sees the slot; the square is what is drawn (and what the focus ring goes around).
		if (squareButton(ui, makeId(kTopBarIds[i]), toRect(slot), toRect(hit), toRect(sq), kTopBarIcons[i], buttons->b[i]))
			activated = (TopBarAction)i;
	}
	for (int i = 0; i < topbar::kCount; i++)
		if (lay.visible[i] && buttons->b[i].badge) drawSquareBadge(ui, toRect(topbar::square(lay.rect[i])), *buttons->b[i].badge);
	return activated;
}

void drawBottomBar(Ui& ui) {
	float W = (float)ui.g.width(), H = (float)ui.g.height();
	float y = H - theme::bottomBarH;
	ui.g.gradientV({0, y - 8, W, 8}, Color{0, 40, 80, 0}, Color{0, 40, 80, 14});
	ui.g.gradientV({0, y, W, (float)theme::bottomBarH}, Color{241, 245, 248}, theme::bar);
	ui.g.fillRect({0, y, W, 1}, theme::barLine);
	ui.g.fillRect({0, y + 1, W, 1}, theme::white);
}

bool backButton(Ui& ui, std::string_view label) {
	float H = (float)ui.g.height();
	Rect r{theme::margin, H - theme::bottomBarH + 12, kBackButtonW, 40};
	ui.silenceNextActivation(); // the screen it leaves for plays Back (App::pop), as B does
	bool clicked = pillButton(ui, makeId("bottom:back"), r, label.empty() ? tr("button.back") : label, {.icon = Icon::ChevronLeft, .fontSize = textsize::pt(Role::Control)});
	return clicked || ui.pressed(BTN_BACK);
}

void toggleSwitch(Ui& ui, Rect track, bool on, bool enabled, float t, std::string_view named, float labelW) {
	using namespace settingsrows;
	const float k = std::clamp(t, 0.0f, 1.0f);
	const theme::Gloss& gloss = !enabled ? theme::glossDisabled : (k > 0.5f ? theme::glossPrimary : theme::glossSwitchOff);
	ui.g.glossyRoundRect(track, track.h / 2, gloss, 0.0f);
	const float pad = (track.h - kKnob) / 2;
	const Rect knob{track.x + pad + k * (track.w - kKnob - 2 * pad), track.y + pad, kKnob, kKnob};
	ui.g.softShadow(knob, kKnob / 2, 0.7f);
	ui.g.circle(knob.cx(), knob.cy(), kKnob / 2, enabled ? theme::white : Color{246, 248, 250});
	const std::string_view label = !named.empty() ? named : tr(on ? "switch.on" : "switch.off");
	const Color c = !enabled ? theme::muted : on ? theme::accentDark : theme::textMuted;
	ui.t.drawIn(Font::Bold, labelPt(), label, {track.right() + kSwitchLabelGap, track.y, (labelW > 0 ? labelW : kSwitchLabelW) + 4, track.h}, c);
}

namespace {
// The wrapped / cut text of the rows, kept so a steady frame allocates nothing for it. Keyed on font size, width and text; cleared when it grows
// past 64 entries (a Settings screen has a dozen rows), so it is bounded. Two maps: a reference into one is never invalidated by a miss in the other.
template <class V, class Make>
const V& cachedText(std::unordered_map<std::string, V>& cache, int size, int width, const std::string& text, Make make) {
	std::string key = std::to_string(size) + ':' + std::to_string(width) + ':' + text;
	auto it = cache.find(key);
	if (it != cache.end()) return it->second;
	if (cache.size() >= 64) cache.clear();
	return cache.emplace(std::move(key), make()).first->second;
}
// A Stepper's - value + or a Cycler's < choice >. The - and + are bars, so no font is involved; an end a Stepper has reached is greyed.
// No Settings row has either kind today (the player draws its own): kept, with settingRow's handling of them, for Increments 7 and 19.
void drawStepControl(Ui& ui, Id id, const Rect& card, const settingsrows::SettingRow& row, bool enabled) {
	using namespace settingsrows;
	const StepRects s = stepRects(card, row.kind, row.labelW);
	const int v = row.value ? row.value() : 0;
	const bool stepper = row.kind == Kind::Stepper;
	auto over = [&](const Rect& r, bool live) {
		return live && ui.focused(id) && ui.pointerMode() && ui.in.pointerValid && r.contains(ui.in.px, ui.in.py);
	};
	auto button = [&](const Rect& r, bool live, Icon chevron, bool plus) {
		if (stepper) {
			stepButton(ui, r, plus, live, over(r, live));
			return;
		}
		if (over(r, live)) ui.g.glossyRoundRect(r, 10, theme::glossNormal, 1.0f);
		ui.g.icon(chevron, {r.cx() - 9, r.cy() - 9, 18, 18}, live ? theme::accentDark : theme::muted);
	};
	button(s.dec, enabled && (!stepper || v > row.minValue), Icon::ChevronLeft, false);
	button(s.inc, enabled && (!stepper || v < row.maxValue), Icon::ChevronRight, true);
	const Color text = enabled ? theme::text : theme::muted;
	if (stepper) ui.t.drawIn(Font::Bold, labelPt(), std::to_string(v), s.value, text, Align::Center);
	else if (v >= 0 && v < (int)row.options.size()) ui.t.drawIn(Font::Bold, labelPt(), row.options[(size_t)v], s.value, text, Align::Center);
}
} // namespace

void stepButton(Ui& ui, Rect r, bool plus, bool live, bool over) {
	ui.g.glossyRoundRect(r, 10, !live ? theme::glossDisabled : theme::glossNormal, over ? 1.0f : 0.0f);
	const Color c = live ? theme::accentDark : theme::muted;
	ui.g.fillRoundRect({r.cx() - 7, r.cy() - 1.5f, 14, 3}, 1.5f, c);
	if (plus) ui.g.fillRoundRect({r.cx() - 1.5f, r.cy() - 7, 3, 14}, 1.5f, c);
}

void volumeRow(Ui& ui, Id id, const player::VolumeRects& r, const settingsrows::SettingRow& model, int& drag, int self, bool blipOnDrag) {
	const bool enabled = model.isEnabled();
	ui.silenceNextActivation(); // the sound is the change's, not the press's
	const bool clicked = ui.item(id, r.card);
	const bool pointing = ui.pointerMode() && ui.in.pointerValid;
	if (drag == self && (!enabled || !ui.onTop())) drag = -1;
	if (enabled) {
		int delta = 0;
		if (clicked && pointing) {
			if (r.minus.contains(ui.in.px, ui.in.py)) delta = -1;
			else if (r.plus.contains(ui.in.px, ui.in.py)) delta = 1;
			else if (player::sliderHit(r).contains(ui.in.px, ui.in.py)) drag = self;
		}
		if (ui.focused(id) && (ui.unhandledNav() & BTN_LEFT)) delta = -1;
		if (ui.focused(id) && (ui.unhandledNav() & BTN_RIGHT)) delta = 1;
		if (delta && model.adjust(delta)) audio::play(audio::Sfx::Select);
		if (drag == self) {
			if (ui.in.pointerValid && model.adjust(player::sliderValueAt(r.track, ui.in.px) - model.value()) && blipOnDrag) audio::play(audio::Sfx::Select);
			if (!(ui.in.held & BTN_CONFIRM)) drag = -1; // released (a quick click still set the value)
		}
	} else if (clicked) {
		audio::play(audio::Sfx::Error);
	}

	drawCard(ui, r.card, ui.hover(id), 16, id);
	const int v = model.value ? model.value() : 0;
	ui.g.icon(Icon::Speaker, r.icon, enabled ? theme::iconBlue : theme::muted);
	ui.t.drawIn(Font::Bold, textsize::pt(Role::Body), model.title, r.label, enabled ? theme::text : theme::muted);
	const float cx = player::thumbCentre(r.track, v);
	ui.g.fillRoundRect(r.track, r.track.h / 2, theme::border);
	if (enabled && cx > r.track.x) ui.g.fillRoundRect({r.track.x, r.track.y, cx - r.track.x, r.track.h}, r.track.h / 2, theme::accent);
	const Rect thumb{cx - player::kThumbW / 2, r.track.cy() - player::kThumbH / 2, player::kThumbW, player::kThumbH};
	ui.g.softShadow(thumb, 5, 0.7f);
	ui.g.glossyRoundRect(thumb, 5, !enabled ? theme::glossDisabled : theme::glossPrimary, drag == self ? 1.0f : 0.0f);
	auto over = [&](const Rect& b) { return ui.focused(id) && pointing && b.contains(ui.in.px, ui.in.py); };
	stepButton(ui, r.minus, false, enabled && v > model.minValue, enabled && over(r.minus));
	stepButton(ui, r.plus, true, enabled && v < model.maxValue, enabled && over(r.plus));
	ui.t.drawIn(Font::Bold, textsize::pt(Role::Item), std::to_string(v), r.value, enabled ? theme::text : theme::muted, Align::Center);
}

int settingRowSubtitleLines(Ui& ui, const settingsrows::SettingRow& row, float rowW) {
	using namespace settingsrows;
	const std::string sub = row.subtitleText();
	if (sub.empty() || row.subtitleIsOneLine()) return 1;
	const int sw = (int)textWidth(rowW, row.kind, row.labelW) - (int)(row.isWarning() ? kWarnIcon + kWarnIconGap : 0.0f);
	static std::unordered_map<std::string, int> cache;
	const auto lines = [&](const std::string& s) {
		return cachedText(cache, subtitlePt(), sw, s, [&] { return std::min(3, (int)ui.t.wrap(Font::Medium, subtitlePt(), s, sw, 0).size()); });
	};
	int most = lines(sub);
	// The row keeps the height of its longest subtitle, so it does not jump when the subtitle changes under the pointer.
	for (const std::string& other : row.otherSubtitles) most = std::max(most, lines(other));
	return most;
}

bool settingRowHasGlyphs(const settingsrows::SettingRow& row) {
	return glyphtext::hasMarks(row.subtitleText()) ||
	       std::any_of(row.otherSubtitles.begin(), row.otherSubtitles.end(), [](const std::string& s) { return glyphtext::hasMarks(s); });
}

float settingRowGlyphRoom(Ui& ui, const settingsrows::SettingRow& row, float rowW) {
	using namespace settingsrows;
	static std::unordered_map<std::string, float> cache;
	const auto room = [&](const std::string& s) {
		if (!glyphtext::hasMarks(s)) return 0.0f;
		const int sw = (int)textWidth(rowW, row.kind, row.labelW) - (int)(row.isWarning() ? kWarnIcon + kWarnIconGap : 0.0f);
		const bool oneLine = row.subtitleIsOneLine();
		// The key's first number holds the size, the line limit and whether the subtitle is cut to one line.
		return cachedText(cache, subtitlePt() * 16 + row.subtitleLines * 2 + (oneLine ? 1 : 0), sw, s, [&] {
			const auto lines = oneLine ? std::vector<std::string>{s} : ui.t.wrap(Font::Medium, subtitlePt(), s, sw, row.subtitleLines);
			float px = 0;
			for (const std::string& l : lines) px += 2.0f * (float)ui.t.bleed(Font::Medium, subtitlePt(), l);
			return px;
		});
	};
	float most = room(row.subtitleText());
	for (const std::string& other : row.otherSubtitles) most = std::max(most, room(other));
	return most;
}

bool settingRow(Ui& ui, Id id, Rect r, const settingsrows::SettingRow& row, std::optional<Rect> view) {
	using namespace settingsrows;
	const bool enabled = row.isEnabled();
	const bool adjusts = row.kind == Kind::Stepper || row.kind == Kind::Cycler; // unused by Settings today; kept for Increments 7 and 19
	// Disabled: the error sound replaces the select click. A Stepper or Cycler clicks only when its value changes.
	if (!enabled || adjusts || row.ownPressSound) ui.silenceNextActivation();
	Rect hit = r;
	if (view) {
		const float t = std::max(r.y, view->y), b = std::min(r.y + r.h, view->y + view->h);
		const float l = std::max(r.x, view->x), rr = std::min(r.x + r.w, view->x + view->w);
		hit = {l, t, std::max(0.0f, rr - l), std::max(0.0f, b - t)};
		if (hit.w <= 0 || hit.h <= 0) { ui.item(id, r, Rect{0, 0, 0, 0}); return false; } // out of view: only the D-pad reaches it
	}
	const bool clicked = ui.item(id, r, hit);
	if (adjusts && enabled) { // before drawing, so the new value shows in this frame
		int delta = 0;
		if (clicked) delta = ui.pointerMode() ? clickDelta(row, r, ui.in.px, ui.in.py) : row.kind == Kind::Cycler ? 1 : 0;
		if (ui.focused(id) && (ui.unhandledNav() & BTN_LEFT)) delta = -1;
		if (ui.focused(id) && (ui.unhandledNav() & BTN_RIGHT)) delta = 1;
		if (delta && row.adjust(delta)) audio::play(audio::Sfx::Select); // the sound effects row: heard at its new volume
	}
	const float hov = ui.hover(id);
	drawCard(ui, r, hov, 16, id, view);
	const Rect g = r.inset(-2.5f * hov);

	// Icon: flat blue with the Home tiles' faint drop shadow, ~32 px in a 44 px slot.
	const Rect slot{g.x + kPadL, g.cy() - kIconSlot / 2, kIconSlot, kIconSlot};
	const Rect ir{slot.cx() - 16, slot.cy() - 16, 32, 32};
	ui.g.icon(row.icon, ir.offset(0, 1), Color{0, 60, 100, 46});
	ui.g.icon(row.icon, ir, theme::iconBlue);

	// Text: widths come from the card at rest (r), not from g, which grows under the pointer (see pillButton).
	const float tx = slot.right() + kIconGap;
	const int tw = (int)textWidth(r.w, row.kind, row.labelW);
	static std::unordered_map<std::string, std::string> titleCache;
	static std::unordered_map<std::string, std::vector<std::string>> lineCache, oneLineCache;
	const int tPt = ui.t.fitPt(Font::Bold, titlePt(), row.title, (float)tw);
	const std::string& title = cachedText(titleCache, tPt, tw, row.title, [&] { return ui.t.ellipsize(Font::Bold, tPt, row.title, tw); });
	const std::string sub = row.subtitleText();
	const bool warning = row.isWarning();
	const float indent = warning ? kWarnIcon + kWarnIconGap : 0.0f;
	const int sw = tw - (int)indent;
	static const std::vector<std::string> noLines;
	const int sPt = row.subtitleIsOneLine() ? ui.t.fitPt(Font::Medium, subtitlePt(), sub, (float)sw) : subtitlePt();
	const std::vector<std::string>& lines = sub.empty() ? noLines
		: row.subtitleIsOneLine()
			? cachedText(oneLineCache, sPt, sw, sub, [&] { return std::vector<std::string>{ui.t.ellipsize(Font::Medium, sPt, sub, sw)}; })
			: cachedText(lineCache, sPt * 8 + row.subtitleLines, sw, sub, [&] { return ui.t.wrap(Font::Medium, sPt, sub, sw, row.subtitleLines); });
	const float titleH = (float)ui.t.lineHeight(Font::Bold, tPt), subH = (float)ui.t.lineHeight(Font::Medium, sPt);
	float glyphRoom = 0; // the lines with a tall button glyph are taller (M5 H6b)
	for (const std::string& ln : lines) glyphRoom += 2.0f * (float)ui.t.bleed(Font::Medium, sPt, ln);
	const float block = titleH + (lines.empty() ? 0.0f : 2.0f + subH * (float)lines.size() + glyphRoom);
	float y = std::round(g.cy() - block / 2);
	ui.t.draw(Font::Bold, tPt, title, tx, y, enabled ? theme::text : theme::muted);
	y += titleH + 2;
	if (warning && !lines.empty()) ui.g.icon(Icon::Warning, {tx, y + (subH - kWarnIcon) / 2, kWarnIcon, kWarnIcon}, theme::warn);
	for (const std::string& ln : lines) {
		const float b = (float)ui.t.bleed(Font::Medium, sPt, ln);
		ui.t.draw(Font::Medium, sPt, ln, tx + indent, y + b, warning ? theme::warn : theme::textMuted);
		y += subH + 2 * b;
	}

	// Trailing control.
	if (row.kind == Kind::Switch) {
		const bool on = row.isOn();
		const float t = ui.ease(makeId("settingrow:knob", id), on ? 1.0f : 0.0f);
		const float lw = row.labelW > 0 ? row.labelW : kSwitchLabelW;
		const float w = kSwitchW + kSwitchLabelGap + lw;
		toggleSwitch(ui, {g.right() - kPadR - w, g.cy() - kSwitchH / 2, kSwitchW, kSwitchH}, on, enabled, t, row.switchLabel ? row.switchLabel() : "", row.labelW);
	} else if (adjusts) {
		drawStepControl(ui, id, g, row, enabled);
	} else {
		ui.g.icon(Icon::ChevronRight, {g.right() - kPadR - kChevron, g.cy() - kChevron / 2, kChevron, kChevron}, theme::accentDark);
	}

	if (clicked && !enabled) audio::play(audio::Sfx::Error);
	return clicked && enabled && !adjusts;
}
