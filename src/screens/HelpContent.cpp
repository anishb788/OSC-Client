// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/HelpContent.h"

#include "core/I18n.h"
#include "gfx/GlyphText.h"

namespace helpcontent {

const char* topicTitle(Topic t) {
	switch (t) {
	case Topic::Controls: return trc("help.topic.controls");
	case Topic::Installing: return trc("help.topic.installing");
	case Topic::Music: return trc("help.topic.music");
	case Topic::Troubleshooting: return trc("help.topic.troubleshooting");
	}
	return "";
}

const std::vector<ControlRow>& controlRows() {
	// CONTENT PASS: Increments 10-12 (GameCube controller, Nunchuk and Classic sticks, the controller-family prompts) change this table.
	// This is the one source of the Button column: the Wii Remote's glyphs (M5 H6c), until M5 12a fills it for the controller used last.
	static std::vector<ControlRow> rows;
	using glyphs::Button;
	using glyphtext::mark;
	static unsigned made = 0;
	if (made != i18n::generation()) {
		made = i18n::generation();
		rows = {
			{{std::string(tr("help.ctrl.point_a"))}, std::string(tr("help.ctrl.select"))},
			{{mark(Button::DPad)}, std::string(tr("help.ctrl.move"))},
			{{mark(Button::B)}, std::string(tr("help.ctrl.back"))},
			{{std::string(tr("help.ctrl.hold_b_drag"))}, std::string(tr("help.ctrl.scroll"))}, // M5 H5c
			{{mark(Button::Plus)}, std::string(tr("help.ctrl.next"))},
			{{mark(Button::Minus)}, std::string(tr("help.ctrl.previous"))},
			{{mark(Button::One)}, std::string(tr("help.ctrl.music"))},
			{{mark(Button::Home)}, std::string(tr("help.ctrl.exit"))},
		};
	}
	return rows;
}

namespace {
using K = BlockKind;

std::string text(const char* key) { return std::string(tr(key)); }

std::vector<Block> controls() {
	return {
		{K::Para, text("help.controls.intro")},
		{K::Table, ""},
		{K::Note, text("help.controls.usb_note")},
	};
}

std::vector<Block> installing() {
	return {
		{K::Heading, text("help.installing.download_h")},
		{K::Para, text("help.installing.download")},
		{K::Heading, text("help.installing.update_h")},
		{K::Para, text("help.installing.update")},
		{K::Heading, text("help.installing.ask_h")},
		{K::Para, text("help.installing.ask_flags")},
		{K::Para, text("help.installing.ask_folders")},
		{K::Heading, text("help.installing.replace_h")},
		{K::Para, text("help.installing.replace_ask")},
		{K::Para, text("help.installing.replace_removed")},
		{K::Para, text("help.installing.replace_update_all")},
		{K::Heading, text("help.installing.downloads_h")},
		{K::Para, text("help.installing.downloads")},
		{K::Heading, text("help.installing.where_h")},
		{K::Para, text("help.installing.where")},
		{K::Para, text("help.installing.where_switch")},
		{K::Heading, text("help.installing.delete_h")},
		{K::Para, text("help.installing.delete")},
		{K::Para, text("help.installing.delete_saves")},
		{K::Para, text("help.installing.delete_unlisted")},
		{K::Heading, text("help.installing.wrong_h")},
		{K::Para, text("help.installing.wrong")},
	};
}

std::vector<Block> music() {
	return {
		{K::Para, text("help.music.intro")},
		{K::Para, text("help.music.startup")},
		{K::Para, text("help.music.size")},
		{K::Heading, text("help.music.screen_h")},
		{K::Para, text("help.music.screen")},
		{K::Para, text("help.music.buttons")},
		{K::Para, text("help.music.mode")},
		{K::Para, text("help.music.sliders")},
		{K::Heading, text("help.music.button1_h")},
		{K::Para, text("help.music.button1")},
		{K::Para, text("help.music.button1_pause")},
		{K::Heading, text("help.music.nofile_h")},
		{K::Para, text("help.music.nofile")},
	};
}

std::vector<Block> troubleshooting() {
	return {
		{K::Heading, text("help.troubleshooting.net_h")},
		{K::Para, text("help.troubleshooting.net")},
		{K::Heading, text("help.troubleshooting.catalog_h")},
		{K::Para, text("help.troubleshooting.catalog")},
		{K::Heading, text("help.troubleshooting.refresh_h")},
		{K::Para, text("help.troubleshooting.refresh")},
		{K::Heading, text("help.troubleshooting.listing_h")},
		{K::Para, text("help.troubleshooting.listing")},
		{K::Heading, text("help.troubleshooting.damaged_h")},
		{K::Para, text("help.troubleshooting.damaged")},
		{K::Heading, text("help.troubleshooting.nodevice_h")},
		{K::Para, text("help.troubleshooting.nodevice")},
		{K::Heading, text("help.troubleshooting.space_h")},
		{K::Para, text("help.troubleshooting.space")},
		{K::Heading, text("help.troubleshooting.write_h")},
		{K::Para, text("help.troubleshooting.write")},
		{K::Heading, text("help.troubleshooting.shared_h")},
		{K::Para, text("help.troubleshooting.shared")},
		{K::Heading, text("help.troubleshooting.cantremove_h")},
		{K::Para, text("help.troubleshooting.cantremove")},
		{K::Heading, text("help.troubleshooting.interrupted_h")},
		{K::Para, text("help.troubleshooting.interrupted")},
		{K::Heading, text("help.troubleshooting.cantinstall_h")},
		{K::Para, text("help.troubleshooting.cantinstall")},
		{K::Heading, text("help.troubleshooting.unpack_h")},
		{K::Para, text("help.troubleshooting.unpack")},
		{K::Heading, text("help.troubleshooting.nomusic_h")},
		{K::Para, text("help.troubleshooting.nomusic")},
		{K::Heading, text("help.troubleshooting.text_h")},
		{K::Para, text("help.troubleshooting.text")},
		{K::Heading, text("help.troubleshooting.forgotten_h")},
		{K::Para, text("help.troubleshooting.forgotten")},
		{K::Heading, text("help.troubleshooting.leaving_h")},
		{K::Para, text("help.troubleshooting.leaving")},
	};
}
} // namespace

const std::vector<Block>& topicBlocks(Topic t) {
	static std::vector<Block> all[kTopicCount];
	static unsigned made = 0; // the texts these were built from (i18n::generation starts at 1)
	if (made != i18n::generation()) {
		made = i18n::generation();
		all[0] = controls(), all[1] = installing(), all[2] = music(), all[3] = troubleshooting();
	}
	return all[(int)t];
}

} // namespace helpcontent
