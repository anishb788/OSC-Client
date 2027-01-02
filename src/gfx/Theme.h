#pragma once
#include "core/Types.h"

// Visual language: bright white surfaces, soft shadows, light-blue accents,
// rounded pill buttons. The UI's shapes are drawn procedurally (no ripped assets); the
// pointer images are the exception (assets/cursors).
namespace theme {
inline constexpr Color bgTop{255, 255, 255};
inline constexpr Color bgBottom{226, 233, 239};
inline constexpr Color stripe{120, 140, 160, 14};

inline constexpr Color accent{52, 190, 237};
inline constexpr Color accentDark{0, 148, 204};
inline constexpr Color accentSoft{222, 244, 253};
inline constexpr Color iconBlue{28, 155, 211}; // #1C9BD3: the flat category pictograms on Home
inline constexpr Color orange{217, 96, 11};    // #D9600B: the "N updates" badge

inline constexpr Color text{62, 68, 74};
inline constexpr Color textMuted{128, 136, 144};
inline constexpr Color white{255, 255, 255};

inline constexpr Color card{255, 255, 255};
inline constexpr Color border{202, 210, 218};
inline constexpr Color panel{243, 246, 249};
inline constexpr Color bar{234, 239, 244};
inline constexpr Color barLine{206, 214, 222};

inline constexpr Color warn{240, 146, 32};
// The HOME menu (M5 H14a, H14b): the dim over the screen, a battery's outline and the label of a slot with no Remote.
inline constexpr Color homeDim{30, 50, 70, 150};
inline constexpr Color batteryOutline{110, 120, 130};
inline constexpr Color slotEmpty{176, 184, 192};
inline constexpr Color ok{34, 148, 84}; // #229454: "Installed" (chips, the status capsule)
inline constexpr Color muted{150, 158, 166};

// Glossy button look (user decision 2026-11-24: every button is glossy, cards stay matte). Drawn by
// Gfx::glossyRoundRect: a vertical three-stop gradient (`mid` at 55 %), a white shine band over the top ~42 %, a
// darker 3 px bottom edge and a 1.5 px outline. Reference: the approved design canvas (.pill / .primary / .destructive).
struct Gloss {
	Color top, mid, bottom;    // gradient stops at 0 %, 55 %, 100 %
	Color border;              // outline; a hovered button eases it toward the accent, or toward white (outlineToWhite)
	Uint8 shineTop, shineBottom; // alpha of the white shine band at its top and bottom edge
	Color text;                // label and (unless overridden) icon colour
	Color textShadow;          // alpha 0 = none; Primary / Destructive get a subtle dark shadow for contrast
	Color hoverTo;             // the body eases this much toward hoverTo while hovered / focused
	float hoverAmount;
	bool outlineToWhite;       // coloured presets: a blue outline would vanish on a blue body, so they ease to white
};
inline constexpr Gloss glossNormal{{255, 255, 255}, {242, 246, 249}, {226, 233, 239}, {195, 205, 214}, 217, 0,
                                   text, {0, 0, 0, 0}, accentSoft, 0.6f, false};
inline constexpr Gloss glossPrimary{{108, 203, 242}, {28, 155, 211}, {11, 130, 184}, {11, 127, 179}, 140, 10,
                                    white, {0, 50, 80, 89}, white, 0.18f, true};
// The active sort pill / latched Shift key: the Primary blue, a shade deeper with a weaker shine, so it reads as
// "on" next to a Primary action button (Search's Shift key sits beside the Search key).
inline constexpr Gloss glossSelected{{70, 176, 224}, {16, 132, 188}, {6, 108, 158}, {5, 96, 142}, 90, 6,
                                     white, {0, 40, 70, 89}, white, 0.14f, true};
inline constexpr Gloss glossDestructive{{240, 138, 128}, {217, 58, 43}, {180, 35, 24}, {154, 30, 20}, 128, 10,
                                        white, {80, 10, 0, 89}, white, 0.18f, true};
// A button that can't be used (Detail's "Can't be installed" and "Installed" capsules, M3 Increment 9): the Normal shape with the
// colour drained, muted text and no shine. It still takes focus (so the D-pad stays on it) but does nothing when activated.
inline constexpr Gloss glossDisabled{{241, 244, 247}, {233, 238, 242}, {223, 229, 234}, {208, 215, 222}, 120, 0,
                                     {140, 148, 156}, {0, 0, 0, 0}, accentSoft, 0.3f, false};
// The fill of the inline progress capsule (progressCapsule in Widgets.h): the accent in the same glossy shape as a button, light enough
// for dark text on top of it.
inline constexpr Gloss glossProgress{{176, 232, 251}, {96, 206, 243}, {52, 190, 237}, {40, 160, 205}, 150, 10,
                                     {20, 50, 70}, {0, 0, 0, 0}, white, 0.1f, false};

// The "Installed" status capsule on Detail (M3 Increment 11): green, the same glossy shape as a button, white text and a check mark. It is a
// status, not an action: pillButton draws it with Pill::Installed and returns false for it (like Disabled), but it still takes focus.
inline constexpr Gloss glossInstalled{{142, 214, 164}, {44, 168, 98}, {28, 138, 76}, {24, 124, 68}, 130, 10,
                                      white, {0, 60, 20, 89}, white, 0.12f, true};

// The failure toast's badge (M3 Increment 9a): the warn orange in the same glossy shape, a glossy rounded square, never a circle.
inline constexpr Gloss glossWarning{{252, 196, 120}, {240, 146, 32}, {206, 110, 10}, {190, 100, 10}, 140, 10,
                                    white, {80, 40, 0, 89}, white, 0.18f, true};

// The square buttons of the top bar (M5 H1a): a pale blue body with a light cyan border, glossy like every button. The
// active one (Downloads while a job is in line) takes a deeper border.
inline constexpr Gloss glossSquare{{248, 253, 255}, {229, 245, 253}, {209, 236, 250}, {128, 208, 242}, 220, 0,
                                   accentDark, {0, 0, 0, 0}, {188, 230, 251}, 0.55f, false};
inline constexpr Gloss glossSquareActive{{248, 253, 255}, {229, 245, 253}, {209, 236, 250}, accentDark, 220, 0,
                                         accentDark, {0, 0, 0, 0}, {188, 230, 251}, 0.55f, false};
inline constexpr Color squareGlyph{24, 172, 230}; // #18ACE6: the bold cyan glyph
inline constexpr Color squareTrack{190, 220, 238}; // the progress strip's track on a square

// The toggle switch's track when it is off (M4 Increment 4a): the same glossy shape as a button, in a muted grey. On uses glossPrimary (#1C9BD3).
inline constexpr Gloss glossSwitchOff{{206, 213, 220}, {184, 192, 201}, {164, 173, 183}, {146, 155, 166}, 110, 0,
                                      white, {0, 0, 0, 0}, white, 0.1f, false};

// Every animation timing in the app (M4 Increments 17 and 18). tools/timing_check.sh finds a timing written anywhere else.
// Rates are the speed of an exponential approach (approach() in core/Types.h): larger is quicker. Seconds are whole durations.
#ifndef OPENSHOP_ANIMATIONS
#define OPENSHOP_ANIMATIONS 1
#endif
namespace anim {
// The switch for the motion of Increments 17 and 18: the two-page list slide, the staggered entrance, the press squash and the gliding
// focus ring. false (-DOPENSHOP_ANIMATIONS=0) gives exactly what the app did before them. The older animations below are not switched.
inline constexpr bool kAnimations = OPENSHOP_ANIMATIONS != 0;

// Older than the switch.
inline constexpr float kScreenFadeRate = 7.0f;  // the white screen fade, levels a second (each way takes 1 / 7 s)
inline constexpr float kDialogRate = 14.0f;     // a dialog easing in
// The HOME menu opening, and closing (the same run backwards): the dialog's speed, over the time in which a dialog has all but arrived.
inline constexpr float kHomeMenuSec = 2.0f / kDialogRate;
inline constexpr float kHomeMenuRise = 24.0f; // px the top bar and Exit come down by, and the bottom bar up
inline constexpr float kHoverRate = 16.0f;      // the hover / focus growth and ring of a widget
inline constexpr float kSwitchRate = 14.0f;     // a switch's knob
inline constexpr float kScrollRate = 18.0f;     // Settings', Help's and the other scrolled pages
inline constexpr float kScrollBarRate = 16.0f;  // M5 H5a: the scroll bar widening under the pointer
inline constexpr float kPageNudgeRate = 18.0f;  // Downloads and My apps (and the lists without kAnimations): a new page settles from
inline constexpr float kPageNudge = 60.0f;      // this many px to the side
inline constexpr float kIconFadeSec = 0.20f;    // an icon over its placeholder
inline constexpr float kToastInSec = 0.25f;     // a toast's slide / fade in
inline constexpr float kToastOutSec = 0.30f;    // and out
// M5 H12: how long after a music-pausing dialog closes a toast's sound waits. It is the length of the closing sound (Back, 270 ms, on B),
// capped at 300 ms (Select, on a button, rings quietly for 900 ms).
inline constexpr float kToastSoundAfterDialogSec = 0.30f;
inline constexpr float kSpinnerTurns = 1.4f;    // the spinner, turns a second
inline constexpr float kSweepSpeed = 2.6f;      // the indeterminate progress segment, radians a second
inline constexpr float kCaretSec = 1.0f;        // Search's caret: blink period,
inline constexpr float kCaretOnSec = 0.55f;     // and how much of it the caret shows

// The list page slide: both pages move kSlideTravel px; the old one is gone at kSlideOutEnd (a part of the duration), the new one
// starts to show at kSlideInStart, so two rows of text are never both strong on top of each other.
inline constexpr float kSlideSec = 0.20f;
inline constexpr float kSlideTravel = 72.0f;
inline constexpr float kSlideOutEnd = 0.45f;
inline constexpr float kSlideInStart = 0.20f;
// The staggered entrance: item n starts kEntranceStaggerSec * n late, rises kEntranceRise px and fades in over kEntranceSec.
inline constexpr float kEntranceSec = 0.17f;
inline constexpr float kEntranceStaggerSec = 0.025f;
inline constexpr float kEntranceRise = 10.0f;
// The press squash: a pill shrinks by this much on every side at the press and eases back.
inline constexpr float kPressSec = 0.14f;
inline constexpr float kPressSquashX = 3.0f;
inline constexpr float kPressSquashY = 2.0f;
// The focus ring's move between widgets (D-pad only); it fades out over the last kRingFadePart of the way.
inline constexpr float kRingSec = 0.14f;
inline constexpr float kRingFadePart = 0.3f;

// M5 H7b: the pointer hand's tilt with the Remote's roll (core/Tilt.h). Not switched by kAnimations: it follows the hand.
inline constexpr float kTiltSec = 0.08f;        // the low-pass time constant: 63% of a step after this long, 95% after three of them
inline constexpr float kTiltDeadBandDeg = 1.5f; // the angle aimed at only moves once the Remote is further than this from it, so a still hand holds
inline constexpr float kTiltUprightDeg = 3.0f;  // a new aim smaller than this is exactly upright, drawn 1:1 (crisp); an earlier aim holds within the dead band
inline constexpr float kTiltRestDeg = 0.25f;    // on the way to upright, this close is upright
} // namespace anim

inline constexpr int topBarH = 56;
inline constexpr int bottomBarH = 64;
inline constexpr int margin = 24;
} // namespace theme
