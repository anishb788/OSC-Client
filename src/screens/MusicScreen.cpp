// SPDX-License-Identifier: GPL-3.0-or-later
// The Music screen (M4 Increment 6), opened from the Settings "Music" row: a player. The track name with the list button (both open the picker),
// previous, play / stop and next, the play-mode button, and a slider for each of the two volumes. Play / stop is the music on / off choice, the one
// button 1 flips, and playing again carries on where it stopped. Everything is heard at once; the choices are saved when Settings is left and on exit.
// The layout, the D-pad grid and what each control does are in ui/PlayerModel.h.
#include <memory>
#include <string>
#include <vector>

#include "App.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/PlayerModel.h"
#include "ui/SettingsRows.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using namespace settingsrows;
using player::Ctl;

class MusicScreen : public Screen {
public:
	explicit MusicScreen(App& app) {
		const AudioRowHooks audio{
			[] { return audio::hasMusic(); },
			[] { return audio::musicVolume(); },
			[] { return audio::sfxVolume(); },
			[](int v) { audio::setMusicVolume(v); },
			[](int v) { audio::setSfxVolume(v); },
			[] { return audio::playMode(); },
			[](musiclib::PlayMode m) { audio::setPlayMode(m); },
		};
		music_ = makeMusicVolumeRow(audio);
		sfx_ = makeSfxVolumeRow(audio);
		mode_ = makePlayModeRow(audio);
		hooks_ = {
			[] { return audio::hasMusic(); },
			[] { return audio::playableTracks(); },
			[] { audio::toggleMusic(); },
			[] { audio::previousTrack(); },
			[] { audio::nextTrack(); },
			[&app] { app.push(makeMusicPickerScreen()); },
		};
	}

	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		drawTopBar(ui, tr("settings.music.title"));
		const player::Layout l = player::layout(W, H);
		const bool has = audio::hasMusic();
		const int playable = audio::playableTracks();

		// The D-pad grid. It starts on play / stop (with no music, on the one row that works); after the picker it goes back where it was.
		for (Ctl c : {Ctl::Name, Ctl::List, Ctl::Prev, Ctl::Play, Ctl::Next, Ctl::Mode, Ctl::Music, Ctl::Sfx, Ctl::Back})
			for (uint32_t dir : {(uint32_t)BTN_LEFT, (uint32_t)BTN_RIGHT, (uint32_t)BTN_UP, (uint32_t)BTN_DOWN}) {
				const Ctl to = player::neighbor(c, dir);
				ui.link(idOf(c), dir, to == Ctl::None ? 0 : idOf(to));
			}
		const Id start = idOf(has ? Ctl::Play : Ctl::Sfx);
		ui.setDefaultFocus(start);
		if (!ui.onTop()) wasCovered_ = true;
		else {
			if (wasCovered_ && returnTo_ && !ui.pointerMode()) ui.setFocus(returnTo_);
			wasCovered_ = false;
			ui.focusForDpad(start);
		}

		// A control that can't be used still takes the focus, is greyed and plays the error sound.
		auto button = [&](Ctl c, const Rect& r, std::optional<Icon> icon, int size, Pill style, float radius) {
			const bool on = player::enabled(c, has, playable);
			if (!on) ui.silenceNextActivation();
			const bool clicked = pillButton(ui, idOf(c), r, {},
			                                {.style = on ? style : Pill::Disabled, .icon = icon, .fontSize = size, .radius = radius, .reportInert = true});
			if (clicked && !on) audio::play(audio::Sfx::Error);
			return clicked && on;
		};
		Ctl pressed = Ctl::None;

		// The track name: the one playing, "Loading..." while there is none, the hint with no music.
		if (button(Ctl::Name, l.name, std::nullopt, textsize::pt(Role::Emphasis), Pill::Normal, 14)) pressed = Ctl::Name;
		const std::string playing = audio::nowPlaying();
		drawName(ui, l.name, has ? (playing.empty() ? std::string(tr("settings.music.loading")) : trackDisplayName(playing)) : std::string(tr("settings.music.no_file")), has);
		if (button(Ctl::List, l.list, Icon::List, textsize::kIconList, Pill::Normal, 14)) pressed = Ctl::List;

		if (button(Ctl::Prev, l.prev, Icon::Prev, textsize::kIconPlayer, Pill::Normal, 14)) pressed = Ctl::Prev;
		if (button(Ctl::Play, l.play, audio::musicEnabled() ? Icon::Stop : Icon::Play, textsize::kIconPlay, Pill::Primary, 16)) pressed = Ctl::Play;
		if (button(Ctl::Next, l.next, Icon::Next, textsize::kIconPlayer, Pill::Normal, 14)) pressed = Ctl::Next;

		constexpr Icon kModeIcons[] = {Icon::ModeOrder, Icon::ModeShuffle, Icon::ModeOne};
		if (button(Ctl::Mode, l.mode, kModeIcons[mode_.value()], textsize::kIconPlayer, Pill::Normal, 14)) mode_.activate();
		ui.t.drawIn(Font::Bold, textsize::pt(Role::Hint), mode_.options[(size_t)mode_.value()], l.modeLabel, has ? theme::textMuted : theme::muted);

		volumeRow(ui, idOf(Ctl::Music), l.music, music_, drag_, 0, false);
		volumeRow(ui, idOf(Ctl::Sfx), l.sfx, sfx_, drag_, 1, true); // heard at its new volume while dragging too

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();

		for (Ctl c : {Ctl::Name, Ctl::List, Ctl::Prev, Ctl::Play, Ctl::Next, Ctl::Mode, Ctl::Music, Ctl::Sfx})
			if (ui.onTop() && ui.focused(idOf(c))) returnTo_ = idOf(c);
		if (pressed != Ctl::None) player::press(pressed, hooks_);
	}

private:
	static Id idOf(Ctl c) { return c == Ctl::Back ? makeId("bottom:back") : makeId("player", (uint32_t)c); }

	// A note and the text on the name button: one line cut with "...", or the hint wrapped to two.
	void drawName(Ui& ui, const Rect& r, const std::string& text, bool has) {
		const float x = r.x + 50, w = r.w - 50 - 14;
		int pt = textsize::pt(has ? Role::Prominent : Role::Hint);
		if (has) pt = ui.t.fitPt(Font::Bold, pt, text, w);
		if (text != nameText_ || w != nameW_) {
			nameText_ = text;
			nameW_ = w;
			nameLines_ = has ? std::vector<std::string>{ui.t.ellipsize(Font::Bold, pt, text, (int)w)} : ui.t.wrap(Font::Medium, pt, text, (int)w, 2);
		}
		ui.g.icon(Icon::Note, {r.x + 16, r.cy() - 13, 26, 26}, has ? theme::iconBlue : theme::muted);
		const Font font = has ? Font::Bold : Font::Medium;
		const float lh = (float)ui.t.lineHeight(font, pt);
		float y = r.cy() - lh * (float)nameLines_.size() / 2;
		for (const std::string& line : nameLines_) {
			ui.t.draw(font, pt, line, x, y, has ? theme::text : theme::textMuted);
			y += lh;
		}
	}

	SettingRow music_, sfx_, mode_; // the values, as row models
	player::Hooks hooks_;
	int drag_ = -1;                 // the volume row whose slider is held, or -1
	Id returnTo_ = 0;
	bool wasCovered_ = false;
	std::string nameText_;
	std::vector<std::string> nameLines_;
	float nameW_ = 0;
};
} // namespace

std::unique_ptr<Screen> makeMusicScreen(App& app) { return std::make_unique<MusicScreen>(app); }
