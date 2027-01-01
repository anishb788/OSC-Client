// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 4c: the Help text (screens/HelpContent) and its layout (ui/HelpLayout) on a fake monospace font. Checks that every topic has content, that
// the wording rules hold (plain HTTP only: no mention of connection security; "checked" and "damaged" for the file checks), that the Controls table
// matches what platform::poll maps (written out here as the expected rows), and that the layout never trims text, never overlaps lines and fits
// the width at 640x480 and 854x480.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <string>

#include "Check.h"
#include "core/I18n.h"
#include "gfx/GlyphText.h"
#include "screens/HelpContent.h"
#include "ui/HelpLayout.h"
#include "ui/ScrollPane.h"

using namespace helpcontent;

namespace {
// 7 px a character at 14-15 pt, scaled with the point size, and bold a little wider: a fair stand-in for the real font.
int fakeWidth(helplayout::Style s, std::string_view t) {
	const auto sp = helplayout::spec(s);
	return (int)std::ceil((double)t.size() * sp.pt * 0.5 * (sp.bold ? 1.08 : 1.0));
}

std::string lower(std::string s) {
	for (char& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

std::string allText(Topic t) {
	std::string s;
	for (const Block& b : topicBlocks(t)) s += b.text + "\n";
	if (t == Topic::Controls)
		for (const ControlRow& r : controlRows()) {
			for (const std::string& c : r.buttons) s += c + " ";
			s += r.action + "\n";
		}
	return s;
}

// True when `w` occurs in `text` at the start of a word (a letter-run) and, except for the stems, ends there too.
bool hasWord(const std::string& text, const std::string& w) {
	const bool stem = w == "verif" || w == "encrypt" || w == "tamper";   // entries meant as stems: verify, encrypted, tampering
	for (size_t at = text.find(w); at != std::string::npos; at = text.find(w, at + 1)) {
		const bool startOk = at == 0 || !std::isalpha((unsigned char)text[at - 1]);
		const size_t end = at + w.size();
		const bool endOk = stem || end >= text.size() || !std::isalpha((unsigned char)text[end]);
		if (startOk && endOk) return true;
	}
	return false;
}

void testTopics() {
	CHECK(std::string(topicTitle(Topic::Controls)) == "Controls" && std::string(topicTitle(Topic::Installing)) == "Installing apps");
	CHECK(std::string(topicTitle(Topic::Music)) == "Background music" && std::string(topicTitle(Topic::Troubleshooting)) == "Troubleshooting");
	for (int i = 0; i < kTopicCount; i++) {
		const auto& b = topicBlocks((Topic)i);
		CHECK(!b.empty());
		int tables = 0;
		for (const Block& x : b) {
			if (x.kind == BlockKind::Table) tables++;
			else CHECK(!x.text.empty());
		}
		CHECK(tables == (i == (int)Topic::Controls ? 1 : 0));
	}
	// Controls ends with the keyboard line.
	CHECK(topicBlocks(Topic::Controls).back().text == "A USB keyboard can type in Search.");
}

void testWording() {
	// The words tools/wording_check.py bans, plus anything about the connection's security or a web address scheme.
	const char* banned[] = {"secure", "security", "verif", "tamper", "safe", "https", "http", "encrypt", "ssl", "tls", "certificate"};
	for (int i = 0; i < kTopicCount; i++) {
		// Whole words (and words that begin with a stem such as "verif"), not substrings, so an innocent word such as "unsafely" or "tlsx" never trips it.
		const std::string t = lower(allText((Topic)i));
		for (const char* w : banned) CHECK(!hasWord(t, w));
	}
	// The topic that describes installs names the shipped features, in the words the screens use.
	const std::string inst = allText(Topic::Installing);
	for (const char* need : {"Show apps on", "Download", "Update", "Update all", "Download anyway", "Delete", "Replace", "Retry", "Cancel", "Remove", "SD card", "USB drive",
	                         "downloaded and checked", "nothing is removed", "removed completely", "Clear finished", "Nothing was changed"})
		CHECK(inst.find(need) != std::string::npos);
	for (const char* need : {"the SD card, or the USB drive when there's no SD card", "Show apps on overrides this", "remembers your choice",
	                         "a Wii with no SD card uses the USB drive"})
		CHECK(inst.find(need) != std::string::npos);
	CHECK(inst.find("Homebrew Channel lists") == std::string::npos); // removed by the user (2026-12-25)
	const std::string tr = allText(Topic::Troubleshooting);
	for (const char* need : {"The shop's file doesn't match its listing right now", "The download was damaged", "No SD card or USB drive found", "Not enough space",
	                         "isn't connected to the internet", "Couldn't refresh", "Could not load the catalog"})
		CHECK(tr.find(need) != std::string::npos);
	CHECK(tr.find("If you need the app now, turning off Check downloads installs the file anyway.") != std::string::npos);
	CHECK(inst.find("Check downloads") == std::string::npos); // only Troubleshooting mentions the setting (C4)
	for (const char* need : {"Install anyway", "Update anyway", "Up next", "Finished", "the download arrow", "the circular arrows",
	                         "My settings are forgotten", "Text is hard to read", "set Text size to Large", "also keeps files in a folder this app needs", "can't be removed completely",
	                         "has no saved copy of the catalog", "queues the updates"})
		CHECK((inst + tr).find(need) != std::string::npos);
	for (const char* need : {"bgm.mp3", "apps/OpenShop/music", "200 tracks", "16 MB", "from 0 to 10", "Open Settings, then Music", "previous track",
	                         "play or stop", "In order", "Shuffle", "Repeat one", "Press [1]", "everything on the Music screen except Sound effects"})
		CHECK(glyphtext::plain(allText(Topic::Music)).find(need) != std::string::npos);
	// M5 H6c: no button is named as a word. The sliders' "- or +" are the on-screen buttons of the Music screen.
	for (int i = 0; i < kTopicCount; i++) {
		std::string t;
		for (const Block& b : topicBlocks((Topic)i)) t += b.text + "\n";
		for (const char* named : {"press A", "A to ", " B ", "D-pad", "HOME", "Button 1", "button 1", "Press 1", "press 1"}) CHECK(t.find(named) == std::string::npos);
	}
	// No "..." or ellipsis character anywhere: the text is complete, never cut.
	for (int i = 0; i < kTopicCount; i++) CHECK(allText((Topic)i).find("...") == std::string::npos);
}

void testControlsTable() {
	CHECK(tr(kControlHeaderKeys[0]) == "Button" && tr(kControlHeaderKeys[1]) == "Action");
	const auto& r = controlRows();
	// What platform::poll maps on the Wii (Platform.cpp): A confirms, B backs, the D-pad moves, + / - page, 1 = music, HOME = the exit menu.
	// M5 H6c: the cells are glyphs, compared by their names.
	CHECK(r.size() == 8);
	const char* const buttons[8] = {"[Point] + [A]", "[D-pad]", "[B]", "Hold [B] and drag [Point]", "[+]", "[-]", "[1]", "[HOME]"};
	const char* const actions[8] = {"Select", "Move between items", "Back", "Scroll", "Next page, or scroll down", "Previous page, or scroll up",
	                                "Play or stop music", "Exit (it asks first)"};
	for (size_t i = 0; i < 8; i++) {
		CHECK(r[i].buttons.size() == 1 && glyphtext::plain(r[i].buttons[0]) == buttons[i] && r[i].action == actions[i]);
		if (i != 0 && i != 3) CHECK(r[i].buttons[0].size() == glyphtext::kMarkBytes); // the glyph alone, no key cap round it
	}
}

bool overlap(float a0, float a1, float b0, float b1) { return a0 < b1 - 0.01f && b0 < a1 - 0.01f; }

void testLayout(float width) {
	for (int i = 0; i < kTopicCount; i++) {
		const helplayout::Doc d = helplayout::build(topicBlocks((Topic)i), controlRows(), width, fakeWidth);
		CHECK(!d.runs.empty() && d.height > 0);
		// Every word of every block is somewhere in the runs, in order: wrapping never drops or trims text.
		std::string joined;
		for (const helplayout::Run& r : d.runs) joined += r.text + " ";
		size_t at = 0;
		bool inOrder = true;
		for (const Block& b : topicBlocks((Topic)i)) {
			if (b.kind == BlockKind::Table) continue;
			size_t p = 0;
			while (p < b.text.size()) {
				size_t e = b.text.find(' ', p);
				if (e == std::string::npos) e = b.text.size();
				const std::string w = b.text.substr(p, e - p);
				if (!w.empty()) {
					const size_t f = joined.find(w, at);
					if (f == std::string::npos) { inOrder = false; break; }
					at = f + w.size();
				}
				p = e + 1;
			}
		}
		CHECK(inOrder);
		CHECK(joined.find("...") == std::string::npos);
		for (const helplayout::Run& r : d.runs) {
			// Inside the column; a run never wider than it (a single word wider than the column is the only exception, and there is none).
			CHECK(r.x >= 0 && r.y >= 0 && r.y + helplayout::lineHeight(r.style) <= d.height + 0.5f);
			CHECK(r.x + (float)fakeWidth(r.style, r.text) <= width + 0.5f);
		}
		// Runs of the same column on different lines never overlap vertically (two runs at the same x are never on top of each other).
		std::set<std::pair<int, int>> seen;
		for (const helplayout::Run& r : d.runs) {
			const bool fresh = seen.insert({(int)std::lround(r.x), (int)std::lround(r.y)}).second;
			CHECK(fresh);
		}
		for (size_t a = 0; a < d.runs.size(); a++)
			for (size_t b = a + 1; b < d.runs.size(); b++) {
				const auto &p = d.runs[a], &q = d.runs[b];
				if (std::fabs(p.x - q.x) > 0.01f) continue;
				CHECK(!overlap(p.y, p.y + helplayout::lineHeight(p.style), q.y, q.y + helplayout::lineHeight(q.style)));
			}
		for (const Rect& c : d.caps) CHECK(c.x >= 0 && c.right() <= width + 0.5f && c.bottom() <= d.height + 0.5f);
		// Heights grow as the column narrows (more wrapping), and a taller topic scrolls in the card at 480 high (324 - 20 = 304).
		const helplayout::Doc narrow = helplayout::build(topicBlocks((Topic)i), controlRows(), width * 0.8f, fakeWidth);
		// Not for Controls: a tall glyph makes its line taller, so a wrap that puts two of them on one line can be shorter.
		if ((Topic)i != Topic::Controls) CHECK(narrow.height >= d.height - 0.01f);
	}
}

// A cap whose text wraps is taller; whatever follows it in the same cell, beside it or below, and the next row, stay clear of it.
void testWrappedCapStacking(float width) {
	const std::string longCap = "Hold B and drag Pointer until the list reaches the very end";
	for (const std::vector<std::string>& cell : {std::vector<std::string>{longCap, "A"}, {longCap, longCap}, {"A", longCap, "B", "HOME"}}) {
		const helplayout::Doc d = helplayout::build(topicBlocks(Topic::Controls), {{cell, "Scroll"}, {{"A"}, "Select"}}, width, fakeWidth);
		CHECK(d.caps.size() == cell.size() + 1);
		bool wrapped = false;
		for (const Rect& c : d.caps) wrapped |= c.h > helplayout::capH();
		CHECK(wrapped);
		for (size_t a = 0; a < d.caps.size(); a++)
			for (size_t b = a + 1; b < d.caps.size(); b++) {
				const Rect &p = d.caps[a], &q = d.caps[b];
				CHECK(!(overlap(p.x, p.right(), q.x, q.right()) && overlap(p.y, p.bottom(), q.y, q.bottom())));
			}
		for (size_t a = 0; a < cell.size(); a++) CHECK(d.caps[a].bottom() <= d.caps.back().y && d.caps[a].bottom() <= d.rules[1].y);
	}
}

void testScrollAndTable() {
	const float w640 = 640 - 254 - 24 - 28 - scrollpane::kScrollGap;   // the card's text width at 640
	const helplayout::Doc c = helplayout::build(topicBlocks(Topic::Controls), controlRows(), w640, fakeWidth);
	CHECK(c.caps.empty());                    // every button is a glyph: no key caps
	CHECK(c.rules.size() == 9);               // under the header and under each of the 8 rows
	CHECK(c.height < 440);                    // the table topic is not much more than a screenful at 640x480 (it scrolls a little)
	const helplayout::Doc t = helplayout::build(topicBlocks(Topic::Troubleshooting), controlRows(), w640, fakeWidth);
	const helplayout::Doc i = helplayout::build(topicBlocks(Topic::Installing), controlRows(), w640, fakeWidth);
	CHECK(t.height > 304 && i.height > 304);  // these two scroll
	// A row with no button reads "None", and two buttons in one cell have "or" between them (no row of today's table does either; M5 12a may).
	const helplayout::Doc other = helplayout::build({{helpcontent::BlockKind::Table, ""}}, {{{}, "Scroll"}, {{"+", "R"}, "Next"}}, w640, fakeWidth);
	bool none = false, orRun = false;
	for (const helplayout::Run& r : other.runs) { none |= r.text == "None"; orRun |= r.text == "or"; }
	CHECK(none && orRun);
	// B in the card returns to the topics only with the D-pad; with the pointer in use B leaves (the card has focus just from hovering).
	CHECK(helplayout::backReturnsToTopics(true, false));
	CHECK(!helplayout::backReturnsToTopics(true, true));
	CHECK(!helplayout::backReturnsToTopics(false, false) && !helplayout::backReturnsToTopics(false, true));
	// Empty input.
	const helplayout::Doc e = helplayout::build({}, {}, 300, fakeWidth);
	CHECK(e.runs.empty() && e.height == 0);
}
} // namespace

// M5 H6b: a glyph in Help gets no key cap, and a line holding a tall one is taller.
void testGlyphLines() {
	using helplayout::Style;
	const std::string a = glyphtext::mark(glyphs::Button::A);
	const std::vector<helpcontent::ControlRow> plain{{{"A"}, "Select"}}, glyph{{{a}, "Select"}};
	const std::vector<Block> table{{helpcontent::BlockKind::Table, ""}};
	const helplayout::Doc p = helplayout::build(table, plain, 340, fakeWidth), g = helplayout::build(table, glyph, 340, fakeWidth);
	CHECK(p.caps.size() == 1 && g.caps.empty()); // the glyph is the button
	const float need = (float)glyphtext::glyphLineHeight(a, helplayout::spec(Style::Cap).pt);
	CHECK(need > helplayout::capH() && std::abs(g.height - p.height - (need - helplayout::capH())) <= 1.0f);
	const std::vector<Block> para{{helpcontent::BlockKind::Para, "one\n" + a + "\nthree"}};
	const helplayout::Doc d = helplayout::build(para, {}, 300, fakeWidth);
	CHECK(d.runs.size() == 3);
	if (d.runs.size() == 3) {
		const float lh = helplayout::lineHeight(Style::Para), top = d.runs[1].y + lh / 2;
		const float half = (float)glyphs::extent(glyphs::ControllerFamily::WiiRemote, glyphs::Button::A, helplayout::spec(Style::Para).pt).h / 2;
		CHECK(top - half >= d.runs[0].y + lh && top + half <= d.runs[2].y); // the glyph overlaps neither neighbour
		CHECK(d.runs[2].y - d.runs[0].y > 2 * lh);
	}
}

int main() {
	testGlyphLines();
	testTopics();
	testWording();
	testControlsTable();
	testLayout(362 - 28 - scrollpane::kScrollGap);
	testLayout(576 - 28 - scrollpane::kScrollGap);
	testScrollAndTable();
	testWrappedCapStacking(362 - 28 - scrollpane::kScrollGap);
	testWrappedCapStacking(576 - 28 - scrollpane::kScrollGap);
	// M4 Increment 9: the same layout rules with Large text.
	textsize::setScale(textsize::kLargeScale);
	testLayout(362 - 28 - scrollpane::kScrollGap);
	testLayout(576 - 28 - scrollpane::kScrollGap);
	testWrappedCapStacking(362 - 28 - scrollpane::kScrollGap);
	testWrappedCapStacking(576 - 28 - scrollpane::kScrollGap);
	textsize::setScale(1.0f);
	return checkReport("help_test");
}
