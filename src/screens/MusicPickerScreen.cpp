// SPDX-License-Identifier: GPL-3.0-or-later
// The "Music source" picker (M4 Increment 6), opened from the Music screen: the track names, a few to a page, with the wanted one highlighted.
// A or a click makes a track the chosen one; it is heard if the music is on, and with the music off only the choice changes. The screen stays until
// Back. Pages turn with the arrows in the margins, D-pad left / right, + / - and the wheel.
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "App.h"
#include "audio/Audio.h"
#include "core/I18n.h"
#include "core/MusicLibrary.h"
#include "gfx/TextSize.h"
#include "gfx/Theme.h"
#include "ui/SettingsRows.h"
#include "ui/Widgets.h"

using textsize::Role;

namespace {
using namespace settingsrows;

constexpr float kArrowW = 36, kArrowH = 56; // the page arrows in the margins

class MusicPickerScreen : public Screen {
public:
	void draw(App& app, Ui& ui) override {
		const float W = (float)ui.g.width(), H = (float)ui.g.height();
		drawTopBar(ui, tr("music.source.title"));

		const std::vector<std::string>& tracks = audio::listTracks();
		const int count = (int)tracks.size(), perPage = pickerPerPage(H), pages = pickerPages(count, perPage);
		const int chosen = musiclib::findTrack(tracks, musiclib::shownTrack(tracks, audio::wantedTrack(), audio::selectedTrack()));
		if (page_ < 0) { // first frame: the chosen track's page, and the D-pad starts on it
			page_ = chosen > 0 ? chosen / perPage : 0;
			focusAt_ = std::max(chosen, 0);
		}
		page_ = std::min(page_, pages - 1);

		const float inset = columnInset(W);
		const int first = page_ * perPage, last = std::min(count, first + perPage);
		auto idOf = [](int i) { return makeId("picker:track", (uint32_t)i + 1); };
		for (int i = first; i < last; i++) {
			const Rect r{inset, kPickTop + (float)(i - first) * (kPickH + kPickGap), W - 2 * inset, kPickH};
			const std::string name = trackDisplayName(tracks[(size_t)i]);
			const PillSpec spec{.style = i == chosen ? Pill::Selected : Pill::Normal, .icon = Icon::Note, .fontSize = textsize::pt(Role::Control), .leftAlign = true};
			ui.silenceNextActivation(); // one sound: Select, or Error for a track that failed to load earlier
			if (pillButton(ui, idOf(i), r, name, spec)) audio::play(audio::setTrack(tracks[(size_t)i]) ? audio::Sfx::Select : audio::Sfx::Error);
		}
		if (first < last) {
			const bool asked = focusAt_ >= first && focusAt_ < last;
			const int start = asked ? focusAt_ : chosen >= first && chosen < last ? chosen : first;
			ui.setDefaultFocus(idOf(start));
			if (focusAt_ >= 0 && ui.onTop()) { // once, after opening or turning the page
				if (!ui.pointerMode()) ui.setFocus(idOf(start));
				focusAt_ = -1;
			}
		}

		drawBottomBar(ui);
		if (backButton(ui)) app.pop();
		if (pages > 1)
			ui.t.drawIn(Font::Bold, textsize::pt(Role::Hint), trf("page.of", {std::to_string(page_ + 1), std::to_string(pages)}),
			            {W - theme::margin - 200, H - theme::bottomBarH + 12, 200, 40}, theme::textMuted, Align::Right);

		// The arrows are for the pointer only, so that left / right from a name always turns the page.
		const float aw = kArrowW, ah = kArrowH, mid = (kPickTop + H - theme::bottomBarH) / 2;
		int want = page_;
		if (page_ > 0) {
			ui.pointerOnlyNext();
			if (arrowButton(ui, makeId("picker:prev"), {inset / 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronLeft)) want--;
		}
		if (page_ < pages - 1) {
			ui.pointerOnlyNext();
			if (arrowButton(ui, makeId("picker:next"), {W - inset / 2 - aw / 2, mid - ah / 2, aw, ah}, Icon::ChevronRight)) want++;
		}
		if (ui.pressed(BTN_MINUS) || (ui.unhandledNav() & BTN_LEFT) || ui.wheel() > 0) want--;
		if (ui.pressed(BTN_PLUS) || (ui.unhandledNav() & BTN_RIGHT) || ui.wheel() < 0) want++;
		want = std::clamp(want, 0, pages - 1);
		if (want != page_) {
			page_ = want;
			focusAt_ = page_ * perPage;
			audio::play(audio::Sfx::Page);
		}
	}

private:
	int page_ = -1;    // -1 until the first frame
	int focusAt_ = -1; // the track the D-pad is to be put on, or -1
};
} // namespace

std::unique_ptr<Screen> makeMusicPickerScreen() { return std::make_unique<MusicPickerScreen>(); }
