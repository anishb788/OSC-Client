// SPDX-License-Identifier: GPL-3.0-or-later
// Every font size in the app (M4 Increment 8): pick a role, pt() gives its point size times the global scale. No size is written anywhere else
// (tools/textsize_check.sh). Header only and SDL-free, so the pure layouts and their host tests use it too.
//
// Large text (M4 Increment 9): App::init sets the scale once from the saved "textSize", after Settings::load and before anything measures text,
// and it never changes while the app runs (a new choice applies on the next start). A fixed box that has to grow with the text takes box().
#pragma once
#include <atomic>
#include <cmath>

namespace textsize {

// In order of size. The names say what the size is mostly used for.
enum class Role {
	Tiny,        // 11: the "UPDATE" tag, the exit-test run label
	Micro,       // 12: top bar badges, a Downloads note, the debug overlay, the network test log
	Caption,     // 13: chips, second lines in rows, status lines, captions under a button, section labels
	Hint,        // 14: bottom bar hints, muted second lines, notes, licence text
	Body,        // 15: body text, sort pills, small buttons
	Item,        // 16: names in rows, buttons in rows, toast titles
	Control,     // 17: navigation buttons, headings in Help, dialog messages
	Emphasis,    // 18: empty-screen messages, names in lists, the default button label
	Prominent,   // 19: the Search button on Home, the search field prompt, the playing track
	Action,      // 20: the primary button on Detail, the typed search text, keyboard letters
	DialogTitle, // 22
	ScreenTitle, // 24: the top bar title, an app's name on Detail
	Headline,    // 26: the catalog error, the Credits title
	Logo         // 40: the name on the loading screen
};

constexpr int basePt(Role r) { // the Normal size
	switch (r) {
	case Role::Tiny: return 11;
	case Role::Micro: return 12;
	case Role::Caption: return 13;
	case Role::Hint: return 14;
	case Role::Body: return 15;
	case Role::Item: return 16;
	case Role::Control: return 17;
	case Role::Emphasis: return 18;
	case Role::Prominent: return 19;
	case Role::Action: return 20;
	case Role::DialogTitle: return 22;
	case Role::ScreenTitle: return 24;
	case Role::Headline: return 26;
	case Role::Logo: return 40;
	}
	return 15;
}

// Atomic: the install worker measures the Replace question (install/Messages.cpp) while only the main thread sets the scale.
inline std::atomic<float> gScale{1.0f};
inline float scale() { return gScale.load(std::memory_order_relaxed); }
inline void setScale(float s) { gScale.store(s, std::memory_order_relaxed); }

inline constexpr float kLargeScale = 1.2f; // "Text size: Large"
inline bool large() { return scale() > 1.0f; }
// A layout measure: `normal` at Normal, `largeValue` with Large text.
inline float box(float normal, float largeValue) { return large() ? largeValue : normal; }
// The Normal size of a size that pt() gave: what a label that only fits at Normal is drawn with (Text::fitPt).
inline int normalPt(int scaled) { return (int)std::lround((float)scaled / scale()); }

inline int pt(Role r) { return (int)std::lround((float)basePt(r) * scale()); }

// Sizes of the pictograms on buttons that carry no label (PillSpec::fontSize sizes the icon too, at 1.15 times). They are not text and do not scale.
inline constexpr int kIconScroll = 13; // the small up / down arrows of Detail's description
inline constexpr int kIconSmall = 16;  // icon capsules (Downloads' rows)
inline constexpr int kIconArrow = 18;  // arrow buttons
inline constexpr int kIconList = 22;   // the player's track list button
inline constexpr int kIconPlayer = 24; // previous, next, play mode
inline constexpr int kIconPlay = 28;   // play / stop

} // namespace textsize
