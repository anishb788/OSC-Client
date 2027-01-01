// SPDX-License-Identifier: GPL-3.0-or-later
// Button glyphs inside text (M5 H6b): the buttons, their names and box sizes, and the {btn:NAME} placeholders of translatable strings. Pure and
// header only, so the text layouts, the Replace fit check, core/I18n and the host tests use it without SDL.
//
// A string from the text table writes a button as {btn:B}. The table turns that into a mark (encode), one character that gfx/Text draws as the
// glyph: no font has it, a wrap or an ellipsis can't split it, and text from elsewhere (a catalog's app name or description) that happens to
// spell "{btn:B}" stays as it is written. plain() gives a string's text form ("Press [B] to cancel") for logs and tests.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace glyphs {

// M4 12 / M5 12b add the Classic and GameCube pads here, with their own buttons.
enum class ControllerFamily { WiiRemote };
enum class Button { Point, A, B, Plus, Minus, One, Two, Home, DPad };
inline constexpr int kButtons = 9;

// For logs, tests and accessibility; also the plain-text form of a glyph.
inline const char* glyphName(ControllerFamily, Button button) {
	static constexpr const char* kNames[kButtons] = {"Point", "A", "B", "+", "-", "1", "2", "HOME", "D-pad"};
	return kNames[(int)button];
}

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
inline int textHeight(int textPt) { return 2 * (int)std::lround((float)textPt * 0.75f); }
inline int faceHeight(Button button, int textPt) { return (int)std::lround((float)textHeight(textPt) * kSize[(int)button]); }

// The faces of the cursor pack's hand and B button, in their own px (glyph_test checks them against the images).
inline constexpr int kHandW = 37, kHandH = 52, kBW = 36, kBH = 50;

// The glyph's box in layout px beside text of `textPt` points (textsize::pt). `h` is the height of the button's face, to be centred on the
// line (the large ones are taller than the text, so a line holding one grows); `w` is the face's width and a little room for its shadow,
// which may also reach below the box.
struct Extent { int w, h; };
inline Extent extent(ControllerFamily, Button button, int textPt) {
	const int h = faceHeight(button, textPt);
	if (button == Button::Point) return {(int)std::lround((float)h * kHandW / kHandH) + 1, h};
	if (button == Button::B) return {(int)std::lround((float)h * kBW / kBH) + 1, h};
	return {h + (int)std::lround((float)h * 0.08f), h};
}

// The clear space a line keeps above and below a glyph's face `h` px tall: the most its shadow reaches past the face (widget_test draws every
// glyph at every text size and checks that nothing leaves the line).
inline int shadowRoom(int h) { return 2 + (h >= 24) + (h >= 37); }

} // namespace glyphs

namespace glyphtext {

using glyphs::Button;

// The names a placeholder can use, indexed by Button.
inline constexpr std::string_view kPlaceholders[glyphs::kButtons] = {"POINT", "A", "B", "PLUS", "MINUS", "1", "2", "HOME", "DPAD"};

// A button's mark: the noncharacter U+FDD0 + its number, in UTF-8 (EF B7 90 ..).
inline constexpr uint32_t kFirstMark = 0xFDD0;
inline bool isMark(uint32_t cp) { return cp >= kFirstMark && cp < kFirstMark + glyphs::kButtons; }
inline std::string mark(Button b) { return {'\xEF', '\xB7', (char)(0x90 + (int)b)}; }
inline constexpr size_t kMarkBytes = 3;

// The button whose mark starts at s[at], or -1.
inline int markAt(std::string_view s, size_t at) {
	if (at + kMarkBytes > s.size() || s[at] != '\xEF' || s[at + 1] != '\xB7') return -1;
	const int b = (unsigned char)s[at + 2] - 0x90;
	return b >= 0 && b < glyphs::kButtons ? b : -1;
}

// Where the next mark starts, at or after `from` (npos: none).
inline size_t findMark(std::string_view s, size_t from = 0) {
	for (size_t at = s.find('\xEF', from); at != std::string_view::npos; at = s.find('\xEF', at + 1))
		if (markAt(s, at) >= 0) return at;
	return std::string_view::npos;
}
inline bool hasMarks(std::string_view s) { return findMark(s) != std::string_view::npos; }

// The name of the placeholder that starts at s[at] ("{btn:NAME}", NAME of letters, digits and '_'); `end` is then just past it. Empty: none.
inline std::string_view placeholderAt(std::string_view s, size_t at, size_t& end) {
	constexpr std::string_view open = "{btn:";
	if (s.substr(at, open.size()) != open) return {};
	size_t i = at + open.size();
	while (i < s.size() && ((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_')) i++;
	if (i >= s.size() || s[i] != '}' || i == at + open.size()) return {};
	end = i + 1;
	return s.substr(at + open.size(), i - at - open.size());
}

// The button a placeholder name means, or -1.
inline int buttonNamed(std::string_view name) {
	for (int i = 0; i < glyphs::kButtons; i++)
		if (kPlaceholders[i] == name) return i;
	return -1;
}

// `s` without the noncharacters U+FDD0..U+FDEF, the range the marks are in. Every text that comes from outside the text table (the catalog, an app's
// meta.xml, file and folder names, typed text, a lang file's own characters) goes through this before it can be drawn, so only a {btn:} placeholder
// makes a glyph. Taking one out never leaves another behind: the bytes around it are looked at again.
inline std::string stripReserved(std::string_view s) {
	std::string out;
	out.reserve(s.size());
	for (char c : s) {
		out += c;
		const size_t n = out.size();
		if (n >= 3 && out[n - 3] == '\xEF' && out[n - 2] == '\xB7' && (unsigned char)c >= 0x90 && (unsigned char)c <= 0xAF) out.resize(n - 3);
	}
	return out;
}

// A folder or app name that came from the card, a job or a record, made fit to show: it can't draw a button (M5 H6b).
inline std::string shownDir(std::string_view dir) { return stripReserved(dir); }

// The height of a line of the built-in font at `textPt`, without SDL (widget_test checks it against the real font). For code that can't ask Text.
inline int fontLineHeight(int textPt) { return (textPt * 7 + 4) / 5; } // its line skip: 1.4 times the size, rounded up

// `s` with every {btn:NAME} replaced: a known name by its mark, an unknown one by "[NAME]". "{{" (a literal brace in a trf text) is left alone.
inline std::string encode(std::string_view s) {
	std::string out;
	out.reserve(s.size());
	for (size_t i = 0; i < s.size();) {
		if (s[i] == '{' && i + 1 < s.size() && s[i + 1] == '{') {
			out += "{{";
			i += 2;
			continue;
		}
		size_t end = 0;
		const std::string_view name = s[i] == '{' ? placeholderAt(s, i, end) : std::string_view();
		if (name.empty()) {
			out += s[i++];
			continue;
		}
		const int b = buttonNamed(name);
		if (b >= 0) out += mark((Button)b);
		else out.append("[").append(name).append("]");
		i = end;
	}
	return out;
}

// The text form of `s` (with marks or placeholders): each button as its name in brackets.
inline std::string plain(std::string_view s, glyphs::ControllerFamily family = glyphs::ControllerFamily::WiiRemote) {
	const std::string enc = encode(s);
	std::string out;
	out.reserve(enc.size());
	for (size_t i = 0; i < enc.size();) {
		const int b = markAt(enc, i);
		if (b < 0) {
			out += enc[i++];
			continue;
		}
		out.append("[").append(glyphs::glyphName(family, (Button)b)).append("]");
		i += kMarkBytes;
	}
	return out;
}

// The height a line holding `s` needs for its glyphs at `textPt` (0: it has none).
inline int glyphLineHeight(std::string_view s, int textPt) {
	int most = 0;
	for (size_t at = findMark(s); at != std::string_view::npos; at = findMark(s, at + kMarkBytes)) {
		const int h = glyphs::extent(glyphs::ControllerFamily::WiiRemote, (Button)markAt(s, at), textPt).h;
		most = std::max(most, h + 2 * glyphs::shadowRoom(h));
	}
	return most;
}

// The px a line of height `base` grows by to hold the glyphs of `s` (an even number, 0 when they fit): what Text::lineHeight adds.
inline int glyphLineGrowth(std::string_view s, int textPt, int base) {
	const int need = glyphLineHeight(s, textPt);
	return need > base ? (need - base + 1) / 2 * 2 : 0;
}

} // namespace glyphtext
