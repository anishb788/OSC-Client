// SPDX-License-Identifier: GPL-3.0-or-later
// The Settings screen's row model and layout (M4 Increment 4a). Pure logic with no drawing: a row is plain data, so adding a setting (the
// music row, Help, Credits, and later a debug overlay row) means adding one entry to a list, and the screen, the layout and the widget
// (settingRow in Widgets.h) need no change. Host-tested in tests/settings_rows_test.cpp.
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/MusicLibrary.h"
#include "core/Types.h"
#include "gfx/Gfx.h"
#include "gfx/TextSize.h"

namespace settingsrows {

// The order sections appear in. Top (Background music) is first and has no title; Downloads sits directly under it; Info (Help, Credits) is last,
// always, whatever order the rows are listed in.
enum class Section { Top, Downloads, Audio, Display, Catalog, Advanced, Info };
inline constexpr int kSectionCount = 7;
// The heading's text, in capitals as sectionLabel() draws it.
const char* sectionTitle(Section s);

// Cycler: one of a few named choices between two chevrons (left / right or A, or a click). Stepper: a number between - and + (left / right, or a
// click on - or +). Both change their value through adjust(); settingRow (Widgets.h) does the input.
enum class Kind { Switch, Navigate, Cycler, Stepper };

struct SettingRow {
	std::string id;                         // stable, for focus ids and tests ("music", "help")
	Icon icon = Icon::Note;
	std::string title;
	std::function<std::string()> subtitle;  // a getter: the text can change with the state (the music row's hint when there is no music file)
	Section section = Section::Audio;
	Kind kind = Kind::Navigate;
	// Switch:
	std::function<bool()> get;              // the switch is on
	std::function<void()> toggle;           // called when the row is activated and enabled
	std::function<bool()> warn;             // empty = never. True: the subtitle is drawn in the warning colour behind a warning icon
	std::function<bool()> enabled;          // empty = always enabled. Disabled: the row still takes focus and plays the error sound on A
	// A Switch whose two positions have names of their own (the "Show apps on" row: off = "SD card", on = "USB drive"). Empty = "Off" / "On" (the
	// width kSwitchLabelW); with it set, `labelW` is the width the longer name needs, so the title column narrows to match.
	std::function<const char*()> switchLabel; // static text, so drawing builds no string per frame
	float labelW = 0;                        // Switch: the label's width. Cycler: the choice's width (0 = kCyclerLabelW)
	// Cycler and Stepper: the current value (a Cycler's is the index into `options`) and how to change it.
	std::function<int()> value;
	std::function<void(int)> set;
	int minValue = 0, maxValue = 10;         // Stepper
	std::vector<const char*> options;        // Cycler: static text
	std::function<bool()> oneLine;           // true: the subtitle is cut with "..." at one line (a file name) instead of wrapping to two
	std::vector<std::string> otherSubtitles; // the texts `subtitle` may switch to while the screen is up: the row is sized for the longest
	int subtitleLines = 2;                   // the most lines the subtitle may take: 2, or 3 where Large text needs it (the screen sets it; rowHeight follows)
	// Navigate:
	std::function<void()> action;

	// What A or a click does: a Switch toggles, a Cycler takes the next choice, a Navigate runs `action`; a Stepper does nothing (it has no "next").
	// An empty std::function is skipped, never thrown. A disabled Cycler does not change (see adjust); call the others only when the row is enabled
	// (settingRow returns false for a disabled one).
	void activate() const {
		if (kind == Kind::Switch) { if (toggle) toggle(); }
		else if (kind == Kind::Cycler) adjust(1);
		else if (kind == Kind::Navigate && action) action();
	}
	// Moves a Stepper (stopping at its ends) or a Cycler (wrapping round) by `delta`. True if the value changed.
	bool adjust(int delta) const;
	bool isEnabled() const { return !enabled || enabled(); }
	bool isOn() const { return get && get(); }
	bool isWarning() const { return warn && warn(); }
	bool subtitleIsOneLine() const { return oneLine && oneLine(); }
	std::string subtitleText() const { return subtitle ? subtitle() : std::string(); }
};

// Geometry (layout units; the Wii squeezes 854 wide to 640 on its own). 854x480: column x = 120 to W - 120, first row top 84, rows 76 tall, 14 apart,
// between the 56 px top bar and the 64 px bottom bar. With Large text (M4 9) rows are 90 tall, or 112 where the subtitle takes three lines.
inline constexpr float kRowH = 76, kRowGap = 14, kFirstTop = 84, kBottomPad = 28;
inline constexpr float kRowLargeH = 90, kRowLargeTallH = 112;
inline float rowHeight(const SettingRow& r) { return !textsize::large() ? kRowH : r.subtitleLines > 2 ? kRowLargeTallH : kRowLargeH; }
inline constexpr float kHeadingH = 26;                 // the heading's line, above the first row of a section that has one
inline float headingHeight() { return textsize::box(kHeadingH, 30); }
inline constexpr float kPadL = 20, kIconSlot = 44, kIconGap = 16, kPadR = 20;
inline constexpr float kSwitchW = 64, kSwitchH = 34, kKnob = 28, kSwitchLabelGap = 8, kSwitchLabelW = 30;
inline constexpr float kSwitchLabelWideW = 84;           // the "SD card" / "USB drive" label of the Show apps on row
inline constexpr float kChevron = 20;
inline constexpr float kStepBtn = 36, kStepGap = 4;      // Stepper: - [value] +, three 36 px slots
inline constexpr float kCyclerBtn = 30, kCyclerLabelW = 96; // Cycler: < [choice] >
inline constexpr float kWarnIcon = 14, kWarnIconGap = 4; // the warning icon before a warning subtitle; it narrows that subtitle's column
inline int titlePt() { return textsize::pt(textsize::Role::Prominent); }
inline int subtitlePt() { return textsize::pt(textsize::Role::Hint); }
inline int labelPt() { return textsize::pt(textsize::Role::Item); }

// The width a row's trailing control takes.
float trailingWidth(Kind kind, float labelW = 0);
// Where a Stepper's or Cycler's parts sit in a card: `dec` (- or <), the value and `inc` (+ or >). Empty rects for the other kinds.
struct StepRects { Rect dec, value, inc; };
StepRects stepRects(const Rect& card, Kind kind, float labelW = 0);
// What a pointer click at (px, py) on the card means: -1 or +1, or 0 for nothing. A Stepper reacts only on - and +; a Cycler goes back on < and
// forward anywhere else on the row.
int clickDelta(const SettingRow& row, const Rect& card, float px, float py);
// The column's side inset: 120 at 854, a narrower inset at 4:3 (which lays out at 640 wide) so the two-line subtitle still fits (40 with Large text).
float columnInset(float W);
// The width of the title / subtitle column inside a row of width `rowW` (what is left of the icon slot and the trailing control).
// `labelW` is the switch label's width (0 = the standard "On" / "Off" width).
float textWidth(float rowW, Kind kind, float labelW = 0);

struct Heading {
	Section section;
	float x, y;    // top-left of the heading text (already scrolled)
};

struct Layout {
	std::vector<Rect> rect;     // by the index of the row in the list given to layout() (already scrolled)
	std::vector<int> order;     // the row indices top to bottom (Info last; otherwise the list order within a section)
	std::vector<Heading> headings;
	float colX = 0, colW = 0;
	float viewTop = 0, viewBottom = 0;   // the band the rows live in: below the top bar, above the bottom bar
	float contentH = 0;                  // from viewTop to the bottom of the last row plus its padding (unscrolled)
	float scroll = 0;                    // the offset applied, clamped to 0..maxScroll
	float maxScroll = 0;
	bool scrolls() const { return maxScroll > 0; }
};

// Lays the rows out for a W x H screen, scrolled by `scroll` (clamped). A heading appears only for a section with more than one row, and never
// for Downloads (its rows sit directly under Background music).
Layout layout(const std::vector<SettingRow>& rows, float W, float H, float scroll = 0);
// The scroll offset that keeps row `index` (and its heading, if it opens a section) inside the view; `scroll` is returned unchanged when it
// already is. Clamped. An index out of range returns the clamped `scroll`.
float scrollToReveal(const std::vector<SettingRow>& rows, float W, float H, float scroll, int index);

// The on-screen scroll arrows (M4 Increment 6), so a pointer alone reaches every row: capsules in the right margin, at the top and the bottom of
// the band, each shown only while the list can scroll that way. One press scrolls three rows.
inline constexpr float kArrowW = 36, kArrowH = 56, kArrowStep = 3 * (kRowH + kRowGap);
inline float arrowStepPx() { return 3 * (textsize::box(kRowH, kRowLargeH) + kRowGap); }
struct ScrollArrows {
	Rect up, down;
	bool showUp = false, showDown = false;
};
ScrollArrows scrollArrows(float W, float H, float scroll, float maxScroll);
// `scroll` after a press of the up (dir < 0) or down (dir > 0) arrow, clamped.
float arrowScroll(float scroll, int dir, float maxScroll);
// The first row lying wholly inside the band (else the first row), or -1 with no rows: where the D-pad starts after the list was scrolled.
int firstRowInView(const Layout& lay);

// The "Music" row (M4 Increment 6): the first row, a Navigate that opens the Music screen (the player). It stays usable with no music file, so the
// sound effects volume can always be reached. The subtitle says what is going on: the track playing (cut to one line), "Music is off.",
// "Loading..." or the no-music hint. The text constants are approved by the user.
inline constexpr const char* kMusicTitle = "Music";
inline constexpr const char* kNowPlaying = "Now playing: ";
inline constexpr const char* kMusicIsOff = "Music is off.";
inline constexpr const char* kMusicLoading = "Loading...";
inline constexpr const char* kMusicHintNoFile = "Put .mp3 or .ogg files in the OpenShop music folder to play music.";
// A track's name as shown: its path under the data folder without "music/".
std::string trackDisplayName(const std::string& path);
struct MusicRowHooks {
	std::function<bool()> hasMusic, musicOn;
	std::function<std::string()> nowPlaying; // the loaded track as listTracks() gives it; "" = none yet
	std::function<void()> open;
};
SettingRow makeMusicRow(MusicRowHooks h);

// The Help row (M4 Increment 4c): Info section, Navigate; `open` pushes the Help screen. Approved wording: the title "Help" and kHelpSubtitle.
inline constexpr const char* kHelpSubtitle = "Controls, installing apps, and fixing common problems";
SettingRow makeHelpRow(std::function<void()> open);

// The Credits row (M4 Increment 4d): Info section, Navigate, below Help; `open` pushes the Credits screen. Nothing is saved on the push. With Help and
// Credits both in the Info section the layout draws the "INFO" heading (4a's rule: a heading for a section with more than one row).
inline constexpr const char* kCreditsSubtitle = "The Open Shop Channel, app authors, fonts and libraries";
SettingRow makeCreditsRow(std::function<void()> open);

// The "Show apps on" row (M4 Increment 28): Downloads section, which sits right after Audio, so the row is directly under Background music with no heading
// of its own. A Switch whose two positions are "SD card" (off) and "USB drive" (on). It only shows and flips M3's setting: the state comes in through
// `AppsDeviceView` (what App::appsDevice() and friends say) and the flip goes out through `switchTo`; App::setAppsDevice() saves, re-scans and
// refuses while a job is queued or running. The row shows the device in USE, not the saved one: with USB saved and no drive it shows "SD card".
// The text constants are approved by the user; kAppsDeviceBusy is M3's own refusal reason.
inline constexpr const char* kAppsDeviceSubtitle = "Which apps show as installed, and where new apps go. Press A to switch.";
inline constexpr const char* kAppsDeviceNoUsb = "No USB drive found. Showing the SD card.";
inline constexpr const char* kAppsDeviceNoSd = "No SD card found. Showing the USB drive.";
inline constexpr const char* kAppsDeviceNone = "No SD card or USB drive found.";
inline constexpr const char* kAppsDeviceBusy = "Finish or cancel downloads first";
inline constexpr const char* kAppsDeviceNotSaved = "Couldn't remember this choice. Switching again tries to save it.";
enum class AppsDev { None, Sd, Usb };
struct AppsDeviceView {
	AppsDev resolved = AppsDev::None;   // the device in use this session
	bool sdMounted = false, usbMounted = false;
	bool busy = false;                  // a job is queued or running (Jobs::busy)
	bool notSaved = false;              // the last switch could not be written to settings.ini
};
// The device the row would switch to, or None when it cannot switch (nothing in use, or the other device is not mounted).
AppsDev appsDeviceTarget(const AppsDeviceView& v);
// The row can be used: a target exists and no job is queued or running.
bool appsDeviceCanSwitch(const AppsDeviceView& v);
// The subtitle for a state: busy first, then not-saved, then the fallbacks, then the normal text.
std::string appsDeviceSubtitle(const AppsDeviceView& v);
struct AppsDeviceHooks {
	std::function<AppsDeviceView()> view;
	std::function<void(AppsDev)> switchTo;   // called with the target; the caller reports a refusal
};
SettingRow makeAppsDeviceRow(AppsDeviceHooks h);

// The "Check downloads" row (M4 Increment 28a): Downloads section, listed after "Show apps on", a standard On / Off Switch for the MD5 comparison of
// each download with the listing. Turning it on happens at once; turning it off only asks (`askTurnOff`), and the caller opens the question with the
// texts below. Strings are proposals until the user approves them.
inline constexpr const char* kCheckDownloadsOn = "Compares each download with the shop's checksum. A damaged file isn't installed.";
inline constexpr const char* kCheckDownloadsOff = "Off: damaged downloads are installed anyway.";
inline constexpr const char* kCheckOffTitle = "Turn off download checks?";
inline constexpr const char* kCheckOffBody =
	"OpenShop compares each download with the checksum in the shop's listing. If they differ, the file was damaged on the way or isn't the one the shop "
	"lists, and OpenShop doesn't install it.\n\n"
	"With this off, those files are installed anyway. A damaged app may not start or may not work right. OpenShop still checks each file's size, and still "
	"refuses broken archives and archives that would put files in the wrong places.";
inline constexpr const char* kCheckOffCancel = "Cancel";
inline constexpr const char* kCheckOffConfirm = "Turn off";
struct CheckDownloadsHooks {
	std::function<bool()> get;         // the setting is on
	std::function<void()> turnOn;
	std::function<void()> askTurnOff;  // asks first; nothing changes until the user confirms
};
SettingRow makeCheckDownloadsRow(CheckDownloadsHooks h);

// The two Catalog rows (M4 Increment 27): Catalog section, standard On / Off switches, deprecated first; two rows, so the layout draws the "CATALOG"
// heading. A change takes effect when Settings is left (App::applyBrowseFilter). The strings are approved by the user.
inline constexpr const char* kShowDeprecatedTitle = "Show deprecated apps";
inline constexpr const char* kShowDeprecatedSubtitle = "Lists and Search include apps the shop marks as deprecated. Press A to switch.";
inline constexpr const char* kShowUnsupportedTitle = "Show apps for other consoles";
inline constexpr const char* kShowUnsupportedSubtitle = "Lists and Search include apps not made for your console. Press A to switch.";
struct ShowAppsHooks {
	std::function<bool()> get;          // the setting is on
	std::function<void(bool)> set;
};
SettingRow makeShowDeprecatedRow(ShowAppsHooks h);
SettingRow makeShowUnsupportedRow(ShowAppsHooks h);

// The "Debug overlay" row (M4 Increment 2): Advanced section, so it is the last setting row above Help and Credits, with no heading while it is alone
// there. A standard On / Off switch that applies at once. The title and subtitle are approved by the user.
inline constexpr const char* kDebugOverlayTitle = "Debug overlay";
inline constexpr const char* kDebugOverlaySubtitle = "Shows frame time and memory use at the top of the screen.";
struct DebugOverlayHooks {
	std::function<bool()> get;          // the setting is on
	std::function<void(bool)> set;
};
SettingRow makeDebugOverlayRow(DebugOverlayHooks h);

// The player's three values (M4 Increment 6), as row models: the Music screen draws them its own way and changes them through adjust(). The two
// volumes are Steppers of 0..10, the play mode a Cycler (In order, Shuffle, Repeat one). Sound effects needs no music file; the others do.
inline constexpr const char* kMusicVolumeTitle = "Music";
inline constexpr const char* kSfxVolumeTitle = "Sound effects";
inline constexpr const char* kPlayModeInOrder = "In order";
inline constexpr const char* kPlayModeShuffle = "Shuffle";
inline constexpr const char* kPlayModeOne = "Repeat one";
struct AudioRowHooks {
	std::function<bool()> hasMusic;
	std::function<int()> musicVolume, sfxVolume;
	std::function<void(int)> setMusicVolume, setSfxVolume;
	std::function<musiclib::PlayMode()> playMode;
	std::function<void(musiclib::PlayMode)> setPlayMode;
};
SettingRow makeMusicVolumeRow(AudioRowHooks h);
SettingRow makeSfxVolumeRow(AudioRowHooks h);
SettingRow makePlayModeRow(AudioRowHooks h);

// The "Text size" row (M4 Increment 9): Display section, so directly under "Check downloads" with no heading of its own (it is the only Display row).
// A Cycler, Normal / Large. It shows the SAVED choice; the running size is set at start-up only, and the subtitle says so while the two differ.
// Strings approved by the user (2026-12-26).
inline constexpr const char* kTextSizeTitle = "Text size";
inline constexpr const char* kTextSizeSubtitle = "Makes the text easier to read. A change applies the next time you start OpenShop.";
inline constexpr const char* kTextSizeRestart = "Restart OpenShop to use the new text size.";
inline constexpr const char* kTextSizeNormal = "Normal";
inline constexpr const char* kTextSizeLarge = "Large";
struct TextSizeHooks {
	std::function<bool()> savedLarge;        // the saved choice
	std::function<void(bool)> setLarge;      // saves the choice; nothing on screen changes size
};
SettingRow makeTextSizeRow(TextSizeHooks h);

// "Reset to defaults" (M4 Increment 6): Advanced section, after Debug overlay. `ask` opens the question with the texts below; nothing changes until
// the user confirms.
inline constexpr const char* kResetTitle = "Reset to defaults";
inline constexpr const char* kResetSubtitle = "Puts these settings back to how they started.";
inline constexpr const char* kResetAskTitle = "Reset to defaults?";
inline constexpr const char* kResetBody =
	"Music, volume, download checks, app lists, text size and the debug overlay go back to how they started. Show apps on stays as it is.";
inline constexpr const char* kResetCancel = "Cancel";
inline constexpr const char* kResetConfirm = "Reset";
SettingRow makeResetRow(std::function<void()> ask);

// The Music source picker's paging (M4 Increment 6): pills in the column between the bars.
inline constexpr const char* kMusicSourceTitle = "Music source";
inline constexpr float kPickTop = 72, kPickH = 46, kPickGap = 8;
int pickerPerPage(float H);
int pickerPages(int count, int perPage);

} // namespace settingsrows
