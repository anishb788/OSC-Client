// SPDX-License-Identifier: GPL-3.0-or-later
// Button glyphs (M5 H6a): small pictures of a controller's buttons that sit inside a line of text. The Wii Remote's are the project owner's
// art (assets/glyphs), except the pointer and B, which are the cursor's hand and B button (assets/cursors) with their shadows, so the two
// match. All are embedded, decoded once, and area-averaged down to the size of the text they sit in.
#pragma once
#include <SDL.h>

namespace glyphs {

// M4 12 / M5 12b add the Classic and GameCube pads here, with their own buttons.
enum class ControllerFamily { WiiRemote };
enum class Button { Point, A, B, Plus, Minus, One, Two, Home, DPad };
inline constexpr int kButtons = 9;

// For logs, tests and accessibility; also the plain-text form of a glyph.
const char* glyphName(ControllerFamily family, Button button);

// Each button's size, as a factor of the text's base glyph height (textHeight), indexed by Button. Unequal like the Remote's own buttons
// (the user, M5 H6a): A large, +, - and HOME small, 1 and 2 between. Tune here.
inline constexpr float kSize[kButtons] = {
	1.00f, // Point
	1.25f, // A
	1.00f, // B
	0.80f, // +
	0.80f, // -
	1.00f, // 1
	1.00f, // 2
	0.80f, // HOME
	1.25f, // D-pad
};
// The base: 20 and 24 px at the Help table's sizes, like its key caps.
int textHeight(int textPt);

// The glyph's box in layout px beside text of `textPt` points (textsize::pt). `h` is the height of the button's face, to be centred on the
// line (the large ones are taller than the text, so a line holding one grows); `w` is the face's width and a little room for its shadow,
// which may also reach below the box.
struct Extent { int w, h; };
Extent extent(ControllerFamily family, Button button, int textPt);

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
