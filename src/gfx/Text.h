#pragma once
#include "gfx/TextSize.h"
#include <SDL_ttf.h>

#if defined(OPENSHOP_TESTS) && OPENSHOP_TESTS
#include <functional>
#endif
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/Types.h"
#include "gfx/Glyphs.h"
#include "gfx/TextRuns.h"
#include "platform/Mem2.h"

enum class Font { Medium, Bold };
enum class Align { Left, Center, Right };

// Text rendering with a texture cache. Strings are rendered once in white and
// tinted at draw time, so the same string in different colors shares a texture.
//
// Characters the built-in font lacks (M4 14 and 15): such a string is split into runs, each drawn with the first of the chain that has its
// characters: the built-in font, the fallback font file, then a box drawn here. A string the built-in font covers takes the one-piece path.
//
// Button glyphs (M5 H6b): a button's mark in a string (gfx/GlyphText.h; {btn:NAME} in the text table) is a run of its own, of the glyph's fixed
// width. The string's texture leaves that room blank and the glyph is painted over it in its own colours, faded with the text. A glyph that can't
// be painted is written as its name in brackets. The large glyphs are taller than a line of text: they are centred on it and reach past it above
// and below, never clipped by the text; whoever stacks lines asks lineHeight(f, size, line) and bleed() to make the room.
class Text {
public:
	bool init(SDL_Renderer* r, float scaleX = 1.0f);
	void shutdown();
	// The fallback font file (M4 15). The first time a string needs it the file is read into memory (MEM2 on the Wii), once (FreeType reading
	// glyphs from the SD card as it goes was far slower); it is then opened once per size, and bold is synthesized. A file that is
	// missing, cannot be read or is not a font logs one line and its characters are boxes. A size that will not open (no memory, say) shows boxes
	// and is tried again later, less and less often; only a file that opens at no size is given up. "" (the default) = no fallback. Drops everything cached.
	void setFallbackPath(std::string path);
	void endFrame(); // evicts textures not used recently

	// What paints the glyphs (the app's Gfx), and the controller whose buttons they are. None (the default) = bracketed names. Drops everything cached.
	void setGlyphs(glyphs::Painter* painter, glyphs::ControllerFamily family = glyphs::ControllerFamily::WiiRemote);

	// Gfx::mod for text: moves and fades what draw() draws.
	DrawMod mod;

	int width(Font f, int size, std::string_view s);
	int lineHeight(Font f, int size);
	// The height a line holding `s` needs: lineHeight(f, size), more (by an even number of px) when a glyph in it is taller.
	int lineHeight(Font f, int size, std::string_view s);
	// How far that line reaches above (and below) the font's line box: what to add to draw()'s y when stacking grown lines. 0 without a tall glyph.
	int bleed(Font f, int size, std::string_view s) { return (lineHeight(f, size, s) - lineHeight(f, size)) / 2; }

	// (x, y) is the top-left of the line box (or top-center / top-right per align).
	// Returns the drawn width.
	int draw(Font f, int size, std::string_view s, float x, float y, Color c, Align a = Align::Left);
	// Large text (M4 9): the size a single-line label is drawn at. `size`, unless it would be cut in `room` px there and fits whole at its Normal size,
	// which is then returned. Always `size` at Normal. drawIn() applies it itself; code that measures or cuts a label first asks here.
	int fitPt(Font f, int size, std::string_view s, float room);
	// Draws s vertically centered in rc, ellipsized to fit (at fitPt's size).
	void drawIn(Font f, int size, std::string_view s, Rect rc, Color c, Align a = Align::Left);

	// Text textures are an LRU bounded by kByteBudget (estimated from w*h*4) as well as by age; see endFrame().
	static constexpr size_t kByteBudget = 8u << 20;
	size_t cacheBytes() const { return cacheBytes_; }
	size_t cacheCount() const { return cache.size(); }
	size_t widthCount() const { return widths.size(); }

	std::string ellipsize(Font f, int size, std::string_view s, int maxW);
	// True when s has a character the built-in font lacks, so it is put together from runs. A wrap of such a string measures whole lines
	// near the edge at both text sizes: word sums run a pixel or two short of a line built from several fonts.
	bool mixed(Font f, int size, std::string_view s);
	std::vector<std::string> wrap(Font f, int size, std::string_view s, int maxW, int maxLines = 0, bool measureWhole = textsize::large());

#if defined(OPENSHOP_TESTS) && OPENSHOP_TESTS
	std::function<bool(int)> failOpen; // tests: true = opening the fallback at this size fails
	Uint32 testTicks = 0;              // tests: added to the clock the retries go by
#endif

private:
	struct Glyph { glyphs::Button button; int x; }; // x: from the string's left, in layout px
	struct Entry { SDL_Texture* tex; int w, h; Uint32 lastUsed; std::vector<Glyph> glyphs; };
	// Cache keys: font+size and the text. Lookups use the view type (heterogeneous lookup), so a cache hit, which is
	// nearly every call, allocates nothing; only a miss builds a std::string.
	struct Key { int fs; std::string s; };
	struct KeyView { int fs; std::string_view s; };
	struct KeyHash {
		using is_transparent = void;
		size_t operator()(const KeyView& k) const { return std::hash<std::string_view>{}(k.s) ^ (size_t(k.fs) * 0x9E3779B1u); }
		size_t operator()(const Key& k) const { return (*this)(KeyView{k.fs, k.s}); }
	};
	struct KeyEq {
		using is_transparent = void;
		template <class A, class B> bool operator()(const A& a, const B& b) const { return a.fs == b.fs && std::string_view(a.s) == std::string_view(b.s); }
	};
	// The chain is part of the key: what a string looks like depends on which fonts stand behind the built-in one.
	int fontKey(Font f, int size) const { return chain_ * 100000 + (int)f * 1000 + size; }
	TTF_Font* font(Font f, int size);
	TTF_Font* fallback(Font f, int size); // null when there is none
	void readFallback();
	void fallbackLost(const char* why); // logs the one line
	// The fallback at one size. A null font = it would not open; `fails` counts the attempts and `retryAt` is when the next one is due.
	struct Sized { TTF_Font* font = nullptr; int fails = 0; Uint32 retryAt = 0; };
	void openFallback(int size, Sized& s);
	void retryFallback(); // once per frame
	Uint32 ticks() const;
	void dropRendered(); // every cached texture and width
	std::vector<textruns::Run> runs(TTF_Font* primary, Font f, int size, std::string_view s);
	int runWidth(const textruns::Run& run, TTF_Font* primary, Font f, int size);
	SDL_Surface* render(TTF_Font* primary, Font f, int size, std::string_view s);
	// `s`, with the marks of the glyphs that can't be painted at `size` written as bracketed names (in `store`, only then).
	std::string_view resolved(int size, std::string_view s, std::string& store);
	int glyphWidth(glyphs::Button button, int size) const { return glyphs::extent(family_, button, size).w; }
	// A string with glyphs, put together piece by piece; `at` receives where each glyph goes.
	SDL_Surface* renderGlyphs(TTF_Font* primary, Font f, int size, std::string_view s, std::vector<Glyph>& at);
	void flush();
	const Entry* get(Font f, int size, std::string_view s);

	SDL_Renderer* r = nullptr;
	float sx = 1.0f;
	glyphs::Painter* painter_ = nullptr;
	glyphs::ControllerFamily family_ = glyphs::ControllerFamily::WiiRemote;
	std::unordered_map<int, TTF_Font*> fonts;
	std::string fallbackPath_;
	mem2::Buffer fallbackData_;                    // the file, once read; every size below points into it
	bool fallbackRead_ = false;
	std::unordered_map<int, Sized> fallbacks_; // by size
	bool fallbackFailed_ = false;              // the file is given up: the one log line has been written
	bool everOpened_ = false, recovered_ = false;
	int chain_ = 0;
	std::unordered_map<Key, Entry, KeyHash, KeyEq> cache;
	std::unordered_map<Key, int, KeyHash, KeyEq> widths; // measuring shapes text, so memoize it
	size_t cacheBytes_ = 0;
	Uint32 frame = 0;
};
