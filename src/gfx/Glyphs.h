// SPDX-License-Identifier: GPL-3.0-or-later
// Button glyphs (M5 H6a): small pictures of a controller's buttons that sit inside a line of text. The Wii Remote's are the project owner's
// art (assets/glyphs), except the pointer and B, which are the cursor's hand and B button (assets/cursors) with their shadows, so the two
// match. All are embedded, decoded once, and area-averaged down to the size of the text they sit in.
#pragma once
#include <SDL.h>

#include "gfx/GlyphText.h"

namespace glyphs {

// What gfx/Text draws the glyphs of a string with (Gfx).
class Painter {
public:
	virtual ~Painter() = default;
	// False when the glyph can't be drawn at this size: the text then writes the button's name in brackets.
	virtual bool hasGlyph(ControllerFamily family, Button button, int textPt) = 0;
	// The face's top left at (x, y), moved by `offset` (layout px), at `alpha`.
	virtual void paintGlyph(ControllerFamily family, Button button, int textPt, float x, float y, float dx, float dy, Uint8 alpha) = 0;
};

// A glyph at its drawn size. The face's top left (the box's top left) is at (faceX, faceY) of the surface, in output px.
struct Picture {
	SDL_Surface* surface = nullptr; // RGBA32; the caller frees it
	int faceX = 0, faceY = 0;
};

// The decoded pictures.
class Art {
public:
	Art() = default;
	Art(const Art&) = delete;
	Art& operator=(const Art&) = delete;
	~Art() { clear(); }

	bool load(); // false if a picture would not decode (that glyph then draws nothing)
	void clear();
	// The glyph for text of `textPt` points, squeezed across by `sx` (640.0f / 854 on the Wii's 16:9) so it is drawn 1:1.
	Picture rasterize(ControllerFamily family, Button button, int textPt, float sx = 1.0f) const;
	// The face inside a decoded picture, in its own px (empty if it did not load).
	SDL_Rect face(Button button) const { return masters_[(int)button].face; }
	// The decoded picture the face is in (null if it did not load).
	const SDL_Surface* master(Button button) const { return masters_[(int)button].img; }

private:
	struct Master {
		SDL_Surface* img = nullptr;
		SDL_Rect face{0, 0, 0, 0};
	};
	Master masters_[kButtons];
};

} // namespace glyphs
