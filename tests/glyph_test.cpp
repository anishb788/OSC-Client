// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H6a: the button glyphs' names, boxes and pictures, from the embedded images (surfaces only, no window or renderer).
#include "gfx/Glyphs.h"
#include "gfx/TextSize.h"

#include <SDL_image.h>

#include <cmath>
#include <cstring>
#include <initializer_list>

#include "Check.h"

extern "C" const unsigned char asset_cursor_b[], asset_cursor_b_end[], asset_cursor_b_shadow[], asset_cursor_b_shadow_end[];

using glyphs::Button;
using glyphs::ControllerFamily;

namespace {
constexpr ControllerFamily kRemote = ControllerFamily::WiiRemote;

Uint8 alpha(const SDL_Surface* s, int x, int y) { return ((const Uint8*)s->pixels)[y * s->pitch + x * 4 + 3]; }

SDL_Surface* decode(const unsigned char* begin, const unsigned char* end) {
	SDL_Surface* raw = IMG_Load_RW(SDL_RWFromConstMem(begin, (int)(end - begin)), 1);
	SDL_Surface* s = raw ? SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0) : nullptr;
	SDL_FreeSurface(raw);
	return s;
}

// No pixel of the B button's shadow, drawn (1, 2) right of and below the image, is cut off the glyph's picture.
void testShadowKept(const glyphs::Art& art) {
	SDL_Surface* image = decode(asset_cursor_b, asset_cursor_b_end);
	SDL_Surface* shadow = decode(asset_cursor_b_shadow, asset_cursor_b_shadow_end);
	const SDL_Surface* m = art.master(Button::B);
	CHECK(image && shadow && m);
	if (image && shadow && m) {
		// The image's opaque top left, which the face is at.
		int left = image->w, top = image->h;
		for (int y = 0; y < image->h; y++)
			for (int x = 0; x < image->w; x++)
				if (alpha(image, x, y) >= 200) {
					if (x < left) left = x;
					if (y < top) top = y;
				}
		const SDL_Rect face = art.face(Button::B);
		int cast = 0, lost = 0, lastX = 0, lastY = 0;
		for (int y = 0; y < shadow->h; y++)
			for (int x = 0; x < shadow->w; x++) {
				if (!alpha(shadow, x, y)) continue;
				cast++;
				const int ix = x + 1, iy = y + 2, mx = ix - left + face.x, my = iy - top + face.y; // image px, then picture px
				if (ix > lastX) lastX = ix;
				if (iy > lastY) lastY = iy;
				if (mx < 0 || my < 0 || mx >= m->w || my >= m->h || alpha(m, mx, my) + 1 < alpha(shadow, x, y)) lost++;
			}
		CHECK(cast > 0 && lost == 0);
		// The picture reaches the shadow's last column and row.
		CHECK(m->w == lastX - left + face.x + 1 && m->h == lastY - top + face.y + 1);
	}
	SDL_FreeSurface(image);
	SDL_FreeSurface(shadow);
}
} // namespace

int main() {
	CHECK(std::strcmp(glyphs::glyphName(kRemote, Button::DPad), "D-pad") == 0);
	CHECK(std::strcmp(glyphs::glyphName(kRemote, Button::Home), "HOME") == 0);

	// The boxes are fixed per glyph and size, before anything is loaded: {w, h} in the order of Button.
	const struct { int pt, base; glyphs::Extent box[glyphs::kButtons]; } sizes[] = {
		{13, 20, {{15, 20}, {27, 25}, {15, 20}, {17, 16}, {17, 16}, {22, 20}, {22, 20}, {17, 16}, {27, 25}}},
		{14, 22, {{17, 22}, {30, 28}, {17, 22}, {19, 18}, {19, 18}, {24, 22}, {24, 22}, {19, 18}, {30, 28}}},
		{16, 24, {{18, 24}, {32, 30}, {18, 24}, {21, 19}, {21, 19}, {26, 24}, {26, 24}, {21, 19}, {32, 30}}},
		{17, 26, {{20, 26}, {36, 33}, {20, 26}, {23, 21}, {23, 21}, {28, 26}, {28, 26}, {23, 21}, {36, 33}}},
	};
	for (const auto& k : sizes) {
		CHECK(glyphs::textHeight(k.pt) == k.base);
		auto h = [&](Button b) { return glyphs::extent(kRemote, b, k.pt).h; };
		for (int i = 0; i < glyphs::kButtons; i++) {
			const glyphs::Extent e = glyphs::extent(kRemote, (Button)i, k.pt);
			CHECK(e.w == k.box[i].w && e.h == k.box[i].h);
		}
		// A and the D-pad over 1 and 2 over +, - and HOME.
		CHECK(h(Button::A) == h(Button::DPad) && h(Button::A) > h(Button::One));
		CHECK(h(Button::One) == h(Button::Two) && h(Button::One) > h(Button::Plus));
		CHECK(h(Button::Plus) == h(Button::Minus) && h(Button::Plus) == h(Button::Home));
		CHECK(h(Button::Point) == h(Button::One) && h(Button::B) == h(Button::One));
	}
	CHECK(textsize::basePt(textsize::Role::Caption) == 13 && textsize::basePt(textsize::Role::Hint) == 14);

	glyphs::Art art;
	CHECK(art.rasterize(kRemote, Button::A, 13).surface == nullptr); // nothing loaded yet
	CHECK(art.load());
	CHECK(art.face(Button::Point).w == 37 && art.face(Button::Point).h == 52);
	CHECK(art.face(Button::B).w == 36 && art.face(Button::B).h == 50);
	for (int i = 0; i < glyphs::kButtons; i++) {
		const Button b = (Button)i;
		CHECK(glyphs::glyphName(kRemote, b)[0] != 0);
		if (b != Button::Point && b != Button::B) CHECK(std::abs(art.face(b).w - art.face(b).h) <= 1); // the owner's buttons are square
		// No picture is scaled up, even at the largest text a glyph sits in today (body text, Large: 18 pt).
		CHECK(art.face(b).h >= glyphs::extent(kRemote, b, 18).h);
		for (int pt : {13, 14, 16, 17})
			for (float sx : {1.0f, 640.0f / 854}) {
				const glyphs::Extent e = glyphs::extent(kRemote, b, pt);
				const glyphs::Picture p = art.rasterize(kRemote, b, pt, sx);
				CHECK(p.surface != nullptr);
				if (!p.surface) continue;
				// The picture holds the face and the shadow around it, not much more than the box.
				CHECK(p.surface->h >= e.h && p.surface->h <= p.faceY + e.h + e.h / 4);
				CHECK(p.surface->w >= (int)((float)(e.w - 3) * sx) && p.surface->w <= p.faceX + (int)std::lround((float)e.w * sx) + e.h / 4);
				// The middle of the face is solid.
				CHECK(alpha(p.surface, p.surface->w / 2 - 1, p.faceY + e.h / 2) > 200);
				SDL_FreeSurface(p.surface);
			}
	}
	testShadowKept(art);
	art.clear();
	CHECK(art.face(Button::A).w == 0 && art.master(Button::A) == nullptr);
	return checkReport("glyph_test");
}
