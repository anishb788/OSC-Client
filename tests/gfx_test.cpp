// Pixel tests for the rounded-rect helpers behind every button (Gfx::glossyRoundRect, fillRoundRect,
// gradientRoundRect), the row icons and the hand cursor. Draws into an SDL software renderer, so it runs headless on the host; the 16:9 squeeze of the
// Wii (sx = 640 / 854) is tested through Gfx::attachForTest.
#include <SDL.h>
#include <SDL_image.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>

#include "gfx/Gfx.h"
#include "gfx/Theme.h"

static int failures = 0;
#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

namespace {
constexpr int kW = 320, kH = 160;
constexpr Color kBg{255, 0, 255};

struct Canvas {
	SDL_Surface* s = nullptr;
	SDL_Renderer* r = nullptr;
	Gfx g;
	explicit Canvas(float sx) {
		s = SDL_CreateRGBSurfaceWithFormat(0, kW, kH, 32, SDL_PIXELFORMAT_RGBA32);
		r = SDL_CreateSoftwareRenderer(s);
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		g.attachForTest(r, kW, kH, sx);
		clear();
	}
	~Canvas() {
		g.shutdown(); // frees the cached corner masks and the renderer
		SDL_FreeSurface(s);
	}
	void clear() {
		SDL_SetRenderDrawColor(r, kBg.r, kBg.g, kBg.b, 255);
		SDL_RenderClear(r);
	}
	Color at(int x, int y) const {
		Uint8 c[4];
		SDL_GetRGBA(((const Uint32*)((const Uint8*)s->pixels + y * s->pitch))[x], s->format, &c[0], &c[1], &c[2], &c[3]);
		return {c[0], c[1], c[2]};
	}
	bool bg(int x, int y) const { Color c = at(x, y); return c.r == kBg.r && c.g == kBg.g && c.b == kBg.b; }
	static bool same(Color a, Color b) { return std::abs(a.r - b.r) <= 2 && std::abs(a.g - b.g) <= 2 && std::abs(a.b - b.b) <= 2; }

	// Pixels outside [x0, x1) x [y0, y1) that were drawn on.
	int strays(int x0, int y0, int x1, int y1) const {
		int n = 0;
		for (int y = 0; y < kH; y++)
			for (int x = 0; x < kW; x++)
				if ((x < x0 || x >= x1 || y < y0 || y >= y1) && !bg(x, y)) n++;
		return n;
	}
	// Length of the run of `c` starting at (x, y) and stepping by (dx, dy).
	int run(int x, int y, int dx, int dy, Color c) const {
		int n = 0;
		while (x >= 0 && x < kW && y >= 0 && y < kH && same(at(x, y), c)) { n++; x += dx; y += dy; }
		return n;
	}
};

// Output-pixel bounds of a layout rect, as Gfx snaps them.
struct Px { int x0, y0, x1, y1; };
Px snapped(Rect rc, float sx) {
	return {(int)std::lround(rc.x * sx), (int)std::lround(rc.y), (int)std::lround(rc.right() * sx),
	        (int)std::lround(rc.bottom())};
}

// The outline must be equally thick on the left and right (and top and bottom) wherever the rect lands, including
// fractional positions such as the 2 px hover growth or the 16:9 squeeze.
void testOutlineSymmetry(float sx) {
	const theme::Gloss* presets[] = {&theme::glossNormal, &theme::glossPrimary, &theme::glossSelected,
	                                 &theme::glossDestructive};
	const float offsets[] = {0.0f, 0.25f, 0.5f, 0.75f, 0.3f};
	for (const theme::Gloss* gl : presets) {
		for (float off : offsets) {
			for (float hover : {0.0f, 1.0f}) {
				Canvas c(sx);
				Rect rc{40 + off, 30 + off, 150 + off, 46 + off};
				c.g.glossyRoundRect(rc, 8, *gl, hover);
				Px p = snapped(rc, sx);
				Color border = hover > 0 ? (gl->outlineToWhite ? lerp(gl->border, Color{255, 255, 255}, 0.5f)
				                                               : lerp(gl->border, theme::accent, 1.0f))
				                         : gl->border;
				int midY = (p.y0 + p.y1) / 2, midX = (p.x0 + p.x1) / 2;
				int left = c.run(p.x0, midY, 1, 0, border), right = c.run(p.x1 - 1, midY, -1, 0, border);
				int top = c.run(midX, p.y0, 0, 1, border), bottom = c.run(midX, p.y1 - 1, 0, -1, border);
				int wantY = (int)std::lround(1.5f + 1.5f * hover);
				int wantX = std::max(1, (int)std::lround((1.5f + 1.5f * hover) * sx));
				if (left != right || left != wantX || top != wantY || bottom != wantY)
					std::printf("  sx=%.2f off=%.2f hover=%.0f: left %d right %d top %d bottom %d (want %d / %d)\n", sx,
					            off, hover, left, right, top, bottom, wantX, wantY);
				CHECK(left == right);
				CHECK(left == wantX);
				CHECK(top == wantY && bottom == wantY);
				CHECK(c.strays(p.x0, p.y0, p.x1, p.y1) == 0);
			}
		}
	}
}

// Capsules: a radius above h / 2 is clamped, nothing spills outside the rect, and the two ends mirror each other.
void testCapsuleClamp(float sx) {
	for (float radius : {19.0f, 30.0f, 999.0f}) {
		Canvas c(sx);
		Rect rc{30.5f, 40, 120, 38};
		c.g.glossyRoundRect(rc, radius, theme::glossPrimary, 0.5f);
		Px p = snapped(rc, sx);
		CHECK(c.strays(p.x0, p.y0, p.x1, p.y1) == 0);
		// The corners are transparent: the first pixel of the top row is background on both ends.
		CHECK(c.bg(p.x0, p.y0) && c.bg(p.x1 - 1, p.y0));
		for (int y = p.y0; y < p.y1; y++) {
			int l = 0, r = 0;
			while (p.x0 + l < p.x1 && c.bg(p.x0 + l, y)) l++;
			while (p.x1 - 1 - r >= p.x0 && c.bg(p.x1 - 1 - r, y)) r++;
			if (std::abs(l - r) > 1) std::printf("  sx=%.2f radius=%.0f row %d: left gap %d right gap %d\n", sx, radius, y, l, r);
			CHECK(std::abs(l - r) <= 1);
		}
	}
}

// Degenerate rects must not crash or draw anywhere they shouldn't.
void testTinyRects(float sx) {
	const Rect rects[] = {{50, 50, 0, 0}, {50, 50, 0, 20}, {50, 50, 20, 0}, {50, 50, -5, 10}, {50, 50, 1, 1},
	                      {50, 50, 2, 2}, {50, 50, 3, 3}, {50.5f, 50.5f, 4.2f, 3.7f}, {50, 50, 6, 6}};
	for (const Rect& rc : rects) {
		for (float radius : {0.0f, 1.0f, 8.0f, -3.0f}) {
			Canvas c(sx);
			c.g.glossyRoundRect(rc, radius, theme::glossNormal, 1.0f);
			c.g.fillRoundRect(rc, radius, Color{0, 0, 0});
			const Gfx::GradStop st[2] = {{0, Color{0, 0, 0}}, {1, Color{255, 255, 255}}};
			c.g.gradientRoundRect(rc, radius, st, 2);
			if (rc.w <= 0 || rc.h <= 0) {
				CHECK(c.strays(kW, kH, kW, kH) == 0); // nothing at all
			} else {
				Px p = snapped(rc, sx);
				CHECK(c.strays(p.x0, p.y0, p.x1, p.y1) == 0);
			}
		}
	}
}

// fillRoundRect and gradientRoundRect round the same rect the same way, so a body drawn over its own shape covers
// it exactly (the glossy body relies on this to sit evenly inside the outline).
void testFillMatchesGradient(float sx) {
	for (float radius : {6.0f, 10.5f, 23.0f}) {
		Canvas a(sx), b(sx);
		Rect rc{20.4f, 20.6f, 90.3f, 46.2f};
		a.g.fillRoundRect(rc, radius, Color{0, 0, 0});
		const Gfx::GradStop st[2] = {{0, Color{0, 0, 0}}, {1, Color{0, 0, 0}}};
		b.g.gradientRoundRect(rc, radius, st, 2);
		Px p = snapped(rc, sx);
		CHECK(a.strays(p.x0, p.y0, p.x1, p.y1) == 0 && b.strays(p.x0, p.y0, p.x1, p.y1) == 0);
		// The straight middle rows match exactly; the corners differ only by the mask's anti-aliasing.
		int midY = (p.y0 + p.y1) / 2;
		for (int x = 0; x < kW; x++) CHECK(a.bg(x, midY) == b.bg(x, midY));
	}
}
} // namespace

// The Settings row icons (Help, Heart) have a mask: drawing one leaves ink, but not a solid square.
void testRowIcons(float sx) {
	for (Icon ic : {Icon::Help, Icon::Heart, Icon::Storage, Icon::Checksum, Icon::Deprecated, Icon::Console}) {
		Canvas c(sx);
		c.g.icon(ic, {100, 50, 48, 48}, theme::white);
		int ink = 0;
		for (int y = 0; y < kH; y++)
			for (int x = 0; x < kW; x++)
				if (!c.bg(x, y)) ink++;
		CHECK(ink > 200);
		CHECK(ink < 48 * 48);
	}
}

// M4 Increment 17 (code review L1): clips that don't overlap leave nothing to draw in, not everything.
void testNestedClip(float sx) {
	Canvas c(sx);
	const auto fill = [&] { c.g.fillRect({0, 0, kW / sx, kH}, Color{0, 0, 0}); };
	c.g.pushClip({10, 10, 50, 50});
	c.g.pushClip({100, 100, 40, 40}); // apart from the first
	fill();
	CHECK(c.strays(0, 0, 0, 0) == 0);
	c.g.pushClip({0, 0, 200, 150}); // inside an empty clip: still empty
	fill();
	CHECK(c.strays(0, 0, 0, 0) == 0);
	c.g.popClip();
	c.g.popClip();
	fill(); // the outer clip is back
	CHECK(!c.bg((int)(20 * sx), 20) && c.strays((int)std::lround(10 * sx), 10, (int)std::lround(10 * sx) + (int)std::lround(50 * sx), 60) == 0);
	c.g.popClip();
	c.clear();
	c.g.pushClip({20, 20, -5, 30}); // a negative size is nothing too
	fill();
	CHECK(c.strays(0, 0, 0, 0) == 0);
	c.g.popClip();
	c.g.pushClip({20, 20, 40, 40});
	c.g.pushClip({60, 20, 40, 40}); // only touching
	fill();
	CHECK(c.strays(0, 0, 0, 0) == 0);
	c.g.popClip();
	c.g.popClip();
}

// M4 Increments 17 and 18: Gfx::mod moves what is drawn by whole output pixels and nothing else (the glossy button, which snaps twice
// inside, is moved once), and at alpha 0 nothing shows.
void testDrawMod(float sx) {
	const Rect r{30, 30, 120, 40};
	const auto paint = [&](Canvas& c) {
		c.g.softShadow(r, 20, 1.0f);
		c.g.glossyRoundRect(r, 20, theme::glossPrimary, 0.5f);
		c.g.roundRectBorder({30, 80, 120, 30}, 12, 2, theme::border, theme::card);
		c.g.icon(Icon::Check, {40, 85, 20, 20}, theme::ok);
		c.g.gradientV({160, 30, 40, 40}, theme::accent, theme::accentDark);
		c.g.fillRect({160, 80, 40, 20}, theme::warn);
	};
	Canvas at(sx), moved(sx), faint(sx);
	paint(at);
	moved.g.mod = {24, 7, 1};
	paint(moved);
	const int ox = (int)std::lround(24 * sx), oy = 7;
	int differ = 0;
	for (int y = 0; y < kH - oy; y++)
		for (int x = 0; x < kW - ox; x++)
			if (!Canvas::same(at.at(x, y), moved.at(x + ox, y + oy))) differ++;
	CHECK(differ <= 2); // a pixel on a slanted triangle edge may round the other way; a part moved twice or not at all differs in hundreds
	faint.g.mod = {0, 0, 0};
	paint(faint);
	CHECK(faint.strays(0, 0, 0, 0) == 0);
}

// The moving focus ring is an outline: nothing inside it is touched.
void testRing(float sx) {
	Canvas c(sx);
	const Rect r{40, 30, 160, 60};
	c.g.roundRectRing(r, 16, 3, Color{0, 0, 0});
	const int mx = (int)std::lround(r.cx() * sx);
	CHECK(!c.bg(mx, 31) && !c.bg(mx, 88) && c.bg(mx, 60) && c.bg(mx, 36) && c.bg(mx, 25));
	CHECK(c.strays((int)std::lround(r.x * sx) - 1, 29, (int)std::lround(r.right() * sx) + 1, 91) == 0);
}

// M5 H7a: the cursors (assets/cursors). The centre of each 96x96 image is the hotspot; the images are drawn at their own size (squeezed across on the
// Wii's 16:9), the B button only while scrolling, and drawing makes no texture.
struct Png {
	SDL_Surface* s;
	explicit Png(const char* name) {
		SDL_Surface* raw = IMG_Load((std::string("assets/cursors/") + name + ".png").c_str());
		s = raw ? SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0) : nullptr;
		SDL_FreeSurface(raw);
	}
	~Png() { SDL_FreeSurface(s); }
	const Uint8* at(int x, int y) const { return (const Uint8*)s->pixels + y * s->pitch + x * 4; }
};

// How many of the image's opaque pixels do not show on the canvas where a hotspot at (px, py) puts them.
int misses(const Canvas& c, const Png& img, int px, int py, int& opaque) {
	int n = 0;
	opaque = 0;
	for (int y = 0; y < img.s->h; y++)
		for (int x = 0; x < img.s->w; x++) {
			const Uint8* p = img.at(x, y);
			if (p[3] != 255) continue;
			opaque++;
			if (!Canvas::same(c.at(px + x - 48, py + y - 48), Color{p[0], p[1], p[2]})) n++;
		}
	return n;
}

void testHandCursor(float sx) {
	const float px = 100, py = 50;
	const Png point("generic_point"), button("generic_b-button");
	CHECK(point.s && button.s && point.s->w == 96 && point.s->h == 96 && button.s->w == 96 && button.s->h == 96);
	if (!point.s || !button.s) return;
	Canvas open(sx), scroll(sx);
	for (Canvas* c : {&open, &scroll}) {
		c->g.loadCursors();
		CHECK(c->g.cursorTextures() == 4);
		c->g.cursor(px, py, c == &scroll);
		c->g.cursor(px, py, c == &scroll);
		CHECK(c->g.cursorTextures() == 4 && c->g.masksCreated() == 0);
	}
	if (sx == 1.0f) {
		// 1:1, the centre on the pointer.
		int n = 0;
		CHECK(misses(open, point, (int)px, (int)py, n) == 0 && n > 200);
		CHECK(misses(scroll, button, (int)px, (int)py, n) == 0 && n > 200);
		CHECK(misses(open, button, (int)px, (int)py, n) > 50 && misses(scroll, point, (int)px, (int)py, n) > 50);
	}
	// Squeezed or not: the drawing starts as far above the pointer as the image's ink starts above its centre, and the fingertip is over the pointer.
	for (const auto& [c, img] : {std::pair<const Canvas*, const Png*>{&open, &point}, {&scroll, &button}}) {
		int inkTop = 96, inkLeft = 96;
		for (int y = 0; y < 96; y++)
			for (int x = 0; x < 96; x++)
				if (img->at(x, y)[3] > 64) { inkTop = std::min(inkTop, y); inkLeft = std::min(inkLeft, x); }
		int top = kH, left = kW;
		for (int y = 0; y < kH; y++)
			for (int x = 0; x < kW; x++)
				if (!c->bg(x, y)) { top = std::min(top, y); left = std::min(left, x); }
		CHECK(std::abs(top - ((int)py + inkTop - 48)) <= 1);
		CHECK(std::abs(left - (int)std::lround((px + (float)inkLeft - 48) * sx)) <= 1);
		// The shadow: on the first row under the image's own ink only the shadow can draw (nothing filters downward).
		int inkEnd = 0;
		for (int y = 0; y < 96; y++)
			for (int x = 0; x < 96; x++)
				if (img->at(x, y)[3] > 0) inkEnd = std::max(inkEnd, y + 1);
		int shaded = 0;
		for (int x = 0; x < kW; x++)
			if (!c->bg(x, (int)py + inkEnd - 48)) shaded++;
		CHECK(shaded > 5);
	}
	CHECK(!open.bg((int)std::lround(px * sx), (int)py));
}

// M5 H7b: the hand turns about its fingertip with the Remote's roll; upright it is the 1:1 copy, and the B button never turns.
int differing(const Canvas& a, const Canvas& b) {
	int n = 0;
	for (int y = 0; y < kH; y++)
		for (int x = 0; x < kW; x++) {
			const Color p = a.at(x, y), q = b.at(x, y);
			if (p.r != q.r || p.g != q.g || p.b != q.b) n++;
		}
	return n;
}

void testTiltedCursor(float sx) {
	const float px = 100, py = 60;
	Canvas plain(sx), zero(sx), upright(sx), button(sx), turned(sx);
	for (Canvas* c : {&plain, &zero, &upright, &button, &turned}) c->g.loadCursors();
	plain.g.cursor(px, py);
	zero.g.cursor(px, py, false, 0.0f);
	CHECK(differing(plain, zero) == 0);
	upright.g.cursor(px, py, true);
	button.g.cursor(px, py, true, 90.0f);
	CHECK(differing(upright, button) == 0);
	turned.g.cursor(px, py, false, 90.0f);
	CHECK(differing(plain, turned) > 100);
	CHECK(turned.g.cursorTextures() == 4 && turned.g.masksCreated() == 0);
	// Turned 90 degrees clockwise the image's pixel (x, y) shows (47 - y) right of the fingertip and (x - 48) below it, squeezed across.
	const Png point("generic_point");
	if (!point.s) return;
	int opaque = 0, missed = 0;
	for (int y = 0; y < 96; y++)
		for (int x = 0; x < 96; x++) {
			// Only pixels inside a flat opaque patch, so that the filtering at its edges does not count.
			const Uint8* p = point.at(x, y);
			bool flat = p[3] == 255;
			for (int j = -1; flat && j <= 1; j++)
				for (int i = -1; flat && i <= 1; i++) {
					const Uint8* n = point.at(std::min(95, std::max(0, x + i)), std::min(95, std::max(0, y + j)));
					flat = n[3] == 255 && Canvas::same(Color{n[0], n[1], n[2]}, Color{p[0], p[1], p[2]});
				}
			if (!flat) continue;
			opaque++;
			const int tx = (int)std::floor((px + 47.5f - (float)y) * sx), ty = (int)py + x - 48;
			if (!Canvas::same(turned.at(tx, ty), Color{p[0], p[1], p[2]})) missed++;
		}
	CHECK(opaque > 50 && missed == 0);
	// The drawn fingertip stays put: the pixels right about the hotspot show the image at every angle.
	for (const float deg : {30.0f, -30.0f, 90.0f, -90.0f, 180.0f}) {
		Canvas c(sx);
		c.g.loadCursors();
		c.g.cursor(px, py, false, deg);
		CHECK(!c.bg((int)std::lround(px * sx), (int)py));
		// Both layers are drawn turned: with the shadow, more than the image's own pixels are covered.
		int covered = 0, own = 0;
		for (int y = 0; y < kH; y++)
			for (int x = 0; x < kW; x++)
				if (!c.bg(x, y)) covered++;
		for (int y = 0; y < 96; y++)
			for (int x = 0; x < 96; x++)
				if (point.at(x, y)[3] > 128) own++;
		CHECK(covered > (int)((float)own * sx) + 20);
	}
}

// M5 H7a: a cursor image that failed to load leaves something to point with: the B button becomes the hand, and without the hand a dot.
void testCursorFallback(float sx) {
	const float px = 100, py = 50;
	const int hx = (int)std::lround(px * sx), hy = (int)py;
	Canvas open(sx), noButton(sx), none(sx);
	for (Canvas* c : {&open, &noButton, &none}) c->g.loadCursors();
	noButton.g.dropCursorForTest(1);
	open.g.cursor(px, py);
	noButton.g.cursor(px, py, true);
	int differ = 0;
	for (int y = 0; y < kH; y++)
		for (int x = 0; x < kW; x++)
			if (!Canvas::same(open.at(x, y), noButton.at(x, y))) differ++;
	CHECK(differ == 0);
	none.g.dropCursorForTest(0);
	none.g.dropCursorForTest(1);
	for (const bool scrolling : {false, true}) {
		none.clear();
		none.g.cursor(px, py, scrolling);
		CHECK(Canvas::same(none.at(hx, hy), theme::white) && !none.bg(hx, hy - 7) && !none.bg(hx, hy + 6));
		CHECK(none.strays(hx - 9, hy - 9, hx + 9, hy + 9) == 0);
	}
}

// M5 H7a: the B scroll arrow: a dark stroke with a white rim from tail to tip with the barbs behind the tip, in layout px (squeezed with the rest), no texture.
void testArrow(float sx) {
	const auto px = [sx](float x) { return (int)std::lround(x * sx); };
	for (const float way : {1.0f, -1.0f}) {
		Canvas c(sx);
		const float x0 = 100, x1 = x0 + way * 60, y = 80;
		c.g.arrow(x0, y, x1, y);
		CHECK(Canvas::same(c.at(px(x0 + way * 20), (int)y), theme::text));
		CHECK(Canvas::same(c.at(px(x0 + way * 20), (int)y - 4), theme::white) && Canvas::same(c.at(px(x0 + way * 20), (int)y + 2), theme::white));
		CHECK(c.bg(px(x0 + way * 20), (int)y - 6) && c.bg(px(x0 + way * 20), (int)y + 6));
		// The barbs: 11 px long at 40 degrees, so ink above and below near the tip, nothing beyond the rim past it.
		CHECK(Canvas::same(c.at(px(x1 - way * 6), (int)y - 5), theme::text) && Canvas::same(c.at(px(x1 - way * 6), (int)y + 5), theme::text));
		CHECK(c.bg(px(x1 + way * 7), (int)y) && c.bg(px(x0 - way * 7), (int)y));
		CHECK(c.g.masksCreated() == 0);
	}
	Canvas down(sx);
	down.g.arrow(100, 40, 100, 100);
	CHECK(Canvas::same(down.at(px(100), 60), theme::text) && down.bg(px(92), 60) && down.bg(px(108), 60));
}

// M5 H6a: a glyph lands with its face on the box, on either squeeze, moves and fades with `mod`, and its texture is made once.
void testGlyph(float sx) {
	constexpr auto kRemote = glyphs::ControllerFamily::WiiRemote;
	constexpr auto kHome = glyphs::Button::Home;
	Canvas c(sx);
	CHECK(!c.g.glyph(kRemote, kHome, 13, 40, 40)); // not loaded: says so and draws nothing
	CHECK(c.g.glyphTextures() == 0 && c.strays(0, 0, 0, 0) == 0);
	c.g.loadGlyphs();
	const glyphs::Extent e = glyphs::extent(kRemote, kHome, 13);
	for (int i = 0; i < 2; i++) CHECK(c.g.glyph(kRemote, kHome, 13, 40, 40));
	CHECK(c.g.glyphTextures() == 1);
	const int x0 = (int)std::lround(40 * sx), w = (int)std::lround((float)e.h * sx); // HOME's face is square
	CHECK(!c.bg(x0 + w / 2, 40 + e.h / 2) && !c.bg(x0 + w / 2, 41));
	CHECK(c.strays(x0 - 2, 38, x0 + w + 5, 40 + e.h + 5) == 0);

	// Every solid pixel of the picture is where the face's position puts it.
	glyphs::Art art;
	CHECK(art.load());
	const glyphs::Picture p = art.rasterize(kRemote, kHome, 13, sx);
	CHECK(p.surface != nullptr);
	if (!p.surface) return;
	CHECK(p.faceX > 0 && p.faceY > 0); // or leaving them out of the draw would not show
	// Pixels that differ from the picture drawn with its face's top left at (fx, fy) at this opacity.
	auto misplaced = [&](int fx, int fy, float opacity) {
		int solid = 0, wrong = 0;
		for (int y = 0; y < p.surface->h; y++)
			for (int x = 0; x < p.surface->w; x++) {
				const Uint8* s = (const Uint8*)p.surface->pixels + y * p.surface->pitch + x * 4;
				if (s[3] != 255) continue;
				solid++;
				auto mix = [&](int over, int under) { return (Uint8)std::lround((float)over * opacity + (float)under * (1 - opacity)); };
				const Color want{mix(s[0], kBg.r), mix(s[1], kBg.g), mix(s[2], kBg.b)};
				if (!Canvas::same(c.at(fx - p.faceX + x, fy - p.faceY + y), want)) wrong++;
			}
		return solid ? wrong : -1;
	};
	CHECK(misplaced(x0, 40, 1.0f) == 0);

	c.clear();
	c.g.mod = {30, 10, 0.5f};
	CHECK(c.g.glyph(kRemote, kHome, 13, 40, 40));
	c.g.mod = {};
	CHECK(misplaced(x0 + (int)std::lround(30 * sx), 50, 0.5f) == 0);
	SDL_FreeSurface(p.surface);
}

int main() {
	setenv("SDL_VIDEODRIVER", "dummy", 0);
	if (SDL_Init(SDL_INIT_VIDEO) != 0) {
		std::printf("SDL_Init: %s\n", SDL_GetError());
		return 1;
	}
	for (float sx : {1.0f, 640.0f / 854.0f}) {
		testOutlineSymmetry(sx);
		testCapsuleClamp(sx);
		testTinyRects(sx);
		testFillMatchesGradient(sx);
		testRowIcons(sx);
		testNestedClip(sx);
		testDrawMod(sx);
		testRing(sx);
		testHandCursor(sx);
		testTiltedCursor(sx);
		testCursorFallback(sx);
		testArrow(sx);
		testGlyph(sx);
	}
	SDL_Quit();
	if (failures) {
		std::printf("gfx_test: %d failure(s)\n", failures);
		return 1;
	}
	std::printf("gfx_test: all passed\n");
	return 0;
}
