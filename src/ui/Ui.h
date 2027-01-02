#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/Input.h"
#include "core/Types.h"
#include "gfx/Theme.h"

class Gfx;
class Text;
class IconCache;

using Id = uint32_t;
Id makeId(std::string_view s, uint32_t salt = 0);

// B scroll (M5 H5c): B held on a scrollable area and the pointer moved scrolls it until B is released, like the Internet Channel.
// The values here are the ones to tune.
namespace ui {
// True: a B press over a scrollable area that is released without a scroll gesture goes back, as B does everywhere else. False: B over a
// scrollable area only scrolls (the on-screen Back button remains). Elsewhere B is Back either way.
inline constexpr bool kBackOnPlainB = true;
// Only the pointer's height above or below the press point counts; sideways movement never does. Within the dead zone (layout px) the press is
// still a Back. Beyond it the press is a scroll gesture, at kAutoScrollGain px/s for each px beyond the zone, up to kAutoScrollMax px/s.
inline constexpr float kAutoScrollDeadZone = 12.0f;
inline constexpr float kAutoScrollGain = 8.0f;
inline constexpr float kAutoScrollMax = 1600.0f;
// px/s for a pointer `dy` px below the press point (negative = above): positive scrolls toward the end.
inline constexpr float autoScrollSpeed(float dy) {
	const float past = (dy < 0 ? -dy : dy) - kAutoScrollDeadZone;
	const float speed = past <= 0 ? 0.0f : past * kAutoScrollGain < kAutoScrollMax ? past * kAutoScrollGain : kAutoScrollMax;
	return dy < 0 ? -speed : speed;
}

// The arrow drawn beside the frozen B button during a B scroll (M5 H7a): from the button's edge toward where the pointer really is, longer the
// further that is from the press point, up to the distance at which a straight up or down drag reaches the top speed. Offsets in layout px from the
// press point. Aim and length follow the whole offset, sideways too, though only its height scrolls.
struct ArrowLine { float tailX, tailY, tipX, tipY; };
// The B button's art around the press point (centre and half sizes), and the clear space between it and the arrow's tail.
inline constexpr float kArrowBoxX = -1.0f, kArrowBoxHalfW = 18.0f, kArrowBoxHalfH = 25.0f, kArrowGap = 5.0f;
inline constexpr float kArrowMinLen = 14.0f, kArrowMaxLen = 52.0f;
inline constexpr float kArrowFullAt = kAutoScrollDeadZone + kAutoScrollMax / kAutoScrollGain;
// None within the dead zone of the press point.
inline std::optional<ArrowLine> scrollArrow(float dx, float dy) {
	const float dist = std::hypot(dx, dy);
	if (dist <= kAutoScrollDeadZone) return std::nullopt;
	const float ux = dx / dist, uy = dy / dist;
	// Where the direction leaves the button's box.
	const float edge = std::min((kArrowBoxHalfW + kArrowGap) / std::max(std::fabs(ux), 1e-6f), (kArrowBoxHalfH + kArrowGap) / std::max(std::fabs(uy), 1e-6f));
	const float grown = std::min((dist - kAutoScrollDeadZone) / (kArrowFullAt - kAutoScrollDeadZone), 1.0f);
	const float end = edge + kArrowMinLen + (kArrowMaxLen - kArrowMinLen) * grown;
	return ArrowLine{kArrowBoxX + ux * edge, uy * edge, kArrowBoxX + ux * end, uy * end};
}
} // namespace ui

// Immediate-mode UI state. Widgets call item() every frame with a stable id;
// Ui decides focus from the pointer (IR / mouse) or from D-pad spatial
// navigation using the rects registered on the previous frame.
class Ui {
public:
	Gfx& g;
	Text& t;
	Input in;
	float dt = 0;
	double time = 0;
	bool inputEnabled = true;
	// theme::anim::kAnimations; a test turns it off (or on) for one Ui.
	bool animate = theme::anim::kAnimations;
	// ui::kBackOnPlainB; a test flips it for one Ui.
	bool backOnPlainB = ui::kBackOnPlainB;
	// Set by App once the renderer exists; widgets that draw app icons ask it for textures. Null = placeholders only.
	IconCache* icons = nullptr;

	Ui(Gfx& gfx, Text& text) : g(gfx), t(text) {}

	void beginFrame(const Input& input, float dt);

	// The next item() call does not play the Select click when activated (for items whose action plays its own
	// sound, e.g. a Back button, whose screen change plays Back). Applies to exactly one item() call.
	void silenceNextActivation() { silenceNext = true; }
	// The next item() is for the pointer only: the D-pad never moves to it (the scroll bar, which the D-pad does without, and the Music picker's page
	// arrows, so that left / right from a name always turns the page).
	void pointerOnlyNext() { pointerOnly = true; }
	// A drag (M5 H5a, the scroll bar's thumb): from the item() call that returned true until A is released, `id` keeps the focus, so the pointer
	// passing over other items neither focuses nor clicks them, and the D-pad does nothing. Also ends when the item is no longer drawn, when
	// input is off and when the focus is cleared (a dialog, another screen).
	void grab(Id id) { grabbed_ = focus = id; }
	bool grabbed(Id id) const { return id != 0 && grabbed_ == id; }
	// A scrollable area for B scroll (M5 H5c), registered every frame like items, and only while it has something to scroll.
	// B pressed with the pointer inside it (as registered the frame before) is held back and the press point becomes the anchor: moving up or down
	// more than ui::kAutoScrollDeadZone from it with B held starts a scroll gesture, and releasing without one is the B press (delivered on the release
	// frame, see backOnPlainB). The press belongs to the area it started in: it goes on wherever the pointer moves. A pressed before the
	// gesture starts takes over; during a gesture nothing is focused, hovered or activated and the D-pad does nothing. Dropped (no Back)
	// when the area is no longer drawn, when input is off and when the focus is cleared (a dialog, another screen).
	// Returns how far to scroll the area this frame (px, positive toward the end) while its gesture is on, else nothing. It is 0 within the
	// dead zone and while the pointer is off the screen.
	std::optional<float> dragArea(Id id, const Rect& r);
	// A B scroll gesture is on (past the threshold, B still held).
	bool dragging() const { return bDragging_; }
	// How far the live pointer is from the press point during a B scroll gesture, if it is on the screen (the arrow, ui::scrollArrow).
	std::optional<std::pair<float, float>> dragOffset() const {
		if (bDragging_ && in.pointerValid) return std::pair{in.px - bDownX, in.py - bDownY};
		return std::nullopt;
	}
	// Where to draw the pointer, if at all: during a B scroll gesture it stays at the press point (also while the Remote points off the
	// screen), else it is the pointer. Drawing only: hit tests use `in`.
	std::optional<std::pair<float, float>> cursorPos() const {
		if (bDragging_) return std::pair{bDownX, bDownY};
		if (in.pointerValid) return std::pair{in.px, in.py};
		return std::nullopt;
	}
	// A D-pad grid: from `from`, `dir` (one BTN_ direction) goes to `to` instead of the nearest item that way; `to` 0 = nowhere (unhandledNav).
	// Registered every frame like items, and in force the frame after.
	void link(Id from, uint32_t dir, Id to) { links.push_back({from, dir, to, false}); }
	// From `from`, an auto-repeat (not a fresh press) of a direction in `dir` goes nowhere (unhandledNav), whatever else is linked or lies that way.
	void holdLink(Id from, uint32_t dir) { links.push_back({from, dir, 0, true}); }

	// Registers an interactive rect. Returns true when activated this frame.
	bool item(Id id, Rect r) { return item(id, r, r); }
	// As above, but the pointer only reaches the item inside `hit` (which may be empty): `nav` is what the D-pad's spatial navigation sees. For a card
	// partly under a bar or scrolled out of view: it stays reachable with the D-pad (which then scrolls it in) but cannot be hovered or clicked through the bar.
	bool item(Id id, Rect nav, Rect hit);
	// Eased 0..1 focus amount for drawing hover effects.
	float hover(Id id) const;
	// A 0..1 value that glides toward `target` (a switch knob). The first call for an id starts AT the target, so a switch that is on when its
	// screen opens does not slide in. Keep the ids apart from item ids: they are separate state.
	float ease(Id id, float target, float speed = theme::anim::kSwitchRate);
	// The press squash (M4 18): 1 just after `id` was activated, 0 from kPressSec on.
	float squash(Id id) const;
	void clearPress() { pressedId = 0; }
	// What the moving focus ring goes around for item `id` (drawCard, pillButton): the widget as drawn, which may differ from the item's
	// rect (a card whose D-pad rect stretches to the screen's bottom, a row whose item stops short of its pill). `clip` = the band of a
	// scrolled list the widget is drawn in; a ring travelling between two such widgets is cut at it, as the widgets are.
	void noteRing(Id id, const Rect& rect, float radius, std::optional<Rect> clip = std::nullopt);
	// The focus ring on its way from the widget the D-pad left to the one it went to (M4 18): call once, after everything else was
	// drawn. False when none is moving. While it moves the destination's own ring (hover()) grows with it.
	struct Ring { Rect r; float radius = 0, alpha = 0; std::optional<Rect> clip; };
	bool movingRing(Ring& out) const;
	bool focused(Id id) const { return focus == id && focus != 0; }
	void setFocus(Id id) { focus = id; }
	// Gives `id` focus in D-pad mode so A works at once, but only when this layer is live (no dialog or fade on
	// top), nothing is focused yet and the pointer is not in charge (usePointer: the mouse / IR pointer was the last thing used AND
	// it is on the screen). A D-pad or keyboard press makes usePointer false even while a pointer rests on the screen, so a dialog opened
	// with A gets its button focused and the next A answers it (Increment 13 review H1). Safe to call every frame. The pointer anchor
	// is set to where the pointer is now (round 2, M2), so a resting or jittering Wii Remote pointer stays inside the 8 px dead zone and does not take
	// the focus straight back; a real move (more than 8 px) does. With no valid pointer the anchor is far away, so its first appearance takes focus.
	// `quiet`: no hover tick for this hand-over (the HOME menu and the exit question, whose opening press has its own sound).
	void focusForDpad(Id id, bool quiet = false) {
		if (!onTop() || focus != 0 || (in.pointerValid && usePointer)) return;
		usePointer = false;
		anchorX = in.pointerValid ? in.px : -1e4f;
		anchorY = in.pointerValid ? in.py : -1e4f;
		focus = id;
		if (quiet) lastFocus = id;
	}
	// Focus target when the D-pad is first used on a screen.
	void setDefaultFocus(Id id) { defaultFocus = id; }

	// A direction was pressed but no item lies that way (screens use it for paging).
	// Raw input queries only answer for the topmost (modal) layer.
	uint32_t unhandledNav() const { return onTop() ? navUnhandled : 0; }
	bool pressed(uint32_t b) const { return onTop() && (in.pressed & b); }
	int wheel() const { return onTop() ? in.wheel : 0; }
	bool onTop() const { return inputEnabled && layer == activeLayer; }
	bool pointerMode() const { return usePointer; }

	// Modality is explicit: App sets the modal depth (0 = no dialog, 1 = a dialog is open, whatever its kind)
	// before beginFrame(). Only items and raw input on that layer are live; the screen underneath (layer 0)
	// is blocked even when the dialog registers no items (e.g. a Progress dialog). A change of depth resets focus.
	void setModalDepth(int d) { modal = d; }
	// Draw-side layer bookkeeping: a dialog wraps its widgets in pushLayer()/popLayer().
	void pushLayer() { layer++; topLayer = std::max(topLayer, layer); }
	void popLayer() { layer--; }
	// Prevents any item from being activated by Confirm this frame.
	void consumeConfirm() { activationUsed = true; }
	// Forgets focus, the hover-sound memory and the D-pad default (e.g. when one dialog replaces another).
	void clearFocus() { focus = 0; lastFocus = 0; defaultFocus = 0; ringTo = 0; grabbed_ = 0; endBDrag(); }
	void resetFocusMemory() { clearFocus(); items.clear(); prevItems.clear(); links.clear(); prevLinks.clear(); areas.clear(); prevAreas.clear(); clearPress(); }

private:
	struct Item { Id id; Rect r; Rect hit; int layer; bool nav; float radius; Rect ring; std::optional<Rect> clip; };
	const Item* findPrev(Id id) const;
	const Item* itemUnderPointer() const; // the topmost of last frame's items on the live layer
	struct Area { Id id; Rect r; int layer; };
	void updateBDrag();
	void endBDrag() { bArea_ = 0; bDragging_ = false; }

	struct Link { Id from; uint32_t dir; Id to; bool repeatOnly; };
	std::vector<Item> items, prevItems;
	std::vector<Link> links, prevLinks;
	std::vector<Area> areas, prevAreas;
	const Link* findLink(Id from, uint32_t dir) const;
	std::unordered_map<Id, float> anim;
	std::unordered_map<Id, float> eased;
	Id pressedId = 0;
	double pressedAt = 0;
	Id ringTo = 0; // 0 = no ring is moving
	Rect ringFrom;
	float ringFromRadius = 0;
	bool ringFromClipped = false;
	double ringStart = 0;
	float ringProgress() const; // 0..1 of the move; 1 when none
	Id focus = 0, defaultFocus = 0, lastFocus = 0;
	Id grabbed_ = 0;
	// The B press held on a drag area (dragArea): 0 = none. The anchor (the press point) and the pointer's height below it.
	Id bArea_ = 0;
	bool bDragging_ = false;
	float bDownX = 0, bDownY = 0, bOffset = 0;
	bool bPointerValid_ = false; // the pointer is on the screen this frame
	bool usePointer = true;
	float anchorX = 0, anchorY = 0;
	bool activationUsed = false;
	bool silenceNext = false;
	bool pointerOnly = false;
	uint32_t navUnhandled = 0;
	int layer = 0, activeLayer = 0, modal = 0;
	int topLayer = 0; // the highest layer drawn this frame: a dialog opened during it is above the live layer already
};
