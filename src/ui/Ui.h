#pragma once
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/Input.h"
#include "core/Types.h"

class Gfx;
class Text;
class IconCache;

using Id = uint32_t;
Id makeId(std::string_view s, uint32_t salt = 0);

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
	// Set by App once the renderer exists; widgets that draw app icons ask it for textures. Null = placeholders only.
	IconCache* icons = nullptr;

	Ui(Gfx& gfx, Text& text) : g(gfx), t(text) {}

	void beginFrame(const Input& input, float dt);

	// The next item() call does not play the Select click when activated (for items whose action plays its own
	// sound, e.g. the Exit button opening the HOME menu with its chime). Applies to exactly one item() call.
	void silenceNextActivation() { silenceNext = true; }
	// The next item() is for the pointer only: the D-pad never moves to it (the scroll arrows, so that left / right stay with the focused row).
	void pointerOnlyNext() { pointerOnly = true; }
	// A D-pad grid: from `from`, `dir` (one BTN_ direction) goes to `to` instead of the nearest item that way; `to` 0 = nowhere (unhandledNav).
	// Registered every frame like items, and in force the frame after.
	void link(Id from, uint32_t dir, Id to) { links.push_back({from, dir, to}); }

	// Registers an interactive rect. Returns true when activated this frame.
	bool item(Id id, Rect r) { return item(id, r, r); }
	// As above, but the pointer only reaches the item inside `hit` (which may be empty): `nav` is what the D-pad's spatial navigation sees. For a card
	// partly under a bar or scrolled out of view: it stays reachable with the D-pad (which then scrolls it in) but cannot be hovered or clicked through the bar.
	bool item(Id id, Rect nav, Rect hit);
	// Eased 0..1 focus amount for drawing hover effects.
	float hover(Id id) const;
	// A 0..1 value that glides toward `target` (a switch knob). The first call for an id starts AT the target, so a switch that is on when its
	// screen opens does not slide in. Keep the ids apart from item ids: they are separate state.
	float ease(Id id, float target, float speed = 14.0f);
	bool focused(Id id) const { return focus == id && focus != 0; }
	void setFocus(Id id) { focus = id; }
	// Gives `id` focus in D-pad mode so A works at once, but only when this layer is live (no dialog or fade on
	// top), nothing is focused yet and the pointer is not in charge (usePointer: the mouse / IR pointer was the last thing used AND
	// it is on the screen). A D-pad or keyboard press makes usePointer false even while a pointer rests on the screen, so a dialog opened
	// with A gets its button focused and the next A answers it (Increment 13 review H1). Safe to call every frame. The pointer anchor
	// is set to where the pointer is now (round 2, M2), so a resting or jittering Wii Remote pointer stays inside the 8 px dead zone and does not take
	// the focus straight back; a real move (more than 8 px) does. With no valid pointer the anchor is far away, so its first appearance takes focus.
	void focusForDpad(Id id) {
		if (!onTop() || focus != 0 || (in.pointerValid && usePointer)) return;
		usePointer = false;
		anchorX = in.pointerValid ? in.px : -1e4f;
		anchorY = in.pointerValid ? in.py : -1e4f;
		focus = id;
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
	void pushLayer() { layer++; }
	void popLayer() { layer--; }
	// Prevents any item from being activated by Confirm this frame.
	void consumeConfirm() { activationUsed = true; }
	// Forgets focus, the hover-sound memory and the D-pad default (e.g. when one dialog replaces another).
	void clearFocus() { focus = 0; lastFocus = 0; defaultFocus = 0; }
	void resetFocusMemory() { clearFocus(); items.clear(); prevItems.clear(); links.clear(); prevLinks.clear(); }

private:
	struct Item { Id id; Rect r; Rect hit; int layer; bool nav; };
	const Item* findPrev(Id id) const;

	struct Link { Id from; uint32_t dir; Id to; };
	std::vector<Item> items, prevItems;
	std::vector<Link> links, prevLinks;
	const Link* findLink(Id from, uint32_t dir) const;
	std::unordered_map<Id, float> anim;
	std::unordered_map<Id, float> eased;
	Id focus = 0, defaultFocus = 0, lastFocus = 0;
	bool usePointer = true;
	float anchorX = 0, anchorY = 0;
	bool activationUsed = false;
	bool silenceNext = false;
	bool pointerOnly = false;
	uint32_t navUnhandled = 0;
	int layer = 0, activeLayer = 0, modal = 0;
};
