// SPDX-License-Identifier: GPL-3.0-or-later
// The Music screen's model and layout (M4 Increment 6). Pure logic with no drawing, host-tested: where the player's controls sit, what each does,
// which are usable, how the D-pad moves between them and how a volume slider maps a pointer to a value. The screen is screens/MusicScreen.cpp.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "core/Types.h"

namespace player {
// A fixed layout. With Large text the column is wider at 4:3, and the name box and the volume labels are bigger.

// The controls: the track name and the list button (both open the picker), previous, play / stop, next, the play mode, the two volume rows
// (each one D-pad target) and the bottom bar's Back. None = there is nothing that way.
enum class Ctl { None, Name, List, Prev, Play, Next, Mode, Music, Sfx, Back };

// A volume row: speaker, label, slider and - value +.
struct VolumeRects { Rect card, icon, label, track, minus, value, plus; };
struct Layout {
	Rect name, list;
	Rect prev, play, next, mode, modeLabel;
	VolumeRects music, sfx;
};
// For a W x H screen; the column is the Settings one, between the bars, and nothing scrolls.
Layout layout(float W, float H);

inline constexpr float kThumbW = 14, kThumbH = 30; // the slider's handle, a small rounded rectangle
// Where a pointer takes hold of a slider: the track, taller and a little longer than it is drawn.
Rect sliderHit(const VolumeRects& v);
// The handle's centre for a value of 0..10, and the value nearest a pointer at px (clamped to 0..10).
float thumbCentre(const Rect& track, int value);
int sliderValueAt(const Rect& track, float px);

// Without music only the sound effects row and Back work; previous and next also need a second track.
bool enabled(Ctl c, bool hasMusic, int playable);
// Where `dir` (one BTN_ direction) leads from `c`; None = nowhere (on a volume row, left and right then change the value).
Ctl neighbor(Ctl c, uint32_t dir);

struct Hooks {
	std::function<bool()> hasMusic;
	std::function<int()> playable;
	std::function<void()> togglePlay, previous, next, openPicker; // togglePlay is the music on / off switch, as button 1 is
};
// A or a click on the name, the list button, previous, play / stop or next. False (and nothing is done) when that control is not usable.
// (The play mode and the volumes go through their row models, ui/SettingsRows.h.)
bool press(Ctl c, const Hooks& h);

} // namespace player
