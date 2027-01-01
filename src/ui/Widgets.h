#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "gfx/Gfx.h"
#include "gfx/Text.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/PlayerModel.h"
#include "ui/TopBarLayout.h"
#include "ui/SettingsRows.h"
#include "ui/Toasts.h"
#include "ui/Ui.h"

struct AppEntry;

// Gloss presets in Theme.h. Destructive (red) is for confirming a deletion (M3). Disabled is greyed and does nothing when
// activated, but still takes focus (so the D-pad can rest on it while a state changes under it): pillButton returns false for it.
// Installed (M3 Increment 11) is the green status capsule of an installed app: also inert, but green and white-on-green.
enum class Pill { Normal, Primary, Selected, Destructive, Disabled, Installed };

// Draws what follows (shapes and text) moved and faded by `m`, until the end of the scope; items registered meanwhile keep their place.
struct PosedDraw {
	Ui& ui;
	PosedDraw(Ui& u, const DrawMod& m) : ui(u) { ui.g.mod = m; ui.t.mod = m; }
	~PosedDraw() { ui.g.mod = {}; ui.t.mod = {}; }
	PosedDraw(const PosedDraw&) = delete;
	PosedDraw& operator=(const PosedDraw&) = delete;
};

// The focus ring on its way between two widgets (Ui::movingRing). Call once a frame, after the screen and any dialog.
void drawFocusRing(Ui& ui);

// White card with soft shadow; hov (0..1) grows it slightly and adds the blue focus ring.
// `ringId`: the item this card is the picture of, so the moving focus ring goes around the card (Ui::noteRing; `ringClip` likewise).
void drawCard(Ui& ui, Rect r, float hov, float radius = 14, Id ringId = 0, std::optional<Rect> ringClip = std::nullopt);

// Everything about a pill besides its id, rect and label, as designated initialisers:
//   pillButton(ui, id, r, "Search", {.style = Pill::Primary, .icon = Icon::Search, .fontSize = textsize::pt(textsize::Role::Item)})
struct PillSpec {
	Pill style = Pill::Normal;
	std::optional<Icon> icon = std::nullopt;
	int fontSize = textsize::pt(textsize::Role::Emphasis);
	std::optional<Color> iconColor = std::nullopt; // defaults to the label colour
	std::optional<Color> labelColor = std::nullopt; // defaults to the preset's text colour (Delete's red label on a Normal pill)
	bool leftAlign = false;     // icon and label start at padLeft instead of being centred
	float padLeft = 18;
	float contentDy = 0;        // shifts the icon and label vertically
	float radius = -1;          // corner radius; < 0 = a full capsule (keyboard keys use a rounded rectangle)
	std::string_view badge = {}; // right-aligned orange badge ("2 updates"); drawn only when not empty
	bool reportInert = false;    // a Disabled / Installed pill still reports the activation (the caller explains why nothing happens: Downloads' Cancel in commit)
};

// Large text (M4 9): the lines (1 to 3) `row`'s subtitle wraps to in a card `rowW` wide, for SettingRow::subtitleLines before the layout.
int settingRowSubtitleLines(Ui& ui, const settingsrows::SettingRow& row, float rowW);
// True when a subtitle the row shows (now, or one of its others) names a button: the screen then sizes it for three lines and the glyphs.
bool settingRowHasGlyphs(const settingsrows::SettingRow& row);
// The px `row` grows by for tall button glyphs in the longest of its subtitles (SettingRow::glyphRoom; 0 without one). Cached, like the lines.
float settingRowGlyphRoom(Ui& ui, const settingsrows::SettingRow& row, float rowW);

// Large text: the size pillButton draws `label` at in a pill `width` px wide: `size`, or the Normal size where only that fits.
int pillLabelPt(Text& t, int size, std::string_view label, float width, bool icon, bool leftAlign);
bool pillButton(Ui& ui, Id id, Rect r, std::string_view label, const PillSpec& spec = {});
// The inline progress capsule (M3 Increment 9): a 54 px-style pill whose glossy accent fill grows with `fraction` (0..1) over a pale track
// (#E3EDF3, border #B9C7D2), the `label` on the left and a white `chip` ("42%") on the right. fraction < 0 is indeterminate: a
// segment sweeps to and fro (the app is working but there is no measure). Takes focus and activates like any pill; the caller decides
// what activation does.
bool progressCapsule(Ui& ui, Id id, Rect r, std::string_view label, float fraction, std::string_view chip = {}, int fontSize = textsize::pt(textsize::Role::Item));
// A toast (M3 Increment 9a), `presence` 0..1 from toasts::Toasts::presence(): slides up from just under its place and fades in, and back.
// A 48 px card capsule centred 14 px above the bottom bar: a glossy rounded-square badge (a tick on the accent blue for success, a
// warning mark on orange for a failure, an "i" for a notice), a bold title and a muted detail line. It registers NO ui.item and
// pushes no layer, so it never takes focus and never blocks a click: call it after the screen, the dialog and the fade, before the cursor.
void drawToast(Ui& ui, const toasts::Toast& t, float presence);
// The toggle switch of a Settings row (M4 Increment 4a). `track` is the 64x34 capsule (settingsrows::kSwitchW x kSwitchH); the 28 px white knob sits
// 3 px inside it and slides with `t` (0 = off .. 1 = on, from Ui::ease), and the bold "On" / "Off" label is drawn to the right of the track (8 px
// away, 30 px wide); a non-empty `label` replaces the text, in a `labelW` px wide slot (the "Show apps on" row's "SD card" / "USB drive"). The track is the glossy blue when on, a muted grey when off, a drained grey when `enabled` is false (the knob still shows the
// stored state). The knob is the only round element; the switch registers no item: the row it sits in is the focus target.
void toggleSwitch(Ui& ui, Rect track, bool on, bool enabled, float t, std::string_view label = {}, float labelW = 0);
// One Settings row (M4 Increment 4a): the white card (radius 16) with the focus ring, a flat blue icon, a bold title over a muted subtitle (wrapped to
// two lines, then cut), and the trailing control for the row's kind (a switch, or a chevron for Navigate). Takes focus as one unit and plays the
// hover and select sounds like any card. Returns true when the row is activated (A or a click on it), never for `1` (the music button is global).
// A disabled row stays focusable; activating it plays the error sound and returns false. The caller acts on `true` (row.toggle() or row.action()).
// `view` is the band the rows are visible in (Layout::viewTop..viewBottom, full width): the pointer reaches only the part of the row inside it, so a row
// half under a bar cannot be hovered or clicked through the bar. A row entirely outside it is registered for the D-pad but drawn not at all.
bool settingRow(Ui& ui, Id id, Rect r, const settingsrows::SettingRow& row, std::optional<Rect> view = std::nullopt);
// The - or + of a Stepper (M4 Increment 6): a rounded square with a bar or a cross (no font). `live` false greys it; `over` is the pointer on it.
// Draws only; the row it sits in is the focus target.
void stepButton(Ui& ui, Rect r, bool plus, bool live, bool over);
// A volume row of the Music screen (M4 Increment 6): speaker, label, a slider of 0..10 and - value +, one focus target. Left / right (focused) and
// - / + move one step; a press on the slider takes hold of it until the pointer button is released (`drag` holds `self` meanwhile, else -1).
// Values go through `model` (a Stepper row). A change by button or D-pad plays the select sound; `blipOnDrag` also plays it as the slider moves.
void volumeRow(Ui& ui, Id id, const player::VolumeRects& r, const settingsrows::SettingRow& model, int& drag, int self, bool blipOnDrag);
// A glossy 52x38 icon capsule (topbar::kCapW x kCapH) for a row's one action: Downloads' Cancel and Remove. `enabled` false draws it
// greyed (still focusable; with `reportInert` the press is reported so the caller can say why).
bool iconCapsule(Ui& ui, Id id, Rect r, Icon icon, bool enabled = true, bool reportInert = false);
// The Downloads screen's section heading: 13 px bold, letter-spaced, #006E99. Draws `text` as given (callers pass capitals) at (x, y) and
// returns its width.
float sectionLabel(Ui& ui, float x, float y, std::string_view text);
// A 10 px-style bar (the height of `r`): pale track with a border, the glossy accent fill for `fraction` (0..1); < 0 is a segment sweeping to and fro.
// Draws only; no item.
void progressBar(Ui& ui, Rect r, float fraction);
// A glossy green rounded square with a white check (a finished job). Draws only; no item.
void drawResultBadge(Ui& ui, Rect r);
// Paging arrow: a capsule filling `r` (radius = the shorter side / 2) with the chevron centred in it.
// iconFontSize sizes the chevron (about 1.15x). Use rects of at least 36 px on the short side for a pointer target.
bool arrowButton(Ui& ui, Id id, Rect r, Icon dir, int iconFontSize = textsize::kIconArrow);

// An app's icon: the real PNG (aspect-fit inside `r`, fading in over the placeholder) once the IconCache has it, the
// procedural placeholder (category gradient and name) until then and when the icon is missing or failed. Asking is what
// requests the icon, so call it only for icons that are actually drawn this frame.
void drawAppIcon(Ui& ui, const AppEntry& app, Rect r);

// The width drawChip will draw `label` at (with or without an icon), so a caller can fit it before drawing.
float chipWidth(Ui& ui, std::string_view label, bool hasIcon = false, bool normalSize = false);
// Small rounded label; returns its width.
float drawChip(Ui& ui, float x, float y, std::string_view label, Color c, std::optional<Icon> icon = std::nullopt, bool normalSize = false);

// Right-aligned square buttons in the top bar, in on-screen order (see ui/TopBarLayout.h).
enum class TopBarAction { Downloads = 0, Refresh = 1, Settings = 2 };
static_assert(topbar::kCount == 3, "TopBarAction, the icon and id tables in Widgets.cpp and the layout must agree");

// Badge at a square's top-right corner: a count ("2") or a mark ("!"). Drawn whenever it is set. A glossy rounded square / capsule (never a
// circle): the accent blue, or the warning orange when `warn` (a failure the user has not seen yet, Increment 13a).
struct Badge {
	std::string text;
	bool warn = false;
};

// What a square button shows besides its glyph.
struct SquareState {
	bool active = false;                // accent outline (e.g. while a download runs)
	std::optional<float> progress;      // 0..1 strip along the bottom of the square (4 px)
	bool progressSweeps = false;        // with `progress`: no measure (checking, committing), a segment sweeps along the strip instead of a fill
	std::optional<Badge> badge;
};

// The square button (M5 H1a): a glossy pale blue rounded square with a light cyan border, a soft shadow and a bold cyan glyph, used by
// the top bar and meant for the other screens' square buttons. `drawSquare` draws it at `hov` (0..1, hover / focus) and `squash`
// (0..1, just pressed) without registering anything; `squareButton` registers the item (D-pad rect `nav`, pointer rect `hit`), draws the
// square in `face` and returns true when activated. Neither draws the badge: call drawSquareBadge after every button of the row, so
// that no neighbour's focus glow covers it.
void drawSquare(Ui& ui, Rect r, Icon icon, const SquareState& st, float hov, float squash);
bool squareButton(Ui& ui, Id id, Rect nav, Rect hit, Rect face, Icon icon, const SquareState& st = {});
// The badge's body on the square at `square` (its white rim is 2 px larger all round).
Rect squareBadgeRect(Ui& ui, Rect square, const Badge& badge);
void drawSquareBadge(Ui& ui, Rect square, const Badge& badge);

struct TopBarButton : SquareState {
	bool visible = false;               // hidden buttons collapse: the visible ones stay right-aligned
};

struct TopBarButtons {
	std::array<TopBarButton, topbar::kCount> b;
	TopBarButton& operator[](TopBarAction a) { return b[(size_t)a]; }
	const TopBarButton& operator[](TopBarAction a) const { return b[(size_t)a]; }
};

// Draws the bar. Returns the action activated this frame, if any (pointer click or A on a focused button).
std::optional<TopBarAction> drawTopBar(Ui& ui, std::string_view title, std::string_view subtitle = {},
                                       const TopBarButtons* buttons = nullptr);
// True when one of the top-bar buttons has focus (screens that give Enter another meaning check this first).
bool anyTopBarFocused(const Ui& ui);
void drawBottomBar(Ui& ui);
inline constexpr float kBackButtonW = 132;   // the width of the Back pill (the bottom bar lays other things out after it)
// Standard "Back" pill in the bottom-left; true if clicked or B pressed.
bool backButton(Ui& ui, std::string_view label = {}); // empty = "Back"

Color categoryColor(std::string_view category);
// Blue pictogram for a category on Home tiles (the grid for "" and for unknown categories).
Icon categoryIcon(std::string_view category);
