#include "gfx/Text.h"
#include "gfx/TextEvict.h"
#include "gfx/TextRuns.h"
#include "gfx/TextSize.h"
#include "gfx/Wrap.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/Log.h"
#include "core/PerfPhase.h"

using textsize::Role;

extern "C" {
extern const unsigned char asset_font_medium[], asset_font_medium_end[];
extern const unsigned char asset_font_bold[], asset_font_bold_end[];
}

namespace {
constexpr int kMaxTextureW = 1024; // Wii GX limit
constexpr size_t kCacheSoftLimit = 400;
constexpr Sint64 kMaxFallbackBytes = 16 << 20; // the shipped file is a few MB
// A size that would not open is tried again after 1 s, then twice as long each time, up to 30 s.
constexpr Uint32 kRetryMs = 1000, kRetryMaxMs = 30000;
// A file that has never opened, and has failed kDeadFails times at each of kDeadSizes sizes, is not a font this build can use.
constexpr int kDeadSizes = 3, kDeadFails = 3;

// TrueType ("\0\1\0\0" or "true"), OpenType ("OTTO") or a collection ("ttcf").
bool looksLikeFont(const unsigned char* d, size_t n) {
	return n > 12 && (!std::memcmp(d, "\0\1\0\0", 4) || !std::memcmp(d, "true", 4) || !std::memcmp(d, "OTTO", 4) || !std::memcmp(d, "ttcf", 4));
}

bool isContinuation(unsigned char c) { return (c & 0xC0) == 0x80; }

// Byte index of the previous UTF-8 character boundary before pos.
size_t prevChar(std::string_view s, size_t pos) {
	if (pos == 0) return 0;
	pos--;
	while (pos > 0 && isContinuation((unsigned char)s[pos])) pos--;
	return pos;
}
} // namespace

bool Text::init(SDL_Renderer* renderer, float scaleX) {
	r = renderer;
	sx = scaleX;
	if (TTF_Init() != 0) { LOG("TTF_Init: %s", TTF_GetError()); return false; }
	return font(Font::Medium, textsize::pt(Role::Item)) && font(Font::Bold, textsize::pt(Role::Item));
}

void Text::dropRendered() {
	for (auto& [k, e] : cache) SDL_DestroyTexture(e.tex);
	cache.clear();
	cacheBytes_ = 0;
	widths.clear();
}

void Text::flush() {
	dropRendered();
	for (auto& [k, s] : fallbacks_)
		if (s.font) TTF_CloseFont(s.font);
	fallbacks_.clear();
	fallbackData_.clear(); // after the fonts that read from it
	fallbackRead_ = false;
	everOpened_ = recovered_ = false;
}

void Text::setFallbackPath(std::string path) {
	flush();
	fallbackPath_ = std::move(path);
	fallbackFailed_ = false;
	chain_++;
}

void Text::setGlyphs(glyphs::Painter* painter, glyphs::ControllerFamily family) {
	dropRendered();
	painter_ = painter;
	family_ = family;
}

void Text::shutdown() {
	flush(); // closes the fallback's files too
	for (auto& [k, f] : fonts) TTF_CloseFont(f);
	fonts.clear();
	TTF_Quit();
}

// Reads the whole fallback file, once. An empty buffer afterwards means there is none; the one log line has then been written.
void Text::readFallback() {
	if (fallbackRead_) return;
	fallbackRead_ = true;
	const Uint64 t0 = SDL_GetPerformanceCounter();
	const char* why = "can't be read";
	if (SDL_RWops* rw = SDL_RWFromFile(fallbackPath_.c_str(), "rb")) {
		const Sint64 bytes = SDL_RWsize(rw);
		if (bytes > 0 && bytes <= kMaxFallbackBytes) {
			if (!fallbackData_.resize((size_t)bytes)) why = "doesn't fit in memory";
			else if (SDL_RWread(rw, fallbackData_.data(), 1, (size_t)bytes) != (size_t)bytes) fallbackData_.clear();
			else if (!looksLikeFont(fallbackData_.data(), (size_t)bytes)) { why = "is not a usable font"; fallbackData_.clear(); }
		}
		SDL_RWclose(rw);
	}
	const double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
	if (fallbackData_.empty()) fallbackLost(why);
	else LOG("Fallback font: read %zu KB in %.0f ms", fallbackData_.size() / 1024, ms);
}

void Text::fallbackLost(const char* why) {
	if (fallbackFailed_) return;
	fallbackFailed_ = true;
	LOG("Fallback font: %s %s; showing boxes instead", fallbackPath_.c_str(), why);
}

Uint32 Text::ticks() const {
#if defined(OPENSHOP_TESTS) && OPENSHOP_TESTS
	return SDL_GetTicks() + testTicks;
#else
	return SDL_GetTicks();
#endif
}

void Text::openFallback(int size, Sized& s) {
	const Uint64 t0 = SDL_GetPerformanceCounter();
#if defined(OPENSHOP_TESTS) && OPENSHOP_TESTS
	if (!failOpen || !failOpen(size))
#endif
		s.font = TTF_OpenFontRW(SDL_RWFromConstMem(fallbackData_.data(), (int)fallbackData_.size()), 1, size);
	const double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
	if (s.font) {
		TTF_SetFontHinting(s.font, TTF_HINTING_LIGHT);
		LOG("Fallback font: opened at %d pt in %.0f ms", size, ms);
		everOpened_ = true;
		if (s.fails) recovered_ = true; // what was drawn with boxes meanwhile is drawn again
		return;
	}
	if (s.fails == 0) LOG("Fallback font: can't open at %d pt (%s); showing boxes at this size for now", size, TTF_GetError());
	if (s.fails < 16) s.fails++;
	s.retryAt = ticks() + std::min(kRetryMs << std::min(s.fails - 1, 5), kRetryMaxMs);
	if (!everOpened_ && std::count_if(fallbacks_.begin(), fallbacks_.end(), [](const auto& e) { return e.second.fails >= kDeadFails; }) >= kDeadSizes)
		fallbackLost("is not a usable font");
}

void Text::retryFallback() {
	if (!fallbackFailed_ && !fallbackData_.empty()) {
		const Uint32 now = ticks();
		std::pair<const int, Sized>* due = nullptr; // one a frame, the longest overdue first
		for (auto& e : fallbacks_)
			if (!e.second.font && (Sint32)(now - e.second.retryAt) >= 0 && (!due || (Sint32)(e.second.retryAt - due->second.retryAt) < 0)) due = &e;
		if (due) openFallback(due->first, due->second);
	}
	if (recovered_) {
		dropRendered();
		recovered_ = false;
	}
}

TTF_Font* Text::fallback(Font f, int size) {
	if (fallbackPath_.empty()) return nullptr;
	auto it = fallbacks_.find(size);
	if (it == fallbacks_.end()) {
		readFallback();
		if (fallbackData_.empty() || fallbackFailed_) return nullptr;
		it = fallbacks_.emplace(size, Sized{}).first;
		openFallback(size, it->second);
	}
	TTF_Font* fnt = it->second.font;
	// One font serves both weights: the file is Medium, and SDL_ttf thickens it for Bold.
	const int style = f == Font::Bold ? TTF_STYLE_BOLD : TTF_STYLE_NORMAL;
	if (fnt && TTF_GetFontStyle(fnt) != style) TTF_SetFontStyle(fnt, style);
	return fnt;
}

std::vector<textruns::Run> Text::runs(TTF_Font* primary, Font f, int size, std::string_view s) {
	return textruns::split(s, [primary](uint32_t cp) { return TTF_GlyphIsProvided32(primary, cp) != 0; }, [&](uint32_t cp) {
		TTF_Font* fb = fallback(f, size);
		return fb && TTF_GlyphIsProvided32(fb, cp) != 0;
	});
}

int Text::runWidth(const textruns::Run& run, TTF_Font* primary, Font f, int size) {
	int w = 0, h = 0;
	if (run.kind == textruns::Kind::Box) {
		for (uint32_t cp : run.boxes) w += textruns::boxAdvance(cp, size);
		return w;
	}
	if (TTF_Font* fnt = run.kind == textruns::Kind::Primary ? primary : fallback(f, size)) TTF_SizeUTF8(fnt, run.text.c_str(), &w, &h);
	return w;
}

// The white-on-transparent picture of one line. A string the built-in font covers is rendered in one piece; any other is put together
// run by run on a surface of the built-in font's line height, with the baselines level.
SDL_Surface* Text::render(TTF_Font* primary, Font f, int size, std::string_view s) {
	const SDL_Color white{255, 255, 255, 255};
	if (textruns::allPrimary(s, [primary](uint32_t cp) { return TTF_GlyphIsProvided32(primary, cp) != 0; })) {
		const std::string str(s);
		return TTF_RenderUTF8_Blended(primary, str.c_str(), white);
	}
	const std::vector<textruns::Run> parts = runs(primary, f, size, s);
	std::vector<int> ws;
	int total = 0;
	for (const textruns::Run& r : parts) {
		ws.push_back(runWidth(r, primary, f, size));
		total += ws.back();
	}
	const int height = TTF_FontHeight(primary), ascent = TTF_FontAscent(primary);
	SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, std::clamp(total, 1, kMaxTextureW), height, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!out) return nullptr;
	SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, 255, 255, 255, 0));
	const Uint32 ink = SDL_MapRGBA(out->format, 255, 255, 255, 255);
	int x = 0;
	for (size_t i = 0; i < parts.size() && x < out->w; x += ws[i], i++) {
		const textruns::Run& r = parts[i];
		if (r.kind == textruns::Kind::Box) {
			const int line = std::max(1, (size + 7) / 14) + (f == Font::Bold ? 1 : 0);
			const int top = ascent - (int)std::lround(size * 0.72f), tall = ascent - top;
			int bx = x;
			for (uint32_t cp : r.boxes) {
				const int adv = textruns::boxAdvance(cp, size), pad = std::max(1, adv / 10), w = adv - 2 * pad;
				if (!textruns::space(cp)) {
					const SDL_Rect edges[4] = {{bx + pad, top, w, line}, {bx + pad, ascent - line, w, line}, {bx + pad, top, line, tall}, {bx + pad + w - line, top, line, tall}};
					SDL_FillRects(out, edges, 4, ink); // clipped to the surface
				}
				bx += adv;
			}
			continue;
		}
		TTF_Font* fnt = r.kind == textruns::Kind::Primary ? primary : fallback(f, size);
		SDL_Surface* piece = fnt ? TTF_RenderUTF8_Blended(fnt, r.text.c_str(), white) : nullptr;
		if (!piece) continue;
		SDL_SetSurfaceBlendMode(piece, SDL_BLENDMODE_NONE);
		SDL_Rect dst{x, ascent - TTF_FontAscent(fnt), piece->w, piece->h};
		SDL_BlitSurface(piece, nullptr, out, &dst);
		SDL_FreeSurface(piece);
	}
	return out;
}

std::string_view Text::resolved(int size, std::string_view s, std::string& store) {
	size_t done = 0;
	bool changed = false;
	for (size_t at = glyphtext::findMark(s); at != std::string_view::npos; at = glyphtext::findMark(s, at + glyphtext::kMarkBytes)) {
		const glyphs::Button b = (glyphs::Button)glyphtext::markAt(s, at);
		if (painter_ && painter_->hasGlyph(family_, b, size)) continue;
		store.append(s.substr(done, at - done)).append("[").append(glyphs::glyphName(family_, b)).append("]");
		done = at + glyphtext::kMarkBytes;
		changed = true;
	}
	if (!changed) return s;
	store.append(s.substr(done));
	return store;
}

SDL_Surface* Text::renderGlyphs(TTF_Font* primary, Font f, int size, std::string_view s, std::vector<Glyph>& at) {
	const int total = width(f, size, s);
	SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, std::clamp(total, 1, kMaxTextureW), TTF_FontHeight(primary), 32, SDL_PIXELFORMAT_ARGB8888);
	if (!out) return nullptr;
	SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, 255, 255, 255, 0));
	int x = 0;
	for (size_t done = 0; done < s.size() && x < out->w;) {
		const size_t mark = std::min(glyphtext::findMark(s, done), s.size());
		if (mark > done) {
			const std::string_view part = s.substr(done, mark - done);
			if (SDL_Surface* piece = render(primary, f, size, part)) {
				SDL_SetSurfaceBlendMode(piece, SDL_BLENDMODE_NONE);
				SDL_Rect dst{x, 0, piece->w, piece->h};
				SDL_BlitSurface(piece, nullptr, out, &dst);
				SDL_FreeSurface(piece);
			}
			x += width(f, size, part);
		}
		if (mark >= s.size()) break;
		const glyphs::Button b = (glyphs::Button)glyphtext::markAt(s, mark);
		if (x + glyphWidth(b, size) <= out->w) at.push_back({b, x});
		x += glyphWidth(b, size);
		done = mark + glyphtext::kMarkBytes;
	}
	return out;
}

TTF_Font* Text::font(Font f, int size) {
	int key = (int)f * 1000 + size;
	auto it = fonts.find(key);
	if (it != fonts.end()) return it->second;

	const unsigned char* begin = f == Font::Bold ? asset_font_bold : asset_font_medium;
	const unsigned char* end = f == Font::Bold ? asset_font_bold_end : asset_font_medium_end;
	SDL_RWops* rw = SDL_RWFromConstMem(begin, (int)(end - begin));
	TTF_Font* font = TTF_OpenFontRW(rw, 1, size);
	if (!font) LOG("TTF_OpenFontRW(%d): %s", size, TTF_GetError());
	else TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
	fonts[key] = font;
	return font;
}

const Text::Entry* Text::get(Font f, int size, std::string_view s) {
	if (s.empty()) return nullptr;
	const int fs = fontKey(f, size);
	auto it = cache.find(KeyView{fs, s});
	if (it != cache.end()) {
		it->second.lastUsed = frame;
		return &it->second;
	}

	TTF_Font* fnt = font(f, size);
	if (!fnt) return nullptr;
	const double perfT0 = perfphase::active() ? perfphase::nowMs() : -1; // perf=1: what a text texture costs, and which strings keep being made
	std::vector<Glyph> marks;
	SDL_Surface* surf = glyphtext::hasMarks(s) ? renderGlyphs(fnt, f, size, s, marks) : render(fnt, f, size, s);
	if (!surf) return nullptr;
	SDL_Rect src{0, 0, std::min(surf->w, kMaxTextureW), surf->h};
	SDL_Surface* clipped = surf;
	if (surf->w > kMaxTextureW) {
		clipped = SDL_CreateRGBSurfaceWithFormat(0, src.w, src.h, 32, surf->format->format);
		SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_NONE);
		SDL_BlitSurface(surf, &src, clipped, nullptr);
	}
	SDL_Texture* tex = SDL_CreateTextureFromSurface(r, clipped);
	if (clipped != surf) SDL_FreeSurface(clipped);
	SDL_FreeSurface(surf);
	if (!tex) return nullptr;
	SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

	cacheBytes_ += size_t(src.w) * size_t(src.h) * 4;
	auto [ins, ok] = cache.emplace(Key{fs, std::string(s)}, Entry{tex, src.w, src.h, frame, std::move(marks)});
	if (perfT0 >= 0) {
		char style[16];
		std::snprintf(style, sizeof style, "%c%d", f == Font::Bold ? 'B' : 'M', size);
		perfphase::noteText(perfphase::nowMs() - perfT0, glyphtext::plain(s), style);
	}
	return &ins->second;
}

void Text::endFrame() {
	frame++;
	retryFallback();
	// Strings drawn this frame have lastUsed == frame - 1 now; they are never evicted here.
	auto drop = [&](auto it) {
		cacheBytes_ -= size_t(it->second.w) * size_t(it->second.h) * 4;
		SDL_DestroyTexture(it->second.tex);
		return cache.erase(it);
	};
	if (!cache.empty() && textevict::sweepDue(frame, cache.size(), kCacheSoftLimit)) {
		for (auto it = cache.begin(); it != cache.end();) {
			if (textevict::agedOut(it->second.lastUsed, frame)) it = drop(it);
			else ++it;
		}
	}
	if (cacheBytes_ <= kByteBudget) return;
	// Over the byte budget. When every entry was drawn last frame (a screen that really needs this much text) there is
	// nothing to free: look for that with one allocation-free pass and say nothing, instead of sorting and logging at 60 Hz.
	bool anyOld = false;
	for (const auto& [k, e] : cache) {
		if (textevict::evictable(e.lastUsed, frame)) { anyOld = true; break; }
	}
	if (!anyOld) return;
	// Least recently used first, down to 3/4 of the budget so this does not run every frame.
	const size_t before = cacheBytes_, count = cache.size();
	std::vector<textevict::Candidate> cand;
	std::vector<const Key*> keys;
	cand.reserve(cache.size());
	keys.reserve(cache.size());
	for (auto& [k, e] : cache) {
		cand.push_back({e.lastUsed, size_t(e.w) * size_t(e.h) * 4});
		keys.push_back(&k);
	}
	const std::vector<size_t> victims = textevict::choose(cand, cacheBytes_, kByteBudget, kByteBudget / 4 * 3, frame);
	for (size_t i : victims) drop(cache.find(KeyView{keys[i]->fs, keys[i]->s}));
	if (!victims.empty())
		LOG("Text cache over budget: %zu KB in %zu textures -> %zu KB in %zu", before / 1024, count, cacheBytes_ / 1024, cache.size());
}

bool Text::mixed(Font f, int size, std::string_view s) {
	TTF_Font* fnt = font(f, size);
	// A glyph's mark is in no font, so a string with glyphs is mixed too: it is put together from pieces like any other.
	return fnt && !textruns::allPrimary(s, [fnt](uint32_t cp) { return TTF_GlyphIsProvided32(fnt, cp) != 0; });
}

int Text::width(Font f, int size, std::string_view s) {
	if (s.empty()) return 0;
	std::string store;
	s = resolved(size, s, store);
	const int fs = fontKey(f, size);
	auto it = widths.find(KeyView{fs, s});
	if (it != widths.end()) return it->second;
	int w = 0, h = 0;
	if (TTF_Font* fnt = font(f, size)) {
		if (glyphtext::hasMarks(s)) { // the text between the glyphs, each measured as a string of its own, and the glyphs' fixed widths
			for (size_t done = 0; done < s.size();) {
				const size_t mark = std::min(glyphtext::findMark(s, done), s.size());
				w += width(f, size, s.substr(done, mark - done));
				if (mark >= s.size()) break;
				w += glyphWidth((glyphs::Button)glyphtext::markAt(s, mark), size);
				done = mark + glyphtext::kMarkBytes;
			}
		} else if (textruns::allPrimary(s, [fnt](uint32_t cp) { return TTF_GlyphIsProvided32(fnt, cp) != 0; })) {
			std::string str(s); // TTF_SizeUTF8 wants a terminated string; only a miss pays for the copy
			TTF_SizeUTF8(fnt, str.c_str(), &w, &h);
		} else {
			for (const textruns::Run& r : runs(fnt, f, size, s)) w += runWidth(r, fnt, f, size);
		}
	}
	if (widths.size() > 4000) widths.clear();
	widths.emplace(Key{fs, std::string(s)}, w);
	return w;
}

int Text::lineHeight(Font f, int size) {
	TTF_Font* fnt = font(f, size);
	return fnt ? TTF_FontHeight(fnt) : size;
}

int Text::lineHeight(Font f, int size, std::string_view s) {
	const int base = lineHeight(f, size);
	if (!glyphtext::hasMarks(s)) return base;
	std::string store;
	return base + glyphtext::glyphLineGrowth(resolved(size, s, store), size, base);
}

int Text::draw(Font f, int size, std::string_view s, float x, float y, Color c, Align a) {
	std::string store;
	const Entry* e = get(f, size, resolved(size, s, store));
	if (!e) return 0;
	if (a == Align::Center) x -= e->w / 2.0f;
	else if (a == Align::Right) x -= e->w;
	SDL_SetTextureColorMod(e->tex, c.r, c.g, c.b);
	const Uint8 alpha = mod.alpha < 1.0f ? c.withAlpha(std::max(0.0f, mod.alpha)).a : c.a;
	SDL_SetTextureAlphaMod(e->tex, alpha);
	SDL_FRect d{std::round(x * sx) + std::round(mod.dx * sx), std::round(y) + std::round(mod.dy), e->w * sx, (float)e->h};
	SDL_RenderCopyF(r, e->tex, nullptr, &d);
	for (const Glyph& g : e->glyphs) { // centred on the line; only a string with glyphs has any
		const int tall = glyphs::extent(family_, g.button, size).h;
		painter_->paintGlyph(family_, g.button, size, x + (float)g.x, std::round(y) + std::floor((float)(e->h - tall) / 2.0f), mod.dx, mod.dy, alpha);
	}
	return e->w;
}

int Text::fitPt(Font f, int size, std::string_view s, float room) {
	if (!textsize::large() || width(f, size, s) <= (int)room) return size;
	const int normal = textsize::normalPt(size);
	return width(f, normal, s) <= (int)room ? normal : size;
}

void Text::drawIn(Font f, int size, std::string_view s, Rect rc, Color c, Align a) {
	size = fitPt(f, size, s, rc.w);
	std::string fit = ellipsize(f, size, s, (int)rc.w);
	float y = rc.cy() - lineHeight(f, size) / 2.0f;
	float x = a == Align::Left ? rc.x : a == Align::Center ? rc.cx() : rc.right();
	draw(f, size, fit, x, y, c, a);
}

std::string Text::ellipsize(Font f, int size, std::string_view s, int maxW) {
	if (width(f, size, s) <= maxW) return std::string(s);
	static constexpr std::string_view dots = "…";
	size_t lo = 0, hi = s.size();
	// Binary search on byte length, snapping to character boundaries.
	while (lo < hi) {
		size_t mid = (lo + hi + 1) / 2;
		while (mid < s.size() && isContinuation((unsigned char)s[mid])) mid++;
		std::string cand(s.substr(0, mid));
		cand += dots;
		if (width(f, size, cand) <= maxW) lo = mid;
		else hi = prevChar(s, mid);
	}
	std::string out(s.substr(0, lo));
	while (!out.empty() && out.back() == ' ') out.pop_back();
	return out + std::string(dots);
}

std::vector<std::string> Text::wrap(Font f, int size, std::string_view s, int maxW, int maxLines, bool measureWhole) {
	textwrap::Wrapper w([&](std::string_view t) { return width(f, size, t); }, s, maxW, maxLines > 0 ? (size_t)maxLines : 0, measureWhole || mixed(f, size, s));
	w.step();
	std::vector<std::string> lines = w.lines();
	if (w.truncated() && !lines.empty()) lines.back() = ellipsize(f, size, lines.back() + " …", maxW);
	return lines;
}
