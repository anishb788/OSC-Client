#include "gfx/Gfx.h"

#include <SDL_image.h>

#include <cmath>

#include "core/Diag.h"
#include "core/Log.h"
#include "core/Tilt.h"
#include "core/Version.h"
#include "gfx/Theme.h"

// Embedded by src/assets.S.
extern "C" {
extern const unsigned char asset_cursor_point[], asset_cursor_point_end[], asset_cursor_point_shadow[], asset_cursor_point_shadow_end[];
extern const unsigned char asset_cursor_b[], asset_cursor_b_end[], asset_cursor_b_shadow[], asset_cursor_b_shadow_end[];
}

namespace {

struct V2 { float x, y; };

float segDist(float px, float py, V2 a, V2 b) {
	float ex = b.x - a.x, ey = b.y - a.y, wx = px - a.x, wy = py - a.y;
	float t = std::clamp((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0f, 1.0f);
	float dx = wx - ex * t, dy = wy - ey * t;
	return std::sqrt(dx * dx + dy * dy);
}

// Signed distance to a polygon (Inigo Quilez), negative inside.
float polyDist(float px, float py, const V2* v, int n) {
	float d = 1e9f, s = 1.0f;
	for (int i = 0, j = n - 1; i < n; j = i, i++) {
		d = std::min(d, segDist(px, py, v[i], v[j]));
		float ex = v[j].x - v[i].x, ey = v[j].y - v[i].y, wx = px - v[i].x, wy = py - v[i].y;
		bool c1 = py >= v[i].y, c2 = py < v[j].y, c3 = ex * wy > ey * wx;
		if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) s = -s;
	}
	return s * d;
}

// Signed distance to a rounded box (centre, half sizes, corner radius), negative inside.
float boxDist(float px, float py, float cx, float cy, float hx, float hy, float r) {
	float qx = std::fabs(px - cx) - hx + r, qy = std::fabs(py - cy) - hy + r;
	return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

} // namespace

bool Gfx::init(bool widescreen, int pcWindowScale) {
	W = widescreen ? 854 : 640;
	H = 480;

	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
#ifdef __wii__
	(void)pcWindowScale;
	win = SDL_CreateWindow(kAppName, 0, 0, 640, 480, 0);
#else
	win = SDL_CreateWindow(kAppName, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
	                       W * pcWindowScale, H * pcWindowScale, SDL_WINDOW_RESIZABLE);
#endif
	if (!win) { LOG("SDL_CreateWindow: %s", SDL_GetError()); return false; }

	r = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
	const bool fellBack = !r; // no renderer with vsync
	if (!r) r = SDL_CreateRenderer(win, -1, 0);
	if (!r) { LOG("SDL_CreateRenderer: %s", SDL_GetError()); return false; }

	SDL_RendererInfo info;
	SDL_GetRendererInfo(r, &info);
	// After the fallback the frames are capped whatever the renderer's flags claim: the cap only ever delays a frame shorter than 1/60 s.
	vsync_ = !fellBack && (info.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
	LOG("Renderer: %s, layout %dx%d, vsync %s", info.name, W, H, vsync_ ? "on" : "off (frames capped at 60 a second)");

#ifdef __wii__
	// The Wii always outputs 640x480; in 16:9 the TV stretches it horizontally,
	// so lay out at 854 wide and squeeze. Done by hand in map(): the GX renderer
	// does not support non-uniform SDL_RenderSetScale.
	sx = 640.0f / W;
#else
	SDL_RenderSetLogicalSize(r, W, H);
#endif
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
	SDL_ShowCursor(SDL_DISABLE);

	loadCursors();
	loadGlyphs();

	// Background: vertical gradient with faint horizontal pinstripes, baked once.
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_RGBA32);
	for (int y = 0; y < H; y++) {
		Color c = lerp(theme::bgTop, theme::bgBottom, (float)y / H);
		if (y % 4 < 2) c = lerp(c, theme::stripe.withAlpha(1), theme::stripe.a / 255.0f);
		Uint32 px = SDL_MapRGBA(s->format, c.r, c.g, c.b, 255);
		Uint32* row = (Uint32*)((Uint8*)s->pixels + y * s->pitch);
		for (int x = 0; x < W; x++) row[x] = px;
	}
	bgTex = SDL_CreateTextureFromSurface(r, s);
	SDL_FreeSurface(s);
	return true;
}

void Gfx::shutdown() {
	for (auto& [k, t] : circles) SDL_DestroyTexture(t);
	for (auto& [k, t] : icons) SDL_DestroyTexture(t);
	for (auto& [k, g] : glyphs_)
		if (g.tex) SDL_DestroyTexture(g.tex);
	circles.clear();
	icons.clear();
	glyphs_.clear();
	glyphArt_.clear();
	for (auto& shape : cursors)
		for (Cursor& c : shape) {
			if (c.tex) SDL_DestroyTexture(c.tex);
			c = {};
		}
	if (bgTex) SDL_DestroyTexture(bgTex);
	bgTex = nullptr;
	if (r) SDL_DestroyRenderer(r);
	if (win) SDL_DestroyWindow(win);
	r = nullptr;
	win = nullptr;
}

void Gfx::beginFrame() {
	SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
	SDL_RenderClear(r);
}

void Gfx::endFrame() {
	if (!vsync_) {
		const double ms = (double)(SDL_GetPerformanceCounter() - lastPresent_) * 1000.0 / (double)SDL_GetPerformanceFrequency();
		if (const uint32_t wait = diag::paceDelayMs(ms)) SDL_Delay(wait);
		lastPresent_ = SDL_GetPerformanceCounter();
	}
	SDL_RenderPresent(r);
}

void Gfx::loadGlyphs() {
	if (!glyphArt_.load()) LOG("Glyphs: not every picture loaded");
	std::erase_if(glyphs_, [](const auto& e) { return e.second.tex == nullptr; }); // new pictures: the failures are tried again
}

const Gfx::GlyphTex* Gfx::glyphTexture(glyphs::ControllerFamily family, glyphs::Button button, int textPt) {
	const int key = ((int)family * glyphs::kButtons + (int)button) * 1000 + textPt;
	auto it = glyphs_.find(key);
	if (it == glyphs_.end()) {
		// A failure is kept too (a null texture): it is not tried again on every measure and draw, and text writes the button's name every time.
		GlyphTex made{nullptr, 0, 0, 0, 0};
		const glyphs::Picture p = glyphArt_.rasterize(family, button, textPt, sx);
		if (p.surface) {
			made = {SDL_CreateTextureFromSurface(r, p.surface), p.surface->w, p.surface->h, p.faceX, p.faceY};
			SDL_FreeSurface(p.surface);
		}
		if (made.tex) SDL_SetTextureBlendMode(made.tex, SDL_BLENDMODE_BLEND);
		else LOG("Glyph %s at %d pt: no texture (%s); its name is written instead", glyphs::glyphName(family, button), textPt, SDL_GetError());
		it = glyphs_.emplace(key, made).first;
	}
	return it->second.tex ? &it->second : nullptr;
}

void Gfx::copyGlyph(const GlyphTex& g, float x, float y, int ox, int oy, Uint8 alpha) {
	SDL_SetTextureAlphaMod(g.tex, alpha);
	// Already at output size: copied 1:1 on whole pixels.
	const SDL_Rect dst{(int)std::lround(x * sx) + ox - g.faceX, (int)std::lround(y) + oy - g.faceY, g.w, g.h};
	SDL_RenderCopy(r, g.tex, nullptr, &dst);
}

bool Gfx::glyph(glyphs::ControllerFamily family, glyphs::Button button, int textPt, float x, float y) {
	const GlyphTex* g = glyphTexture(family, button, textPt);
	if (g) copyGlyph(*g, x, y, offX(), offY(), faded({255, 255, 255}).a);
	return g != nullptr;
}

bool Gfx::hasGlyph(glyphs::ControllerFamily family, glyphs::Button button, int textPt) { return glyphTexture(family, button, textPt) != nullptr; }

void Gfx::paintGlyph(glyphs::ControllerFamily family, glyphs::Button button, int textPt, float x, float y, float dx, float dy, Uint8 alpha) {
	if (const GlyphTex* g = glyphTexture(family, button, textPt)) copyGlyph(*g, x, y, (int)std::lround(dx * sx), (int)std::lround(dy), alpha);
}

void Gfx::background() { drawTexture(bgTex, {0, 0, (float)W, (float)H}); }

void Gfx::fillRect(Rect rc, Color c) {
	c = faded(c);
	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
	SDL_FRect f = map(rc);
	SDL_RenderFillRectF(r, &f);
}

void Gfx::gradientV(Rect rc, Color top, Color bottom) {
	top = faded(top);
	bottom = faded(bottom);
	const SDL_FRect f = map(rc);
	SDL_Vertex v[4] = {
		{{f.x, f.y}, {top.r, top.g, top.b, top.a}, {0, 0}},
		{{f.x + f.w, f.y}, {top.r, top.g, top.b, top.a}, {0, 0}},
		{{f.x + f.w, f.y + f.h}, {bottom.r, bottom.g, bottom.b, bottom.a}, {0, 0}},
		{{f.x, f.y + f.h}, {bottom.r, bottom.g, bottom.b, bottom.a}, {0, 0}},
	};
	const int idx[6] = {0, 1, 2, 0, 2, 3};
	SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

SDL_Texture* Gfx::maskTexture(int w, int h, const std::function<float(float, float)>& sdf) {
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
	if (!s) return nullptr;
	for (int y = 0; y < h; y++) {
		Uint32* row = (Uint32*)((Uint8*)s->pixels + y * s->pitch);
		for (int x = 0; x < w; x++) {
			float a = std::clamp(0.5f - sdf(x + 0.5f, y + 0.5f), 0.0f, 1.0f);
			row[x] = SDL_MapRGBA(s->format, 255, 255, 255, (Uint8)(a * 255 + 0.5f));
		}
	}
	SDL_Texture* t = SDL_CreateTextureFromSurface(r, s);
	masks++;
	SDL_FreeSurface(s);
	if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
	return t;
}

SDL_Texture* Gfx::circleTexture(int radius) {
	auto it = circles.find(radius);
	if (it != circles.end()) return it->second;
	float rr = (float)radius;
	SDL_Texture* t = maskTexture(radius * 2, radius * 2, [rr](float x, float y) {
		return std::sqrt((x - rr) * (x - rr) + (y - rr) * (y - rr)) - rr;
	});
	circles[radius] = t;
	return t;
}

void Gfx::prewarmCircles(int maxRadius) {
	for (int i = 1; i <= maxRadius; i++) circleTexture(i);
}

void Gfx::drawTexture(SDL_Texture* tex, Rect dst, Color tint, const SDL_Rect* src) {
	if (!tex) return;
	tint = faded(tint);
	SDL_SetTextureColorMod(tex, tint.r, tint.g, tint.b);
	SDL_SetTextureAlphaMod(tex, tint.a);
	SDL_FRect d = map(dst);
	SDL_RenderCopyF(r, tex, src, &d);
}

// Rounded-rect geometry in output pixels, shared by fillRoundRect and gradientRoundRect so a body drawn over an outline
// rounds exactly like the outline does: edges snapped with lround, the radius clamped to half the size and rounded
// to whole pixels (horizontally after the squeeze).
Gfx::Snapped Gfx::snap(Rect rc, float radius) const {
	Snapped g;
	const int ox = offX(), oy = offY();
	g.x0 = (int)std::lround(rc.x * sx) + ox;
	g.x1 = (int)std::lround(rc.right() * sx) + ox;
	g.y0 = (int)std::lround(rc.y) + oy;
	g.y1 = (int)std::lround(rc.bottom()) + oy;
	g.rad = (int)std::lround(std::max(0.0f, std::min({radius, rc.w / 2.0f, rc.h / 2.0f})));
	g.rx = std::min((int)std::lround(g.rad * sx), (g.x1 - g.x0) / 2);
	g.ry = std::min(g.rad, (g.y1 - g.y0) / 2);
	return g;
}

void Gfx::fillRoundRect(Rect rc, float radius, Color c) {
	if (rc.w <= 0 || rc.h <= 0) return;
	// Work in output pixels, snapped, so the pieces meet without seams.
	const Snapped g = snap(rc, radius);
	const int x0 = g.x0, x1 = g.x1, y0 = g.y0, y1 = g.y1, rx = g.rx, ry = g.ry, rad = g.rad;
	if (x1 <= x0 || y1 <= y0) return;
	c = faded(c);
	if (rad <= 0 || rx <= 0 || ry <= 0) {
		SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
		SDL_Rect all{x0, y0, x1 - x0, y1 - y0};
		SDL_RenderFillRect(r, &all);
		return;
	}

	SDL_Texture* t = circleTexture(rad);
	SDL_SetTextureColorMod(t, c.r, c.g, c.b);
	SDL_SetTextureAlphaMod(t, c.a);
	// Corners are quadrants of the circle texture; the rest is three rects that do not overlap.
	SDL_Rect src[4] = {{0, 0, rad, rad}, {rad, 0, rad, rad}, {0, rad, rad, rad}, {rad, rad, rad, rad}};
	SDL_Rect dst[4] = {{x0, y0, rx, ry}, {x1 - rx, y0, rx, ry}, {x0, y1 - ry, rx, ry}, {x1 - rx, y1 - ry, rx, ry}};
	for (int i = 0; i < 4; i++) SDL_RenderCopy(r, t, &src[i], &dst[i]);

	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
	SDL_Rect mid{x0 + rx, y0, x1 - x0 - 2 * rx, y1 - y0};
	SDL_Rect left{x0, y0 + ry, rx, y1 - y0 - 2 * ry};
	SDL_Rect right{x1 - rx, y0 + ry, rx, y1 - y0 - 2 * ry};
	if (mid.w > 0) SDL_RenderFillRect(r, &mid);
	if (left.h > 0) { SDL_RenderFillRect(r, &left); SDL_RenderFillRect(r, &right); }
}

void Gfx::gradientRoundRect(Rect rc, float radius, const GradStop* stops, int n) {
	if (rc.w <= 0 || rc.h <= 0 || n < 2) return;
	// Work in output pixels like fillRoundRect.
	const Snapped g = snap(rc, radius);
	const float x0 = (float)g.x0, x1 = (float)g.x1, y0 = (float)g.y0, y1 = (float)g.y1;
	const float h = y1 - y0;
	if (x1 <= x0 || h <= 0) return;
	const float rx = (float)g.rx, ry = (float)g.ry;

	auto colourAt = [&](float t) {
		for (int i = 1; i < n; i++)
			if (t <= stops[i].t && stops[i].t > stops[i - 1].t)
				return lerp(stops[i - 1].c, stops[i].c, (t - stops[i - 1].t) / (stops[i].t - stops[i - 1].t));
		return stops[n - 1].c;
	};
	// Horizontal inset of the outline at height y (0 in the straight middle part).
	auto insetAt = [&](float y) {
		float d = std::min(y - y0, y1 - y);
		if (d >= ry || ry <= 0) return 0.0f;
		float k = (ry - d) / ry;
		return rx * (1.0f - std::sqrt(std::max(0.0f, 1.0f - k * k)));
	};

	constexpr int kMaxArc = 8, kMaxRows = 2 * (kMaxArc + 1) + 8;
	// Arc steps by size: a 10 px corner needs 4, a 22 px capsule end 8 (fewer triangles on the Wii and in software).
	const int kArc = std::clamp((int)std::ceil(ry / 3.0f), 2, kMaxArc);
	struct Row { float y; Color c; };
	Row rows[kMaxRows];
	int nr = 0;
	auto stopNear = [&](float y) {
		for (int i = 0; i < n; i++) if (std::fabs(y0 + stops[i].t * h - y) < 0.01f) return true;
		return false;
	};
	for (int i = 0; i <= kArc && nr < kMaxRows - 1; i++) {
		float a = 1.5707963f * i / kArc, d = ry * (1.0f - std::cos(a));
		for (float y : {y0 + d, y1 - d}) {
			if (stopNear(y) || nr >= kMaxRows) continue;
			rows[nr++] = {y, colourAt((y - y0) / h)};
		}
	}
	for (int i = 0; i < n && nr < kMaxRows; i++) rows[nr++] = {y0 + stops[i].t * h, stops[i].c};
	// Stable insertion sort by y (stop rows with equal y keep their order).
	for (int i = 1; i < nr; i++) {
		Row k = rows[i];
		int j = i - 1;
		while (j >= 0 && rows[j].y > k.y) { rows[j + 1] = rows[j]; j--; }
		rows[j + 1] = k;
	}

	SDL_Vertex v[kMaxRows * 2];
	int idx[kMaxRows * 6];
	int ni = 0;
	for (int i = 0; i < nr; i++) {
		float in = insetAt(rows[i].y);
		const Color f = faded(rows[i].c);
		SDL_Color c{f.r, f.g, f.b, f.a};
		v[2 * i] = {{x0 + in, rows[i].y}, c, {0, 0}};
		v[2 * i + 1] = {{x1 - in, rows[i].y}, c, {0, 0}};
		if (i > 0 && rows[i].y > rows[i - 1].y) {
			int a = 2 * (i - 1), b = 2 * i;
			const int q[6] = {a, a + 1, b + 1, a, b + 1, b};
			for (int k : q) idx[ni++] = k;
		}
	}
	if (ni > 0) SDL_RenderGeometry(r, nullptr, v, nr * 2, idx, ni);
}

void Gfx::glossyRoundRect(Rect rc, float radius, const theme::Gloss& gl, float hover) {
	if (rc.w <= 0 || rc.h <= 0) return;
	// Snap the outer rect to output pixels and use a whole-pixel outline on every side (horizontally after the 16:9
	// squeeze), so the outline is equally thick all round instead of 2 px on one side and 1 px on the other.
	const Snapped o = snap(rc, radius);
	if (o.x1 <= o.x0 || o.y1 <= o.y0) return;
	const float bw = 1.5f + 1.5f * hover;
	const int ny = std::max(1, (int)std::lround(bw)), nx = std::max(1, (int)std::lround(bw * sx));
	// Back to layout coordinates without the mod's offset: the calls below snap again and add it again.
	auto layout = [this](int x0, int y0, int x1, int y1) {
		return Rect{(x0 - offX()) / sx, (float)(y0 - offY()), (x1 - x0) / sx, (float)(y1 - y0)};
	};
	const Rect outer = layout(o.x0, o.y0, o.x1, o.y1);
	Color border = gl.outlineToWhite ? lerp(gl.border, Color{255, 255, 255}, 0.5f * hover) : lerp(gl.border, theme::accent, hover);
	fillRoundRect(outer, (float)o.rad, border);

	if (o.x1 - o.x0 <= 2 * nx || o.y1 - o.y0 <= 2 * ny) return;
	const Rect body = layout(o.x0 + nx, o.y0 + ny, o.x1 - nx, o.y1 - ny);
	float amt = gl.hoverAmount * hover;
	Color top = lerp(gl.top, gl.hoverTo, amt), mid = lerp(gl.mid, gl.hoverTo, amt), bot = lerp(gl.bottom, gl.hoverTo, amt);
	// The bottom ~3 px are a little darker (the button's lower edge), as a hard step.
	float edge = std::min(3.0f, body.h * 0.12f);
	Color edgeCol = lerp(bot, Color{0, 40, 80}, 0.08f);
	float te = 1.0f - edge / body.h;
	const GradStop stops[5] = {{0, top}, {0.55f, mid}, {te, lerp(mid, bot, (te - 0.55f) / 0.45f)}, {te, edgeCol}, {1, edgeCol}};
	gradientRoundRect(body, (float)std::max(0, o.rad - ny), stops, 5);

	// Shine band: top 42 %, inset from the sides, fading from gl.shineTop to gl.shineBottom.
	float inx = std::min(10.0f, body.w * 0.2f);
	Rect shine{body.x + inx, body.y + std::min(3.0f, body.h * 0.1f), body.w - 2 * inx, body.h * 0.42f};
	const GradStop sh[2] = {{0, Color{255, 255, 255, gl.shineTop}}, {1, Color{255, 255, 255, gl.shineBottom}}};
	gradientRoundRect(shine, std::min(shine.w, shine.h) / 2, sh, 2);
}

void Gfx::roundRectBorder(Rect rc, float radius, float bw, Color border, Color fill) {
	fillRoundRect(rc, radius, border);
	fillRoundRect(rc.inset(bw), std::max(0.0f, radius - bw), fill);
}

void Gfx::roundRectRing(Rect rc, float radius, float width, Color c) {
	if (rc.w <= 0 || rc.h <= 0 || width <= 0) return;
	c = faded(c);
	radius = std::max(0.0f, std::min({radius, rc.w / 2.0f, rc.h / 2.0f}));
	constexpr int kArc = 8, kLoop = 4 * (kArc + 1);
	// Four loops from the outside in: a clear edge 1 px out, the two solid edges, a clear edge 1 px in.
	const float inset[4] = {-0.5f, 0.5f, width - 0.5f, width + 0.5f};
	const Uint8 alpha[4] = {0, c.a, c.a, 0};
	SDL_Vertex v[4 * kLoop];
	const SDL_FRect o = map(rc);
	for (int l = 0; l < 4; l++) {
		const float in = inset[l], rad = std::max(0.0f, radius - in);
		const float x0 = rc.x + in, x1 = rc.right() - in, y0 = rc.y + in, y1 = rc.bottom() - in;
		// Corner centres, clockwise from the top right, each with the angle its quarter starts at.
		const float cx[4] = {x1 - rad, x1 - rad, x0 + rad, x0 + rad}, cy[4] = {y0 + rad, y1 - rad, y1 - rad, y0 + rad};
		for (int q = 0; q < 4; q++)
			for (int i = 0; i <= kArc; i++) {
				const float a = 1.5707963f * ((float)(q - 1) + (float)i / kArc);
				const float px = cx[q] + rad * std::cos(a), py = cy[q] + rad * std::sin(a);
				v[l * kLoop + q * (kArc + 1) + i] = {{o.x + (px - rc.x) * sx, o.y + (py - rc.y)}, {c.r, c.g, c.b, alpha[l]}, {0, 0}};
			}
	}
	int idx[3 * kLoop * 6];
	int n = 0;
	for (int l = 0; l < 3; l++)
		for (int i = 0; i < kLoop; i++) {
			const int a = l * kLoop + i, b = l * kLoop + (i + 1) % kLoop;
			const int quad[6] = {a, b, b + kLoop, a, b + kLoop, a + kLoop};
			for (int k : quad) idx[n++] = k;
		}
	SDL_RenderGeometry(r, nullptr, v, 4 * kLoop, idx, n);
}

void Gfx::softShadow(Rect rc, float radius, float strength) {
	const struct { float spread, dy, alpha; } layers[] = {{6, 5, 8}, {3, 3, 14}, {1, 1, 22}};
	for (auto& l : layers) {
		Rect s{rc.x - l.spread, rc.y - l.spread + l.dy, rc.w + 2 * l.spread, rc.h + 2 * l.spread};
		fillRoundRect(s, radius + l.spread, Color{0, 40, 80, (Uint8)(l.alpha * strength)});
	}
}

void Gfx::circle(float cx, float cy, float radius, Color c) {
	fillRoundRect({cx - radius, cy - radius, radius * 2, radius * 2}, radius, c);
}

SDL_Texture* Gfx::iconTexture(Icon kind, int size) {
	int key = (int)kind * 1000 + size;
	auto it = icons.find(key);
	if (it != icons.end()) return it->second;

	float s = (float)size;
	auto P = [s](float x, float y) { return V2{x * s, y * s}; };
	std::function<float(float, float)> f;
	float t = 0.085f * s;
	switch (kind) {
	case Icon::ChevronLeft:
	case Icon::ChevronRight: {
		V2 a = P(0.40f, 0.20f), m = P(0.66f, 0.50f), b = P(0.40f, 0.80f);
		auto rot = [&](V2 v) -> V2 {
			float x = v.x / s - 0.5f, y = v.y / s - 0.5f;
			return kind == Icon::ChevronLeft ? P(0.5f - x + 0.03f, 0.5f + y) : P(0.5f + x - 0.03f, 0.5f + y);
		};
		a = rot(a); m = rot(m); b = rot(b);
		f = [=](float x, float y) { return std::min(segDist(x, y, a, m), segDist(x, y, m, b)) - t * 1.2f; };
		break;
	}
	case Icon::Search: {
		V2 c = P(0.42f, 0.42f), h0 = P(0.62f, 0.62f), h1 = P(0.84f, 0.84f);
		float R = 0.25f * s;
		f = [=](float x, float y) {
			float ring = std::fabs(std::hypot(x - c.x, y - c.y) - R) - t;
			return std::min(ring, segDist(x, y, h0, h1) - t * 1.3f);
		};
		break;
	}
	case Icon::Download: {
		V2 a = P(0.5f, 0.14f), b = P(0.5f, 0.62f), l = P(0.28f, 0.42f), rr = P(0.72f, 0.42f);
		V2 b0 = P(0.18f, 0.86f), b1 = P(0.82f, 0.86f);
		f = [=](float x, float y) {
			float d = std::min({segDist(x, y, a, b), segDist(x, y, l, b), segDist(x, y, rr, b)});
			return std::min(d, segDist(x, y, b0, b1)) - t;
		};
		break;
	}
	case Icon::Warning: {
		V2 tri[3] = {P(0.5f, 0.12f), P(0.92f, 0.86f), P(0.08f, 0.86f)};
		V2 e0 = P(0.5f, 0.38f), e1 = P(0.5f, 0.6f), dot = P(0.5f, 0.74f);
		f = [=](float x, float y) {
			float body = polyDist(x, y, tri, 3) - 0.04f * s;
			float mark = std::min(segDist(x, y, e0, e1) - 0.06f * s, std::hypot(x - dot.x, y - dot.y) - 0.065f * s);
			return std::max(body, -mark);
		};
		break;
	}
	case Icon::Note: {
		V2 head = P(0.36f, 0.72f), s0 = P(0.5f, 0.72f), s1 = P(0.5f, 0.16f), fl = P(0.76f, 0.3f);
		f = [=](float x, float y) {
			float d = std::hypot(x - head.x, y - head.y) - 0.15f * s;
			d = std::min(d, segDist(x, y, s0, s1) - t * 0.7f);
			return std::min(d, segDist(x, y, s1, fl) - t * 0.8f);
		};
		break;
	}
	case Icon::Close: {
		V2 a = P(0.25f, 0.25f), b = P(0.75f, 0.75f), c = P(0.75f, 0.25f), d = P(0.25f, 0.75f);
		f = [=](float x, float y) { return std::min(segDist(x, y, a, b), segDist(x, y, c, d)) - t; };
		break;
	}
	case Icon::Refresh:
	case Icon::SquareRefresh: {
		// Open circular arrow: a clockwise arc with a gap at the upper right, ending in an arrowhead. The square button's is heavier.
		const bool bold = kind == Icon::SquareRefresh;
		V2 c = P(0.5f, 0.5f);
		float R = (bold ? 0.31f : 0.32f) * s;
		const float half = bold ? 0.105f * s : t * 1.1f;
		const float kPi = 3.14159265f;
		float gapA = -75.0f * kPi / 180, gapB = -15.0f * kPi / 180; // screen angles, y down, so clockwise = increasing
		V2 e{c.x + R * std::cos(gapA), c.y + R * std::sin(gapA)};
		V2 tg{-std::sin(gapA), std::cos(gapA)}, nr{std::cos(gapA), std::sin(gapA)};
		float hw = (bold ? 0.23f : 0.2f) * s, hl = (bold ? 0.29f : 0.26f) * s;
		V2 tri[3] = {{e.x + tg.x * hl, e.y + tg.y * hl}, {e.x + nr.x * hw, e.y + nr.y * hw}, {e.x - nr.x * hw, e.y - nr.y * hw}};
		f = [=](float x, float y) {
			float a = std::atan2(y - c.y, x - c.x);
			float arc = std::fabs(std::hypot(x - c.x, y - c.y) - R) - half;
			if (a > gapA - 0.02f && a < gapB) {
				// Inside the gap: the arc ends are round caps.
				V2 s0{c.x + R * std::cos(gapB), c.y + R * std::sin(gapB)};
				arc = std::min(std::hypot(x - s0.x, y - s0.y), std::hypot(x - e.x, y - e.y)) - half;
			}
			return std::min(arc, polyDist(x, y, tri, 3));
		};
		break;
	}
		case Icon::Package: {
			// Open box (hexagon outline with the three inner edges), stroke style.
			const float u = s / 24, hw = 1.15f * u;
			auto Q = [u](float gx, float gy) { return V2{gx * u, gy * u}; };
			V2 hex[6] = {Q(3.5f, 7.5f), Q(12, 3), Q(20.5f, 7.5f), Q(20.5f, 16.5f), Q(12, 21), Q(3.5f, 16.5f)};
			V2 mid = Q(12, 12), l = Q(3.5f, 7.5f), rr = Q(20.5f, 7.5f), bot = Q(12, 21);
			f = [=](float x, float y) {
				float d = std::min({segDist(x, y, mid, l), segDist(x, y, mid, rr), segDist(x, y, mid, bot)});
				for (int i = 0, j = 5; i < 6; j = i, i++) d = std::min(d, segDist(x, y, hex[i], hex[j]));
				return d - hw;
			};
			break;
		}
		case Icon::Gamepad: {
			const float u = s / 24;
			f = [=](float x, float y) {
				float px = x / u, py = y / u;
				float d = boxDist(px, py, 12, 11.8f, 9.6f, 4.6f, 4.4f);
				d = std::min({d, std::hypot(px - 5.9f, py - 15.9f) - 2.6f, std::hypot(px - 18.1f, py - 15.9f) - 2.6f});
				float cut = std::min(boxDist(px, py, 7.1f, 12, 2.0f, 0.7f, 0.3f), boxDist(px, py, 7.1f, 12, 0.7f, 2.0f, 0.3f));
				cut = std::min({cut, std::hypot(px - 16.2f, py - 10.9f) - 1.05f, std::hypot(px - 18.0f, py - 12.8f) - 1.05f});
				return std::max(d, -cut) * u;
			};
			break;
		}
		case Icon::Cartridge: {
			const float u = s / 24;
			auto Q = [u](float gx, float gy) { return V2{gx * u, gy * u}; };
			// The outline inset by 1.3, then grown back by 1.3: rounded corners.
			V2 body[6] = {Q(6.3f, 4.3f), Q(17.7f, 4.3f), Q(17.7f, 18.46f), Q(16.46f, 19.7f), Q(7.54f, 19.7f), Q(6.3f, 18.46f)};
			V2 pin[4][2] = {{Q(8.6f, 17), Q(8.6f, 19.2f)}, {Q(10.9f, 17), Q(10.9f, 19.2f)}, {Q(13.1f, 17), Q(13.1f, 19.2f)},
			                {Q(15.4f, 17), Q(15.4f, 19.2f)}};
			f = [=](float x, float y) {
				float d = polyDist(x, y, body, 6) - 1.3f * u;
				float cut = boxDist(x / u, y / u, 12, 9.1f, 4.0f, 3.5f, 1.2f) * u;
				for (auto& p : pin) cut = std::min(cut, segDist(x, y, p[0], p[1]) - 0.65f * u);
				return std::max(d, -cut);
			};
			break;
		}
		case Icon::Wrench: {
			const float u = s / 24;
			V2 head = {15.2f * u, 8.8f * u}, jaw = {21.5f * u, 2.5f * u}, h0 = {6.4f * u, 17.6f * u}, h1 = {12.6f * u, 11.4f * u};
			f = [=](float x, float y) {
				float d = std::min(std::hypot(x - head.x, y - head.y) - 5.2f * u, segDist(x, y, h0, h1) - 2.3f * u);
				float notch = segDist(x, y, head, jaw) - 1.9f * u;
				return std::max(d, -notch);
			};
			break;
		}
		case Icon::Play: {
			const float u = s / 24, r = 1.3f * u;
			V2 t[3] = {{8.2f * u, 3.8f * u}, {8.2f * u, 20.2f * u}, {21.0f * u, 12.0f * u}};
			// Round the corners: shrink the triangle about its incentre so its edges move in by r, then grow by r.
			float a = std::hypot(t[1].x - t[2].x, t[1].y - t[2].y), b = std::hypot(t[0].x - t[2].x, t[0].y - t[2].y),
			      c = std::hypot(t[0].x - t[1].x, t[0].y - t[1].y), per = a + b + c;
			V2 inc = {(a * t[0].x + b * t[1].x + c * t[2].x) / per, (a * t[0].y + b * t[1].y + c * t[2].y) / per};
			float area = std::fabs((t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[2].x - t[0].x) * (t[1].y - t[0].y)) / 2;
			float k = 1.0f - r / (area / (per / 2));
			for (V2& v : t) v = {inc.x + (v.x - inc.x) * k, inc.y + (v.y - inc.y) * k};
			f = [=](float x, float y) { return polyDist(x, y, t, 3) - r; };
			break;
		}
		case Icon::Sparkle: {
			const float u = s / 24;
			auto Q = [u](float gx, float gy) { return V2{gx * u, gy * u}; };
			V2 big[8] = {Q(11, 2.8f), Q(13.1f, 8.5f), Q(18.8f, 10.6f), Q(13.1f, 12.7f), Q(11, 18.4f), Q(8.9f, 12.7f), Q(3.2f, 10.6f), Q(8.9f, 8.5f)};
			V2 small[8] = {Q(18.3f, 14.6f), Q(19.2f, 16.9f), Q(21.5f, 17.8f), Q(19.2f, 18.7f), Q(18.3f, 21), Q(17.4f, 18.7f), Q(15.1f, 17.8f), Q(17.4f, 16.9f)};
			f = [=](float x, float y) { return std::min(polyDist(x, y, big, 8), polyDist(x, y, small, 8)) - 0.25f * u; };
			break;
		}
		case Icon::Grid: {
			const float u = s / 24;
			f = [=](float x, float y) {
				float px = x / u, py = y / u, d = 1e9f;
				for (float cx : {7.0f, 17.0f}) for (float cy : {7.0f, 17.0f}) d = std::min(d, boxDist(px, py, cx, cy, 4, 4, 2.2f));
				return d * u;
			};
			break;
		}
		case Icon::Check: {
			// A tick for the toast badges: a short stroke down to the elbow, a long one up to the right.
			V2 a = P(0.22f, 0.54f), m = P(0.42f, 0.74f), b = P(0.79f, 0.28f);
			f = [=](float x, float y) { return std::min(segDist(x, y, a, m), segDist(x, y, m, b)) - t * 1.25f; };
			break;
		}
		case Icon::Trash: {
			// A bin: a lid with a handle, a tapering body and two ribs.
			const V2 l0 = P(0.15f, 0.27f), l1 = P(0.85f, 0.27f), h0 = P(0.38f, 0.27f), h1 = P(0.38f, 0.13f), h2 = P(0.62f, 0.13f), h3 = P(0.62f, 0.27f);
			const V2 b0 = P(0.25f, 0.37f), b1 = P(0.30f, 0.87f), b2 = P(0.70f, 0.87f), b3 = P(0.75f, 0.37f);
			const V2 r0 = P(0.43f, 0.5f), r1 = P(0.43f, 0.74f), r2 = P(0.57f, 0.5f), r3 = P(0.57f, 0.74f);
			f = [=](float x, float y) {
				float d = segDist(x, y, l0, l1);
				d = std::min({d, segDist(x, y, h0, h1), segDist(x, y, h1, h2), segDist(x, y, h2, h3)});
				d = std::min({d, segDist(x, y, b0, b1), segDist(x, y, b1, b2), segDist(x, y, b2, b3)});
				d = std::min({d, segDist(x, y, r0, r1), segDist(x, y, r2, r3)});
				return d - t * 0.9f;
			};
			break;
		}
		case Icon::Info: {
			// A lower-case "i": a dot over a stem.
			V2 d = P(0.5f, 0.24f), s0 = P(0.5f, 0.44f), s1 = P(0.5f, 0.8f);
			f = [=](float x, float y) { return std::min(std::hypot(x - d.x, y - d.y) - t * 1.3f, segDist(x, y, s0, s1) - t * 1.15f); };
			break;
		}
		case Icon::Help: {
			// A filled disc with a question mark cut out of it (the card shows through, so it reads as white on a white row).
			const V2 c = P(0.5f, 0.5f), hc = P(0.5f, 0.385f), tail = P(0.5f, 0.6f), dot = P(0.5f, 0.76f);
			const float R = 0.125f * s, hw = 0.058f * s, kPi = 3.14159265f, endA = kPi / 3;
			const V2 e0{hc.x + R * std::cos(endA), hc.y + R * std::sin(endA)}, st{hc.x - R, hc.y};
			f = [=](float x, float y) {
				float disc = std::hypot(x - c.x, y - c.y) - 0.46f * s;
				float a = std::atan2(y - hc.y, x - hc.x);
				float hook = (a > -kPi && a < endA) ? std::fabs(std::hypot(x - hc.x, y - hc.y) - R)
				                                    : std::min(std::hypot(x - e0.x, y - e0.y), std::hypot(x - st.x, y - st.y));
				float mark = std::min(hook, segDist(x, y, e0, tail)) - hw;
				mark = std::min(mark, std::hypot(x - dot.x, y - dot.y) - hw * 1.3f);
				return std::max(disc, -mark);
			};
			break;
		}
		case Icon::Heart: {
			// Two round lobes and a point: the lobes' outer tangents meet at the tip.
			const V2 l = P(0.33f, 0.37f), rr = P(0.67f, 0.37f);
			const V2 poly[4] = {P(0.5f, 0.88f), P(0.175f, 0.504f), P(0.5f, 0.37f), P(0.825f, 0.504f)};
			f = [=](float x, float y) {
				float d = std::min(std::hypot(x - l.x, y - l.y), std::hypot(x - rr.x, y - rr.y)) - 0.205f * s;
				return std::min(d, polyDist(x, y, poly, 4));
			};
			break;
		}
		case Icon::Storage: {
			// An SD card: a filled body with the top-right corner cut off, and three contact slots cut out of it near the top.
			const V2 poly[5] = {P(0.24f, 0.10f), P(0.60f, 0.10f), P(0.80f, 0.30f), P(0.80f, 0.90f), P(0.24f, 0.90f)};
			const V2 c0a = P(0.35f, 0.20f), c0b = P(0.35f, 0.40f), c1a = P(0.47f, 0.20f), c1b = P(0.47f, 0.40f), c2a = P(0.59f, 0.20f), c2b = P(0.59f, 0.40f);
			f = [=](float x, float y) {
				const float slots = std::min({segDist(x, y, c0a, c0b), segDist(x, y, c1a, c1b), segDist(x, y, c2a, c2b)}) - 0.035f * s;
				return std::max(polyDist(x, y, poly, 5), -slots);
			};
			break;
		}
		case Icon::Checksum: {
			// A download arrow (a stem and a filled head) above a thick tick.
			const V2 s0 = P(0.5f, 0.11f), s1 = P(0.5f, 0.36f);
			const V2 head[3] = {P(0.27f, 0.32f), P(0.73f, 0.32f), P(0.50f, 0.55f)};
			const V2 k0 = P(0.22f, 0.71f), k1 = P(0.42f, 0.87f), k2 = P(0.79f, 0.63f);
			f = [=](float x, float y) {
				const float arrow = std::min(segDist(x, y, s0, s1) - 0.085f * s, polyDist(x, y, head, 3) - 0.02f * s);
				const float tick = std::min(segDist(x, y, k0, k1), segDist(x, y, k1, k2)) - 0.07f * s;
				return std::min(arrow, tick);
			};
			break;
		}
	case Icon::Prev:
	case Icon::Next: {
		// Two triangles and a bar at the end they point to. Prev is Next mirrored.
		const bool prev = kind == Icon::Prev;
		const V2 a[3] = {P(0.10f, 0.22f), P(0.10f, 0.78f), P(0.45f, 0.50f)};
		const V2 b[3] = {P(0.43f, 0.22f), P(0.43f, 0.78f), P(0.78f, 0.50f)};
		f = [=](float x, float y) {
			if (prev) x = s - x;
			const float bar = boxDist(x, y, 0.85f * s, 0.50f * s, 0.06f * s, 0.29f * s, 0.02f * s);
			return std::min({polyDist(x, y, a, 3), polyDist(x, y, b, 3), bar});
		};
		break;
	}
	case Icon::Stop: {
		f = [=](float x, float y) { return boxDist(x, y, 0.50f * s, 0.50f * s, 0.28f * s, 0.28f * s, 0.05f * s); };
		break;
	}
	case Icon::List: {
		// Three lines, each with a square bullet.
		f = [=](float x, float y) {
			float d = 1e9f;
			for (float cy : {0.24f, 0.50f, 0.76f}) {
				d = std::min(d, boxDist(x, y, 0.19f * s, cy * s, 0.07f * s, 0.07f * s, 0.02f * s));
				d = std::min(d, boxDist(x, y, 0.62f * s, cy * s, 0.28f * s, 0.06f * s, 0.04f * s));
			}
			return d;
		};
		break;
	}
	case Icon::Speaker: {
		const V2 cone[4] = {P(0.24f, 0.36f), P(0.52f, 0.14f), P(0.52f, 0.86f), P(0.24f, 0.64f)};
		const V2 w0 = P(0.66f, 0.36f), w1 = P(0.73f, 0.50f), w2 = P(0.66f, 0.64f);
		const V2 v0 = P(0.78f, 0.22f), v1 = P(0.91f, 0.50f), v2 = P(0.78f, 0.78f);
		f = [=](float x, float y) {
			const float body = std::min(boxDist(x, y, 0.17f * s, 0.50f * s, 0.10f * s, 0.14f * s, 0.02f * s), polyDist(x, y, cone, 4));
			const float waves = std::min({segDist(x, y, w0, w1), segDist(x, y, w1, w2), segDist(x, y, v0, v1), segDist(x, y, v1, v2)}) - 0.045f * s;
			return std::min(body, waves);
		};
		break;
	}
	case Icon::ModeOrder: {
		const V2 a = P(0.12f, 0.50f), b = P(0.82f, 0.50f), u = P(0.58f, 0.26f), d = P(0.58f, 0.74f);
		f = [=](float x, float y) { return std::min({segDist(x, y, a, b), segDist(x, y, u, b), segDist(x, y, d, b)}) - t; };
		break;
	}
	case Icon::ModeShuffle: {
		// Two paths that cross, each ending in an arrowhead.
		const V2 a0 = P(0.10f, 0.28f), a1 = P(0.30f, 0.28f), a2 = P(0.64f, 0.72f), a3 = P(0.86f, 0.72f);
		const V2 b0 = P(0.10f, 0.72f), b1 = P(0.30f, 0.72f), b2 = P(0.64f, 0.28f), b3 = P(0.86f, 0.28f);
		const V2 ha[3] = {P(0.76f, 0.58f), P(0.96f, 0.72f), P(0.76f, 0.86f)}, hb[3] = {P(0.76f, 0.14f), P(0.96f, 0.28f), P(0.76f, 0.42f)};
		f = [=](float x, float y) {
			const float one = std::min({segDist(x, y, a0, a1), segDist(x, y, a1, a2), segDist(x, y, a2, a3)});
			const float two = std::min({segDist(x, y, b0, b1), segDist(x, y, b1, b2), segDist(x, y, b2, b3)});
			return std::min({std::min(one, two) - t * 0.8f, polyDist(x, y, ha, 3), polyDist(x, y, hb, 3)});
		};
		break;
	}
	case Icon::ModeOne: {
		// A loop (open at the top right, ending in an arrowhead) around a "1".
		const V2 p0 = P(0.56f, 0.20f), p1 = P(0.14f, 0.20f), p2 = P(0.14f, 0.82f), p3 = P(0.86f, 0.82f), p4 = P(0.86f, 0.52f);
		const V2 head[3] = {P(0.54f, 0.04f), P(0.78f, 0.20f), P(0.54f, 0.36f)};
		const V2 n0 = P(0.42f, 0.46f), n1 = P(0.53f, 0.38f), n2 = P(0.53f, 0.68f);
		f = [=](float x, float y) {
			const float loop = std::min({segDist(x, y, p0, p1), segDist(x, y, p1, p2), segDist(x, y, p2, p3), segDist(x, y, p3, p4)}) - t * 0.8f;
			const float one = std::min(segDist(x, y, n0, n1), segDist(x, y, n1, n2)) - t * 0.65f;
			return std::min({loop, one, polyDist(x, y, head, 3)});
		};
		break;
	}
	case Icon::Chart: {
		// Three rising bars standing on a baseline.
		f = [=](float x, float y) {
			const float a = boxDist(x, y, 0.23f * s, 0.62f * s, 0.10f * s, 0.16f * s, 0.03f * s);
			const float b = boxDist(x, y, 0.50f * s, 0.52f * s, 0.10f * s, 0.26f * s, 0.03f * s);
			const float c = boxDist(x, y, 0.77f * s, 0.42f * s, 0.10f * s, 0.36f * s, 0.03f * s);
			const float base = boxDist(x, y, 0.50f * s, 0.87f * s, 0.42f * s, 0.05f * s, 0.04f * s);
			return std::min(std::min(a, b), std::min(c, base));
		};
		break;
	}
	case Icon::TextSize: {
		// A large "T" and a small one on the same baseline, made of bars (no font).
		f = [=](float x, float y) {
			const float big = std::min(boxDist(x, y, 0.35f * s, 0.20f * s, 0.28f * s, 0.08f * s, 0.03f * s), boxDist(x, y, 0.35f * s, 0.54f * s, 0.085f * s, 0.34f * s, 0.03f * s));
			const float small = std::min(boxDist(x, y, 0.78f * s, 0.52f * s, 0.18f * s, 0.065f * s, 0.03f * s), boxDist(x, y, 0.78f * s, 0.70f * s, 0.065f * s, 0.18f * s, 0.03f * s));
			return std::min(big, small);
		};
		break;
	}
	case Icon::Deprecated: {
		// An archive box: a lid above a narrower body with a handle slot cut out of it.
		const V2 h0 = P(0.40f, 0.52f), h1 = P(0.60f, 0.52f);
		f = [=](float x, float y) {
			const float lid = boxDist(x, y, 0.5f * s, 0.23f * s, 0.40f * s, 0.11f * s, 0.04f * s);
			const float body = boxDist(x, y, 0.5f * s, 0.64f * s, 0.33f * s, 0.24f * s, 0.05f * s);
			return std::min(lid, std::max(body, -(segDist(x, y, h0, h1) - 0.05f * s)));
		};
		break;
	}
	case Icon::Console: {
		// An upright console: a tall rounded slab with a disc slot cut out of it, on a wider stand.
		const V2 d0 = P(0.50f, 0.20f), d1 = P(0.50f, 0.52f);
		f = [=](float x, float y) {
			const float slab = boxDist(x, y, 0.5f * s, 0.42f * s, 0.19f * s, 0.34f * s, 0.06f * s);
			const float stand = boxDist(x, y, 0.5f * s, 0.86f * s, 0.34f * s, 0.06f * s, 0.05f * s);
			return std::min(std::max(slab, -(segDist(x, y, d0, d1) - 0.04f * s)), stand);
		};
		break;
	}
	case Icon::SquareSettings: {
		// A solid gear: a disc with eight blunt teeth (boxes turned about the centre) and a round hole.
		const V2 c = P(0.5f, 0.5f);
		f = [=](float x, float y) {
			const float dx = x - c.x, dy = y - c.y, d = std::hypot(dx, dy);
			// Fold the point into the eighth around "up", where one box stands for the nearest tooth.
			const float step = 0.78539816f;
			float a = std::atan2(dx, -dy);
			a -= step * std::round(a / step);
			const float tooth = boxDist(d * std::sin(a), d * std::cos(a), 0.0f, 0.37f * s, 0.095f * s, 0.11f * s, 0.035f * s);
			return std::max(std::min(d - 0.35f * s, tooth), 0.15f * s - d);
		};
		break;
	}
	}
	SDL_Texture* tex = maskTexture(size, size, f);
	icons[key] = tex;
	return tex;
}

void Gfx::icon(Icon kind, Rect rc, Color c) {
	int size = (int)std::lround(std::min(rc.w, rc.h));
	if (size <= 0) return;
	Rect d{std::round(rc.cx() - size / 2.0f), std::round(rc.cy() - size / 2.0f), (float)size, (float)size};
	drawTexture(iconTexture(kind, size), d, c);
}

// The pointer (a hand, and the B button while scrolling with B): "Wii Homebrew Cursors" by drmr (assets/cursors, public domain). Every image is 96x96 with its hotspot (the fingertip; the middle of the B button) at its centre; only the
// part with ink (and a 1 px clear margin for the filtering) is kept as a texture, and the centre's place in it remembered.
void Gfx::loadCursors() {
	const unsigned char* const data[2][2][2] = {
		{{asset_cursor_point, asset_cursor_point_end}, {asset_cursor_point_shadow, asset_cursor_point_shadow_end}},
		{{asset_cursor_b, asset_cursor_b_end}, {asset_cursor_b_shadow, asset_cursor_b_shadow_end}},
	};
	for (int shape = 0; shape < 2; shape++)
		for (int layer = 0; layer < 2; layer++) {
			Cursor& c = cursors[shape][layer];
			if (c.tex) SDL_DestroyTexture(c.tex);
			c = {};
			const unsigned char* begin = data[shape][layer][0];
			SDL_Surface* raw = IMG_Load_RW(SDL_RWFromConstMem(begin, (int)(data[shape][layer][1] - begin)), 1);
			SDL_Surface* img = raw ? SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0) : nullptr;
			SDL_FreeSurface(raw);
			if (!img) { LOG("cursor image %d/%d: %s", shape, layer, SDL_GetError()); continue; }
			int x0 = img->w, y0 = img->h, x1 = 0, y1 = 0;
			for (int y = 0; y < img->h; y++) {
				const Uint8* row = (const Uint8*)img->pixels + y * img->pitch;
				for (int x = 0; x < img->w; x++)
					if (row[x * 4 + 3]) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
			}
			SDL_Rect ink{std::max(x0 - 1, 0), std::max(y0 - 1, 0), 0, 0};
			ink.w = std::min(x1 + 1, img->w) - ink.x;
			ink.h = std::min(y1 + 1, img->h) - ink.y;
			SDL_Surface* cut = ink.w > 0 && ink.h > 0 ? SDL_CreateRGBSurfaceWithFormat(0, ink.w, ink.h, 32, SDL_PIXELFORMAT_RGBA32) : nullptr;
			if (cut) {
				SDL_SetSurfaceBlendMode(img, SDL_BLENDMODE_NONE); // copy the alpha, don't blend it
				SDL_BlitSurface(img, &ink, cut, nullptr);
				c = {SDL_CreateTextureFromSurface(r, cut), img->w / 2 - ink.x, img->h / 2 - ink.y, ink.w, ink.h};
				if (c.tex) {
					SDL_SetTextureBlendMode(c.tex, SDL_BLENDMODE_BLEND);
					cursorsMade++;
					LOG("cursor image %d/%d: %dx%d, hotspot %d,%d", shape, layer, c.w, c.h, c.hotX, c.hotY);
				}
				SDL_FreeSurface(cut);
			}
			SDL_FreeSurface(img);
		}
}

// Native size in layout px, squeezed like the rest of the UI on the Wii's 16:9. The hotspot is the image's centre, which the hand turns about.
void Gfx::cursor(float x, float y, bool scrolling, float deg) {
	const Cursor* shape = cursors[scrolling ? 1 : 0];
	// An image that failed to load must not leave the user without a pointer: the B button falls back to the hand, and the hand to a plain dot.
	if (!shape[0].tex) shape = cursors[0];
	if (!shape[0].tex) {
		circle(x, y, 8, theme::text);
		circle(x, y, 6, theme::white);
		return;
	}
	const auto at = [&](const Cursor& c, float dx, float dy) {
		// The left edge on a whole output pixel, so that without the squeeze the image is copied 1:1.
		const float left = std::round((x - (float)c.hotX) * sx) / sx, top = std::round(y) - (float)c.hotY;
		if (deg == 0.0f || scrolling) { // at rest, and the B button (a button glyph) always: a plain copy, pixel for pixel
			drawTexture(c.tex, {left + dx, top + dy, (float)c.w, (float)c.h});
			return;
		}
		// Turned: a quad about the same hotspot pixel as the copy above (SDL_RenderCopyEx would turn the already squeezed image and skew it).
		const auto q = tilt::quad(c.w, c.h, c.hotX, c.hotY, left + (float)c.hotX, top + (float)c.hotY, dx, dy, deg, sx);
		const Color tint = faded(Color{});
		SDL_Vertex v[4];
		for (int i = 0; i < 4; i++) v[i] = {{q[i].x + (float)offX(), q[i].y + (float)offY()}, {tint.r, tint.g, tint.b, tint.a}, {q[i].u, q[i].v}};
		const int idx[6] = {0, 1, 2, 0, 2, 3};
		SDL_RenderGeometry(r, c.tex, v, 4, idx, 6);
	};
	at(shape[1], 1, 2); // the shadow, under it
	at(shape[0], 0, 0);
}

void Gfx::arrow(float x0, float y0, float x1, float y1) {
	constexpr float kHalf = 2.0f, kRim = 2.0f; // the dark stroke is 4 px wide, the white rim 2 px more on each side
	constexpr float kHeadLen = 11.0f, kHeadCos = 0.766f, kHeadSin = 0.643f; // the barbs, 40 degrees off the shaft
	const float len = std::hypot(x1 - x0, y1 - y0);
	if (len <= 0) return;
	const float ux = (x1 - x0) / len, uy = (y1 - y0) / len;
	const V2 tip{x1, y1};
	const V2 seg[3][2] = {
		{{x0, y0}, tip},
		{tip, {x1 - kHeadLen * (ux * kHeadCos - uy * kHeadSin), y1 - kHeadLen * (uy * kHeadCos + ux * kHeadSin)}},
		{tip, {x1 - kHeadLen * (ux * kHeadCos + uy * kHeadSin), y1 - kHeadLen * (uy * kHeadCos - ux * kHeadSin)}},
	};
	// Each segment is a capsule: a solid fan and a 1 px strip fading out. Built in layout px and then squeezed, so the angle is right on a 16:9 TV.
	constexpr int kCap = 8, kLoop = 2 * (kCap + 1), kVerts = 1 + 2 * kLoop, kIdx = 9 * kLoop;
	const auto layer = [&](float half, Color c) {
		c = faded(c);
		SDL_Vertex v[3 * kVerts];
		int idx[3 * kIdx];
		int n = 0;
		for (int s = 0; s < 3; s++) {
			const V2 a = seg[s][0], b = seg[s][1];
			const float dir = std::atan2(b.y - a.y, b.x - a.x);
			const int base = s * kVerts;
			const auto put = [&](int at, float x, float y, Uint8 alpha) {
				v[base + at] = {{x * sx + (float)offX(), y + (float)offY()}, {c.r, c.g, c.b, alpha}, {0, 0}};
			};
			put(0, (a.x + b.x) / 2, (a.y + b.y) / 2, c.a);
			for (int i = 0; i < kLoop; i++) {
				const bool atB = i <= kCap; // half a circle around b, then half around a
				const float t = dir - 1.5707963f + 3.14159265f * (atB ? (float)i / kCap : 1.0f + (float)(i - kCap - 1) / kCap);
				const V2 o = atB ? b : a;
				put(1 + i, o.x + (half - 0.5f) * std::cos(t), o.y + (half - 0.5f) * std::sin(t), c.a);
				put(1 + kLoop + i, o.x + (half + 0.5f) * std::cos(t), o.y + (half + 0.5f) * std::sin(t), 0);
			}
			for (int i = 0; i < kLoop; i++) {
				const int p = base + 1 + i, q = base + 1 + (i + 1) % kLoop;
				const int tri[9] = {base, p, q, p, q, q + kLoop, p, q + kLoop, p + kLoop};
				for (int k : tri) idx[n++] = k;
			}
		}
		SDL_RenderGeometry(r, nullptr, v, 3 * kVerts, idx, n);
	};
	layer(kHalf + kRim, theme::white);
	layer(kHalf, theme::text);
}

void Gfx::spinner(float cx, float cy, float radius, double time, Color c) {
	const int n = 10;
	float head = (float)std::fmod(time * theme::anim::kSpinnerTurns, 1.0);
	for (int i = 0; i < n; i++) {
		float a = (float)i / n * 6.2831853f - 1.5707963f;
		float age = std::fmod(head - (float)i / n + 1.0f, 1.0f);
		float k = 1.0f - age;
		float dotR = radius * (0.12f + 0.06f * k);
		circle(cx + std::cos(a) * radius, cy + std::sin(a) * radius, dotR, c.withAlpha(0.2f + 0.8f * k * k));
	}
}

void Gfx::pushClip(Rect rc) {
	// Not moved by the mod: the clip stays where the content rests.
	const SDL_FRect f{rc.x * sx, rc.y, rc.w * sx, rc.h};
	SDL_Rect c{(int)std::lround(f.x), (int)std::lround(f.y), (int)std::lround(f.w), (int)std::lround(f.h)};
	c.w = std::max(c.w, 0);
	c.h = std::max(c.h, 0);
	// Rects that don't overlap leave nothing to draw in. SDL_IntersectRect then returns negative sizes, which SDL_RenderSetClipRect
	// reads as "no clipping at all".
	if (!clips.empty() && !SDL_IntersectRect(&clips.back(), &c, &c)) c.w = c.h = 0;
	clips.push_back(c);
	SDL_RenderSetClipRect(r, &c);
}

void Gfx::popClip() {
	clips.pop_back();
	SDL_RenderSetClipRect(r, clips.empty() ? nullptr : &clips.back());
}
