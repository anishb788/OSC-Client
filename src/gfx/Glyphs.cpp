// SPDX-License-Identifier: GPL-3.0-or-later
#include "gfx/Glyphs.h"

#include <SDL_image.h>

#include <algorithm>
#include <cmath>

#include "core/Log.h"

// Embedded by src/assets.S.
#define GLYPH_ASSET(name) extern const unsigned char name[], name##_end[]
extern "C" {
GLYPH_ASSET(asset_glyph_a);
GLYPH_ASSET(asset_glyph_plus);
GLYPH_ASSET(asset_glyph_minus);
GLYPH_ASSET(asset_glyph_one);
GLYPH_ASSET(asset_glyph_two);
GLYPH_ASSET(asset_glyph_home);
GLYPH_ASSET(asset_glyph_dpad);
GLYPH_ASSET(asset_cursor_point);
GLYPH_ASSET(asset_cursor_point_shadow);
GLYPH_ASSET(asset_cursor_b);
GLYPH_ASSET(asset_cursor_b_shadow);
}
#undef GLYPH_ASSET

namespace glyphs {
namespace {

// The faces of the cursor pack's hand and B button, in their own px (glyph_test checks them against the images).
constexpr int kHandW = 37, kHandH = 52, kBW = 36, kBH = 50;
// The pack draws a shadow this far right of and below its image (Gfx::cursor does the same).
constexpr int kShadowDx = 1, kShadowDy = 2;

SDL_Surface* blank(int w, int h) {
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
	if (s) SDL_FillRect(s, nullptr, SDL_MapRGBA(s->format, 0, 0, 0, 0));
	return s;
}

SDL_Surface* decode(const unsigned char* begin, const unsigned char* end) {
	SDL_Surface* raw = IMG_Load_RW(SDL_RWFromConstMem(begin, (int)(end - begin)), 1);
	if (!raw) {
		LOG("Glyph image: %s", IMG_GetError());
		return nullptr;
	}
	SDL_Surface* s = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
	SDL_FreeSurface(raw);
	return s;
}

Uint8* pixel(SDL_Surface* s, int x, int y) { return (Uint8*)s->pixels + y * s->pitch + x * 4; }

// The box of the pixels with at least this alpha (empty if there are none).
SDL_Rect alphaBox(SDL_Surface* s, int least) {
	int x0 = s->w, y0 = s->h, x1 = 0, y1 = 0;
	for (int y = 0; y < s->h; y++)
		for (int x = 0; x < s->w; x++)
			if (pixel(s, x, y)[3] >= least) {
				x0 = std::min(x0, x);
				y0 = std::min(y0, y);
				x1 = std::max(x1, x + 1);
				y1 = std::max(y1, y + 1);
			}
	if (x1 <= x0) return {0, 0, 0, 0};
	return {x0, y0, x1 - x0, y1 - y0};
}

// The box of the half-opaque-or-more pixels: a button's face.
SDL_Rect opaqueBox(SDL_Surface* s) { return alphaBox(s, 200); }

// The pack's image over its shadow, cut to the image's opaque part and the whole of the shifted shadow; `face` is where that opaque
// part ends up.
SDL_Surface* underlaid(SDL_Surface* image, SDL_Surface* shadow, SDL_Rect& face) {
	const SDL_Rect box = opaqueBox(image);
	if (!box.w) return nullptr;
	SDL_Rect all = box; // in the image's px
	if (shadow) {
		SDL_Rect cast = alphaBox(shadow, 1);
		cast.x += kShadowDx;
		cast.y += kShadowDy;
		if (cast.w) SDL_UnionRect(&box, &cast, &all);
	}
	SDL_Surface* out = blank(all.w, all.h);
	if (!out) return nullptr;
	for (int y = 0; y < out->h; y++)
		for (int x = 0; x < out->w; x++) {
			float c[3] = {0, 0, 0}, a = 0; // premultiplied
			auto over = [&](SDL_Surface* s, int sx, int sy) {
				if (!s || sx < 0 || sy < 0 || sx >= s->w || sy >= s->h) return;
				const Uint8* p = pixel(s, sx, sy);
				const float pa = (float)p[3] / 255.0f;
				for (int k = 0; k < 3; k++) c[k] = (float)p[k] * pa + c[k] * (1 - pa);
				a = pa + a * (1 - pa);
			};
			over(shadow, all.x + x - kShadowDx, all.y + y - kShadowDy);
			over(image, all.x + x, all.y + y);
			if (a <= 0) continue;
			Uint8* d = pixel(out, x, y);
			for (int k = 0; k < 3; k++) d[k] = (Uint8)std::lround(c[k] / a);
			d[3] = (Uint8)std::lround(a * 255);
		}
	face = {box.x - all.x, box.y - all.y, box.w, box.h};
	return out;
}

int faceHeight(Button button, int textPt) { return (int)std::lround((float)textHeight(textPt) * kSize[(int)button]); }

} // namespace

int textHeight(int textPt) { return 2 * (int)std::lround((float)textPt * 0.75f); }

const char* glyphName(ControllerFamily, Button button) {
	switch (button) {
	case Button::Point: return "Point";
	case Button::A: return "A";
	case Button::B: return "B";
	case Button::Plus: return "+";
	case Button::Minus: return "-";
	case Button::One: return "1";
	case Button::Two: return "2";
	case Button::Home: return "HOME";
	case Button::DPad: return "D-pad";
	}
	return "";
}

Extent extent(ControllerFamily, Button button, int textPt) {
	const int h = faceHeight(button, textPt);
	if (button == Button::Point) return {(int)std::lround((float)h * kHandW / kHandH) + 1, h};
	if (button == Button::B) return {(int)std::lround((float)h * kBW / kBH) + 1, h};
	return {h + (int)std::lround((float)h * 0.08f), h};
}

bool Art::load() {
	clear();
	bool ok = true;
	const struct { Button b; const unsigned char *begin, *end; } own[] = {
		{Button::A, asset_glyph_a, asset_glyph_a_end},             {Button::Plus, asset_glyph_plus, asset_glyph_plus_end},
		{Button::Minus, asset_glyph_minus, asset_glyph_minus_end}, {Button::One, asset_glyph_one, asset_glyph_one_end},
		{Button::Two, asset_glyph_two, asset_glyph_two_end},       {Button::Home, asset_glyph_home, asset_glyph_home_end},
		{Button::DPad, asset_glyph_dpad, asset_glyph_dpad_end},
	};
	for (const auto& o : own) {
		Master& m = masters_[(int)o.b];
		m.img = decode(o.begin, o.end);
		// The face is the opaque part (tools/make_glyphs.py leaves the shadow around it half clear).
		if (m.img) m.face = opaqueBox(m.img);
		if (!m.face.h) {
			LOG("Glyph %s: the picture did not load", glyphName(ControllerFamily::WiiRemote, o.b));
			ok = false;
		}
	}
	const struct { Button b; const unsigned char *begin, *end, *shadow, *shadowEnd; } pack[] = {
		{Button::Point, asset_cursor_point, asset_cursor_point_end, asset_cursor_point_shadow, asset_cursor_point_shadow_end},
		{Button::B, asset_cursor_b, asset_cursor_b_end, asset_cursor_b_shadow, asset_cursor_b_shadow_end},
	};
	for (const auto& p : pack) {
		Master& m = masters_[(int)p.b];
		SDL_Surface* image = decode(p.begin, p.end);
		SDL_Surface* shadow = decode(p.shadow, p.shadowEnd);
		if (image) m.img = underlaid(image, shadow, m.face);
		if (!m.img) {
			LOG("Glyph %s: the picture did not load", glyphName(ControllerFamily::WiiRemote, p.b));
			ok = false;
		}
		SDL_FreeSurface(image);
		SDL_FreeSurface(shadow);
	}
	return ok;
}

void Art::clear() {
	for (Master& m : masters_) {
		SDL_FreeSurface(m.img);
		m = {};
	}
}

Picture Art::rasterize(ControllerFamily, Button button, int textPt, float sx) const {
	const Master& m = masters_[(int)button];
	Picture out;
	if (!m.img || !m.face.h) return out;
	const float scale = (float)faceHeight(button, textPt) / (float)m.face.h, scaleX = scale * sx; // output px per source px
	out.faceX = (int)std::ceil((float)m.face.x * scaleX - 0.001f);
	out.faceY = (int)std::ceil((float)m.face.y * scale - 0.001f);
	const int w = out.faceX + (int)std::ceil((float)(m.img->w - m.face.x) * scaleX - 0.001f);
	const int h = out.faceY + (int)std::ceil((float)(m.img->h - m.face.y) * scale - 0.001f);
	out.surface = blank(w, h);
	if (!out.surface) return out;
	// Each output pixel is the average of the source area it covers, weighted by how much of each source pixel is in it.
	for (int py = 0; py < h; py++) {
		const float y0 = (float)m.face.y + (float)(py - out.faceY) / scale, y1 = y0 + 1 / scale;
		for (int px = 0; px < w; px++) {
			const float x0 = (float)m.face.x + (float)(px - out.faceX) / scaleX, x1 = x0 + 1 / scaleX;
			float c[3] = {0, 0, 0}, a = 0; // premultiplied
			for (int y = std::max(0, (int)std::floor(y0)); y < std::min(m.img->h, (int)std::ceil(y1)); y++) {
				const float wy = std::min(y1, (float)y + 1) - std::max(y0, (float)y);
				for (int x = std::max(0, (int)std::floor(x0)); x < std::min(m.img->w, (int)std::ceil(x1)); x++) {
					const Uint8* p = pixel(m.img, x, y);
					const float pa = (float)p[3] * wy * (std::min(x1, (float)x + 1) - std::max(x0, (float)x));
					if (pa <= 0) continue;
					for (int k = 0; k < 3; k++) c[k] += (float)p[k] * pa;
					a += pa;
				}
			}
			if (a <= 0) continue;
			Uint8* d = pixel(out.surface, px, py);
			for (int k = 0; k < 3; k++) d[k] = (Uint8)std::min(255L, std::lround(c[k] / a));
			d[3] = (Uint8)std::min(255L, std::lround(a * scale * scaleX));
		}
	}
	return out;
}

} // namespace glyphs
