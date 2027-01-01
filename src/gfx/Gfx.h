#pragma once
#include <functional>
#include <unordered_map>
#include <vector>

#include "core/Types.h"
#include "gfx/Glyphs.h"
#include "gfx/Theme.h"

enum class Icon { ChevronLeft, ChevronRight, Search, Download, Warning, Note, Close, Refresh,
	// Package is a stroke icon (My apps); the rest are filled category pictograms drawn in the accent blue on Home.
	Package, Gamepad, Cartridge, Wrench, Play, Sparkle, Grid,
	// Toast badges (M3 Increment 9a): white glyphs on a glossy rounded square.
	Check, Info,
	// Delete pill (M3 Increment 12): a bin outline.
	Trash,
	// Settings rows (M4 Increment 4a): flat filled icons in the icon blue, no badge. Help is a filled circle with the "?" cut out of it; Heart is filled.
	Help, Heart,
	// Increment 28: the "Show apps on" row, a flat filled SD card (a clipped corner and three contacts).
	Storage,
	// Increment 28a: the "Check downloads" row, a flat download arrow over a tick.
	Checksum,
	// Increment 27: the two Catalog rows, flat: a filed-away box (deprecated apps) and an upright console on its stand (apps for other consoles).
	Deprecated, Console,
	// Increment 2: the "Debug overlay" row, a flat bar chart (three rising bars on a baseline).
	Chart,
	// Increment 6, the music player: previous / next track (a bar and two triangles), stop, the track list, a speaker, and the three play modes
	// (an arrow, two crossing arrows, a loop around a "1"). Play (above) is the play button.
	Prev, Next, Stop, List, Speaker, ModeOrder, ModeShuffle, ModeOne,
	// Increment 9: the "Text size" row, a large and a small "T".
	TextSize,
	// M5 H1a, the bold glyphs of the square top-bar buttons: Refresh and Settings (Downloads keeps Download).
	SquareRefresh, SquareSettings };

class Gfx : public glyphs::Painter {
public:
	bool init(bool widescreen, int pcWindowScale);
	void shutdown();

	void beginFrame();
	// Presents the frame. Without vsync (the renderer fell back), waits first so frames stay at most 60 a second.
	void endFrame();
	bool vsync() const { return vsync_; }

	int width() const { return W; }
	// Horizontal squeeze from layout to output (854 -> 640 for anamorphic 16:9 on Wii).
	float scaleX() const { return sx; }
	int height() const { return H; }
	SDL_Renderer* renderer() const { return r; }
	// Textures created by maskTexture (circles, icons) so far; stays flat once the UI has been drawn.
	int masksCreated() const { return masks; }

	// Moves and fades everything drawn from now on, until it is set back (DrawMod{}): the entrance and the page slide. The offset is
	// rounded to whole output pixels; clip rects are not moved. Text has its own copy (set both, as PosedDraw does).
	DrawMod mod;

	void fillRect(Rect rc, Color c);
	void gradientV(Rect rc, Color top, Color bottom);
	void fillRoundRect(Rect rc, float radius, Color c);
	// Opaque rounded rect with a border of width bw.
	// The one drawing helper behind every button (see theme::Gloss): outline, vertical gradient, bottom edge and shine
	// band inside a rounded rect. `hover` (0..1) eases the colours toward the preset's hover colour and the outline
	// toward the accent (or toward white for presets with outlineToWhite). The outline is a whole number of output
	// pixels on every side. The shadow and focus glow stay with the caller (pillButton). Built from textured corners
	// plus two SDL_RenderGeometry calls: no per-frame texture creation.
	void glossyRoundRect(Rect rc, float radius, const theme::Gloss& gloss, float hover = 0.0f);
	struct GradStop { float t; Color c; };
	// Fills the rounded rect with a vertical gradient through `stops` (t ascending in 0..1; two stops with the same t make
	// a hard step) using one SDL_RenderGeometry call. The edge is not anti-aliased: draw it over a matching border.
	void gradientRoundRect(Rect rc, float radius, const GradStop* stops, int n);
	void roundRectBorder(Rect rc, float radius, float bw, Color border, Color fill);
	// Only the outline, `width` px wide inside `rc`, with soft edges (the moving focus ring). One SDL_RenderGeometry call from arrays
	// on the stack: no texture, no allocation.
	void roundRectRing(Rect rc, float radius, float width, Color c);
	void softShadow(Rect rc, float radius, float strength = 1.0f);
	// Round shapes are for decoration only: page-indicator dots and the spinner's dots. Buttons are never circles:
	// every button is a capsule or a rounded rectangle (pillButton / arrowButton), so do not add circular buttons.
	void circle(float cx, float cy, float radius, Color c);
	void icon(Icon kind, Rect rc, Color c);
	// The pointing hand (assets/cursors) with its fingertip at (x, y), turned `deg` degrees clockwise about it (core/Tilt.h); while `scrolling`, the B button
	// centred there instead, always upright.
	void cursor(float x, float y, bool scrolling = false, float deg = 0.0f);
	// An arrow with an open V head from (x0, y0) to its tip (x1, y1): a dark stroke with a white rim, soft edges. Two SDL_RenderGeometry calls from
	// arrays on the stack: no texture, no allocation.
	void arrow(float x0, float y0, float x1, float y1);
	// Loads the four cursor images (hand and B button, image and shadow). init() does it once; public for the host test.
	void loadCursors();
	// Test hook: forgets one image (0 = the hand, 1 = the B button) as if it had failed to load.
	void dropCursorForTest(int shape) {
		if (cursors[shape][0].tex) SDL_DestroyTexture(cursors[shape][0].tex);
		cursors[shape][0] = {};
	}
	int cursorTextures() const { return cursorsMade; } // textures loadCursors has created; drawing creates none
	// M5 H6a: a button glyph with its face's top left at (x, y): the box of glyphs::extent(). Its texture is made the first time it is
	// drawn at a size, then kept.
	bool glyph(glyphs::ControllerFamily family, glyphs::Button button, int textPt, float x, float y);
	// The same for a glyph inside a line of text (gfx/Text), which carries its own offset and alpha in place of `mod`.
	bool hasGlyph(glyphs::ControllerFamily family, glyphs::Button button, int textPt) override;
	void paintGlyph(glyphs::ControllerFamily family, glyphs::Button button, int textPt, float x, float y, float dx, float dy, Uint8 alpha) override;
	// Decodes the glyph pictures. init() does it once; public for the host test.
	void loadGlyphs();
	int glyphTextures() const { return (int)glyphs_.size() - glyphFailures(); }
	// The glyphs whose texture could not be made: each is remembered until the pictures are loaded again.
	int glyphFailures() const {
		int n = 0;
		for (const auto& [k, g] : glyphs_) n += g.tex == nullptr;
		return n;
	}
	void spinner(float cx, float cy, float radius, double time, Color c);
	void background();

	void drawTexture(SDL_Texture* tex, Rect dst, Color tint = {}, const SDL_Rect* src = nullptr);

	void pushClip(Rect rc);
	void popClip();

	// Creates an anti-aliased alpha mask from a signed distance function
	// (negative inside, in pixels). Result is white; tint when drawing.
	SDL_Texture* maskTexture(int w, int h, const std::function<float(float, float)>& sdf);

	// Test hook (tests/gfx_test.cpp): draw into a caller-owned (software) renderer with a chosen squeeze, without a
	// window. Never called by the app; the caller destroys the renderer itself.
	void attachForTest(SDL_Renderer* renderer, int w, int h, float scale) { r = renderer; W = w; H = h; sx = scale; }

	// Pre-creates the corner masks for radii 1..maxRadius so the first hover of a big capsule does not build a
	// texture mid-frame on the Wii.
	void prewarmCircles(int maxRadius);

private:
	bool vsync_ = true;
	Uint64 lastPresent_ = 0; // the last present's time, for the frame cap
	struct Snapped { int x0, x1, y0, y1, rad, rx, ry; };
	Snapped snap(Rect rc, float radius) const;
	// The mod's offset in output pixels, and a colour as the mod's alpha leaves it.
	int offX() const { return (int)std::lround(mod.dx * sx); }
	int offY() const { return (int)std::lround(mod.dy); }
	Color faded(Color c) const { return mod.alpha < 1.0f ? c.withAlpha(std::max(0.0f, mod.alpha)) : c; }
	SDL_FRect map(Rect rc) const { return {rc.x * sx + (float)offX(), rc.y + (float)offY(), rc.w * sx, rc.h}; }
	struct GlyphTex { SDL_Texture* tex; int w, h, faceX, faceY; };
	SDL_Texture* circleTexture(int radius);
	SDL_Texture* iconTexture(Icon kind, int size);

	int masks = 0;
	SDL_Window* win = nullptr;
	SDL_Renderer* r = nullptr;
	int W = 640, H = 480;
	float sx = 1.0f;
	std::unordered_map<int, SDL_Texture*> circles;
	std::unordered_map<int, SDL_Texture*> icons;
	const GlyphTex* glyphTexture(glyphs::ControllerFamily family, glyphs::Button button, int textPt); // made once; null if it can't be
	void copyGlyph(const GlyphTex& g, float x, float y, int ox, int oy, Uint8 alpha);
	glyphs::Art glyphArt_;
	std::unordered_map<int, GlyphTex> glyphs_; // by button and text size
	SDL_Texture* bgTex = nullptr;
	struct Cursor { SDL_Texture* tex = nullptr; int hotX = 0, hotY = 0, w = 0, h = 0; };
	Cursor cursors[2][2]; // [hand, B button][image, shadow]
	int cursorsMade = 0;
	std::vector<SDL_Rect> clips;
};
