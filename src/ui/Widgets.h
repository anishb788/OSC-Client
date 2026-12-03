#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "gfx/Gfx.h"
#include "gfx/Theme.h"
#include "ui/TopBarLayout.h"
#include "ui/Toasts.h"
#include "ui/Ui.h"

struct AppEntry;

// Gloss presets in Theme.h. Destructive (red) is for confirming a deletion (M3). Disabled is greyed and does nothing when
// activated, but still takes focus (so the D-pad can rest on it while a state changes under it): pillButton returns false for it.
// Installed (M3 Increment 11) is the green status capsule of an installed app: also inert, but green and white-on-green.
enum class Pill { Normal, Primary, Selected, Destructive, Disabled, Installed };

// White card with soft shadow; hov (0..1) grows it slightly and adds the blue focus ring.
void drawCard(Ui& ui, Rect r, float hov, float radius = 14);

// Everything about a pill besides its id, rect and label, as designated initialisers:
//   pillButton(ui, id, r, "Search", {.style = Pill::Primary, .icon = Icon::Search, .fontSize = 16})
struct PillSpec {
	Pill style = Pill::Normal;
	std::optional<Icon> icon = std::nullopt;
	int fontSize = 18;
	std::optional<Color> iconColor = std::nullopt; // defaults to the label colour
	std::optional<Color> labelColor = std::nullopt; // defaults to the preset's text colour (Delete's red label on a Normal pill)
	bool leftAlign = false;     // icon and label start at padLeft instead of being centred
	float padLeft = 18;
	float contentDy = 0;        // shifts the icon and label vertically
	float radius = -1;          // corner radius; < 0 = a full capsule (keyboard keys use a rounded rectangle)
	std::string_view badge = {}; // right-aligned orange badge ("2 updates"); drawn only when not empty
};

bool pillButton(Ui& ui, Id id, Rect r, std::string_view label, const PillSpec& spec = {});
// The inline progress capsule (M3 Increment 9): a 54 px-style pill whose glossy accent fill grows with `fraction` (0..1) over a pale track
// (#E3EDF3, border #B9C7D2), the `label` on the left and a white `chip` ("42%") on the right. fraction < 0 is indeterminate: a
// segment sweeps to and fro (the app is working but there is no measure). Takes focus and activates like any pill; the caller decides
// what activation does.
bool progressCapsule(Ui& ui, Id id, Rect r, std::string_view label, float fraction, std::string_view chip = {}, int fontSize = 16);
// A toast (M3 Increment 9a), `presence` 0..1 from toasts::Toasts::presence(): slides up from just under its place and fades in, and back.
// A 48 px card capsule centred 14 px above the bottom bar: a glossy rounded-square badge (a tick on the accent blue for success, a
// warning mark on orange for a failure, an "i" for a notice), a bold title and a muted detail line. It registers NO ui.item and
// pushes no layer, so it never takes focus and never blocks a click: call it after the screen, the dialog and the fade, before the cursor.
void drawToast(Ui& ui, const toasts::Toast& t, float presence);
// Paging / scrolling arrow: a capsule filling `r` (radius = the shorter side / 2) with the chevron centred in it.
// iconFontSize sizes the chevron (about 1.15x). Use rects of at least 36 px on the short side for a pointer target.
bool arrowButton(Ui& ui, Id id, Rect r, Icon dir, int iconFontSize = 18);

// An app's icon: the real PNG (aspect-fit inside `r`, fading in over the placeholder) once the IconCache has it, the
// procedural placeholder (category gradient and name) until then and when the icon is missing or failed. Asking is what
// requests the icon, so call it only for icons that are actually drawn this frame.
void drawAppIcon(Ui& ui, const AppEntry& app, Rect r);

// The width drawChip will draw `label` at (with or without an icon), so a caller can fit it before drawing.
float chipWidth(Ui& ui, std::string_view label, bool hasIcon = false);
// Small rounded label; returns its width.
float drawChip(Ui& ui, float x, float y, std::string_view label, Color c, std::optional<Icon> icon = std::nullopt);

// Right-aligned action capsules in the top bar, in on-screen order (see ui/TopBarLayout.h).
enum class TopBarAction { Downloads = 0, Refresh = 1, Settings = 2 };
static_assert(topbar::kCount == 3, "TopBarAction, the icon and id tables in Widgets.cpp and the layout must agree");

// Bubble at a capsule's top-right corner: a count ("2") or a mark ("!"). Drawn whenever it is set.
struct Badge {
	std::string text;
	Color colour = theme::accent;
};

struct TopBarButton {
	bool visible = false;               // hidden buttons collapse: the visible ones stay right-aligned
	bool active = false;                // accent outline (e.g. while a download runs)
	std::optional<float> progress;      // 0..1 strip along the bottom of the capsule
	std::optional<Badge> badge;
};

struct TopBarButtons {
	std::array<TopBarButton, topbar::kCount> b;
	TopBarButton& operator[](TopBarAction a) { return b[(size_t)a]; }
	const TopBarButton& operator[](TopBarAction a) const { return b[(size_t)a]; }
};

// Draws the bar. Returns the action activated this frame, if any (pointer click or A on a focused capsule).
std::optional<TopBarAction> drawTopBar(Ui& ui, std::string_view title, std::string_view subtitle = {},
                                       const TopBarButtons* buttons = nullptr);
// True when one of the top-bar capsules has focus (screens that give Enter another meaning check this first).
bool anyTopBarFocused(const Ui& ui);
void drawBottomBar(Ui& ui);
// Standard "Back" pill in the bottom-left; true if clicked or B pressed.
bool backButton(Ui& ui, std::string_view label = "Back");

Color categoryColor(std::string_view category);
// Blue pictogram for a category on Home tiles (the grid for "" and for unknown categories).
Icon categoryIcon(std::string_view category);
