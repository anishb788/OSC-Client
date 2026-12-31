// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 4d: the Licenses entries (screens/LicenseContent: the embedded files) and the licence text layout (ui/LicenseLayout) on a fake monospace
// font. Checks that the embedded texts are the repository's files byte for byte, that every word of a text reaches the screen (only line breaks change,
// nothing is trimmed), the reflow rules, that the layout can run in slices and gives the same lines, and that the memory it keeps is bounded by the text.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "Check.h"
#include "screens/LicenseContent.h"
#include "ui/LicenseLayout.h"

using namespace licenselayout;

namespace {
int fakeWidth(std::string_view t) { return (int)t.size() * 7; }   // 7 px a character, as the real font at 14 pt is close to

std::string readFile(const char* path) {
	std::ifstream f(path, std::ios::binary);
	std::stringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

std::vector<std::string> words(std::string_view s) {
	std::vector<std::string> out;
	std::string w;
	for (char c : s) {
		if (c == ' ' || c == '\n' || c == '\r' || c == '\t') { if (!w.empty()) out.push_back(w); w.clear(); }
		else w += c;
	}
	if (!w.empty()) out.push_back(w);
	return out;
}

std::string lower(std::string s) {
	for (char& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

void testEntries() {
	using namespace licensecontent;
	CHECK(count() == 3);
	CHECK(std::string(entry(0).id) == "gpl" && std::string(entry(1).id) == "ofl" && std::string(entry(2).id) == "notices");
	// The embedded text is the repository file, byte for byte (assets.S includes them).
	CHECK(std::string(entry(0).text) == readFile("LICENSE"));
	CHECK(std::string(entry(1).text) == readFile("assets/fonts/OFL.txt"));
	CHECK(std::string(entry(2).text) == readFile("THIRD_PARTY_NOTICES.txt"));
	CHECK(entry(0).text.size() > 30000 && entry(1).text.size() > 3000 && entry(2).text.size() > 40000);
	CHECK(entry(0).text.find("GNU GENERAL PUBLIC LICENSE") != std::string_view::npos && entry(0).text.find("Version 3, 29 June 2007") != std::string_view::npos);
	CHECK(entry(1).text.find("SIL OPEN FONT LICENSE Version 1.1") != std::string_view::npos);
	// The notices file covers M3's libraries (and the FreeType acknowledgement).
	const std::string_view n = entry(2).text;
	for (const char* k : {"libzip (BSD 3-clause)", "bzip2", "MD5", "FreeType", "Wii Homebrew Cursors", "drmr", "public domain", "Portions of this software are copyright (c) The FreeType Project"})
		CHECK(n.find(k) != std::string_view::npos);
	// Pill labels are short (a pill never trims them) and distinct; subtitles are non-empty; the wording rules hold for what we wrote.
	for (int i = 0; i < count(); i++) {
		CHECK(std::string(entry(i).pill).size() >= 3 && std::string(entry(i).pill).size() <= 16);
		CHECK(std::string(entry(i).subtitle).size() >= 5);
		for (int j = i + 1; j < count(); j++) CHECK(std::string(entry(i).pill) != entry(j).pill && std::string(entry(i).id) != entry(j).id);
		const std::string both = lower(std::string(entry(i).pill) + "\n" + entry(i).subtitle);
		for (const char* w : {"secure", "security", "verif", "tamper", "safe", "https", "encrypt"}) CHECK(both.find(w) == std::string::npos);
	}
}

void testParagraphs() {
	auto one = [](std::string_view src, Paragraph& p, size_t* endPos = nullptr) {
		size_t pos = 0;
		const bool ok = nextParagraph(src, pos, p);
		if (endPos) *endPos = pos;
		return ok;
	};
	Paragraph p;
	// Hard-wrapped lines of one paragraph join when the line is nearly full; a short line ends it.
	const std::string full(70, 'a');
	CHECK(one(full + "\n" + "bbb ccc\nnext para", p) && p.text == full + " bbb ccc" && p.indent == 0);
	// A short line does not join the next.
	size_t pos = 0;
	CHECK(nextParagraph("short line\nsecond line\n", pos, p) && p.text == "short line" && p.indent == 0);
	CHECK(nextParagraph("short line\nsecond line\n", pos, p) && p.text == "second line");
	// Blank lines are blank paragraphs; the end is reported.
	pos = 0;
	CHECK(nextParagraph("\n\nx", pos, p) && p.text.empty());
	CHECK(nextParagraph("\n\nx", pos, p) && p.text.empty());
	CHECK(nextParagraph("\n\nx", pos, p) && p.text == "x");
	CHECK(!nextParagraph("\n\nx", pos, p));
	// An indented first line, then flush-left lines: one paragraph, shown flush left.
	CHECK(one("  " + std::string(60, 'w') + "\nflush left\n", p) && p.text == std::string(60, 'w') + " flush left" && p.indent == 0);
	// A bigger indent change does not join (a list or a quotation).
	CHECK(one(full + "\n          deeper\n", p) && p.text == full);
	// A hanging indent of up to four joins.
	CHECK(one(std::string(64, 'h') + "\n   under\n", p) && p.text == std::string(64, 'h') + " under");
	// Rules, table rows and list items never join a line above, and a long line does not join a rule or a table row below.
	CHECK(one(full + "\n=========\n", p) && p.text == full);
	CHECK(one(full + "\nname     value\n", p) && p.text == full);
	CHECK(one(full + "\n* item\n", p) && p.text == full);
	CHECK(one(full + "\n2. item\n", p) && p.text == full);
	CHECK(one(full + "\n-- dashes\n", p) && p.text == full + " -- dashes");   // "-- " is not a list marker
	CHECK(one("==========================================================================\ntitle\n", p) && p.text.size() == 74);
	// A leading tab is four columns, a tab inside a line one space, CRLF is dropped, justified runs of spaces become one, trailing spaces go.
	CHECK(one("1.\tFirst  item  \r\n", p) && p.text == "1. First item" && p.indent == 0);
	CHECK(one("\t\tindented\n", p) && p.indent == 8 && p.text == "indented");
	// Table rows keep their gap (the layout splits them).
	CHECK(one("  libogg   BSD\n", p) && p.indent == 2 && p.text == "libogg   BSD");
	// No newline at the end of the file.
	CHECK(one("last", p) && p.text == "last");
}

// Every word of the source reaches a line, in order, and no line is wider than the column (except an unbreakable word, which the real wrap breaks).
void testFlow(std::string_view src, float width) {
	Flow f(src, width, fakeWidth);
	CHECK(!f.done() || src.empty());
	CHECK(f.step());
	CHECK(f.done() && f.progress() == 1.0f && f.estimatedHeight() == f.height());
	// Compare the text with the whitespace taken out: a word wider than the column is broken across lines (the wrap is not allowed to drop or trim it).
	std::string got, want;
	for (const Line& l : f.lines()) {
		CHECK(l.indent >= 0 && l.indent <= kMaxIndentCols * 7.0f + 0.1f);
		CHECK(!(l.rule && !l.text.empty()));
		CHECK((float)fakeWidth(l.text) <= width - l.indent + 0.5f);
		for (const std::string& w : words(l.text)) got += w;
	}
	// Expected: the source's words, minus the lines that are only a run of "=" or "-" (drawn as rules).
	std::istringstream in{std::string(src)};
	std::string line;
	while (std::getline(in, line)) {
		const auto w = words(line);
		if (w.size() == 1 && w[0].size() >= 8 && w[0].find_first_not_of(w[0][0]) == std::string::npos && std::string("=-_*~#").find(w[0][0]) != std::string::npos) continue;
		for (const std::string& x : w) want += x;
	}
	CHECK(got.size() == want.size());
	CHECK(got == want);
	CHECK(f.height() == (float)f.lines().size() * lineH());
	// Never trimmed with an ellipsis.
	for (const Line& l : f.lines()) CHECK(l.text.find("\xE2\x80\xA6") == std::string::npos);
}

// Running in slices (a yield after every paragraph) gives exactly the same lines as running once, and every call makes progress.
void testSlices(std::string_view src, float width) {
	Flow whole(src, width, fakeWidth);
	whole.step();
	Flow sliced(src, width, fakeWidth);
	int calls = 0;
	float last = 0;
	while (!sliced.done()) {
		const float before = sliced.progress();
		sliced.step([] { return true; });
		calls++;
		CHECK(sliced.progress() >= last);
		last = sliced.progress();
		CHECK(sliced.estimatedHeight() >= sliced.height());
		CHECK(sliced.progress() > before || sliced.done());
		if (calls > 100000) { CHECK(false); break; }
	}
	CHECK(calls > 10);
	CHECK(sliced.lines().size() == whole.lines().size());
	bool same = sliced.lines().size() == whole.lines().size();
	for (size_t i = 0; same && i < whole.lines().size(); i++)
		same = sliced.lines()[i].text == whole.lines()[i].text && sliced.lines()[i].indent == whole.lines()[i].indent && sliced.lines()[i].rule == whole.lines()[i].rule;
	CHECK(same);
	// A yield that says no never stops it early.
	Flow free(src, width, fakeWidth);
	CHECK(free.step([] { return false; }) && free.done());
}

// Structure on the real files, not just the words: each attribution line starts a paragraph of its own, and a continuation such as "(1) assert
// copyright" in the GPL still joins the line above.
std::vector<std::string> paragraphsOf(std::string_view src) {
	std::vector<std::string> out;
	size_t pos = 0;
	Paragraph p;
	while (nextParagraph(src, pos, p)) out.push_back(p.text);
	return out;
}
bool hasParagraph(const std::vector<std::string>& ps, const std::string& text) { return std::find(ps.begin(), ps.end(), text) != ps.end(); }
bool startsParagraph(const std::vector<std::string>& ps, const std::string& head) {
	for (const std::string& s : ps) if (s.rfind(head, 0) == 0) return true;
	return false;
}
bool containsIn(const std::vector<std::string>& ps, const std::string& part) {
	for (const std::string& s : ps) if (s.find(part) != std::string::npos) return true;
	return false;
}

void testCopyrightStructure() {
	// Synthetic: a nearly full line does not take a Copyright, "(c)", "(C)" or "©" line, nor a lettered item or an "o " bullet; "(1) " and "it) " join.
	const std::string full(70, 'a');
	Paragraph p;
	size_t pos = 0;
	for (const char* next : {"Copyright (c) 2001 A", "  Copyright 2002 B", "(c) 2001 A", "(C) 2001 A", "\xC2\xA9 2001 A", "a) item", "(a) item", "o bullet", "1) item"}) {
		pos = 0;
		const std::string src = full + "\n" + next + "\n";
		CHECK(nextParagraph(src, pos, p) && p.text == full);
	}
	for (const char* next : {"(1) assert", "it) with", "obey the rule", "copyright holders"}) {
		pos = 0;
		const std::string src = full + "\n" + next + "\n";
		CHECK(nextParagraph(src, pos, p) && p.text == full + " " + next);
	}

	// HarfBuzz (in the notices): every "Copyright ©" line is its own paragraph.
	const auto notices = paragraphsOf(licensecontent::entry(2).text);
	CHECK(hasParagraph(notices, "Copyright \xC2\xA9 2010-2022 Google, Inc."));
	CHECK(hasParagraph(notices, "Copyright \xC2\xA9 2015-2020 Ebrahim Byagowi"));
	CHECK(hasParagraph(notices, "Copyright \xC2\xA9 2013-2015 Alexei Podtelezhnikov"));
	// lwIP and bte.
	CHECK(hasParagraph(notices, "Copyright (c) 2001-2003 Swedish Institute of Computer Science."));
	CHECK(hasParagraph(notices, "Copyright (c) 2003-2004 Leon Woestenberg <leon.woestenberg@axon.tv>"));
	CHECK(startsParagraph(notices, "Copyright (c) 2003-2004 Axon Digital Design B.V., The Netherlands."));   // a long line: "All rights reserved." may follow in it
	CHECK(hasParagraph(notices, "Copyright (c) 2003 EISLAB, Lulea University of Technology."));
	// libpng's list.
	CHECK(hasParagraph(notices, "* Copyright (c) 1996-1997 Andreas Dilger.") || hasParagraph(notices, "Copyright (c) 1996-1997 Andreas Dilger."));
	// Generic: every line of every file that starts with a copyright mark starts a paragraph.
	for (int i = 0; i < licensecontent::count(); i++) {
		const std::string_view src = licensecontent::entry(i).text;
		const auto ps = paragraphsOf(src);
		size_t at = 0;
		while (at < src.size()) {
			size_t nl = src.find('\n', at);
			std::string_view line = src.substr(at, (nl == std::string_view::npos ? src.size() : nl) - at);
			at = nl == std::string_view::npos ? src.size() : nl + 1;
			size_t a = 0;
			while (a < line.size() && (line[a] == ' ' || line[a] == '\t')) a++;
			line = line.substr(a);
			if (line.rfind("Copyright", 0) != 0 && line.rfind("\xC2\xA9", 0) != 0 && line.rfind("(c)", 0) != 0 && line.rfind("(C)", 0) != 0) continue;
			bool starts = false;
			std::string head;   // the paragraphs have their runs of spaces squeezed
			for (char c : line.substr(0, 30)) if (c != ' ' || head.empty() || head.back() != ' ') head += c;
			for (const std::string& s : ps) if (s.rfind(head, 0) == 0) { starts = true; break; }
			CHECK(starts);
		}
	}
	// GPL: the how-to-apply template's name line and its "Copyright (C) <year>" line are two paragraphs; "(1) assert copyright" stays in its sentence.
	const auto gpl = paragraphsOf(licensecontent::entry(0).text);
	CHECK(hasParagraph(gpl, "Copyright (C) <year> <name of author>"));
	CHECK(containsIn(gpl, "<one line to give the program's name and a brief idea of what it does.>") &&
	      !containsIn(gpl, "does.> Copyright (C)"));
	CHECK(containsIn(gpl, " (1) assert copyright on the software, and (2) offer you this License"));
}

void testBackReturnsToList() {
	CHECK(backReturnsToList(true, false));
	CHECK(!backReturnsToList(true, true));
	CHECK(!backReturnsToList(false, false) && !backReturnsToList(false, true));
}

void testFlowShapes() {
	// Rules become rule lines; blank runs are capped; a table row is two lines, the second set in.
	{
		Flow f("===========\nTitle\n===========\n\n\n\n\nBody text here.\n  name   description of it\n", 300, fakeWidth);
		f.step();
		const auto& l = f.lines();
		CHECK(l.size() == 8);
		CHECK(l.size() > 7 && l[0].rule && l[1].text == "Title" && l[2].rule);
		CHECK(l.size() > 4 && l[3].text.empty() && l[4].text.empty() && l[5].text == "Body text here.");   // four blank lines in the file, two shown
		CHECK(l.size() > 7 && l[6].text == "name" && l[7].text == "description of it" && l[7].indent > l[6].indent);
	}
	// Empty text is done at once with no lines.
	{
		Flow f("", 300, fakeWidth);
		CHECK(f.done() && f.lines().empty() && f.height() == 0);
	}
	// A deep indent is capped; the wrap uses what is left.
	{
		const std::string src = std::string(30, ' ') + "centred title words that need to wrap around\n";   // Flow keeps a view: the text must outlive it
		Flow f(src, 160, fakeWidth);
		f.step();
		CHECK(!f.lines().empty() && f.lines()[0].indent == kMaxIndentCols * 7.0f);
		for (const Line& l : f.lines()) CHECK((float)fakeWidth(l.text) <= 160 - l.indent + 0.5f);
	}
	// A word wider than the column is broken, not dropped.
	{
		const std::string src = std::string(100, 'x') + "\n";
		Flow f(src, 140, fakeWidth);
		f.step();
		size_t chars = 0;
		for (const Line& l : f.lines()) { chars += l.text.size(); CHECK(fakeWidth(l.text) <= 140); }
		CHECK(chars == 100 && f.lines().size() > 1);
	}
	// Progress is by bytes and an unfinished layout estimates a taller text than it has so far.
	{
		std::string src;
		for (int i = 0; i < 200; i++) src += std::string(70, 'a') + " b c d\n\n";
		Flow f(src, 300, fakeWidth);
		CHECK(f.progress() == 0 && f.estimatedHeight() == 0);
		f.step([] { return true; });
		CHECK(f.progress() > 0 && f.progress() < 0.1f && f.estimatedHeight() > f.height());
	}
}

// The memory the layout keeps: the wrapped lines of the open text only. The whole GPL at the narrowest card stays a small multiple of its size.
void testBounds() {
	for (int i = 0; i < licensecontent::count(); i++) {
		const auto& e = licensecontent::entry(i);
		for (float w : {326.0f, 600.0f}) {
			Flow f(e.text, w, fakeWidth);
			f.step();
			size_t bytes = 0;
			for (const Line& l : f.lines()) bytes += l.text.size();
			CHECK(bytes <= e.text.size() * 11 / 10 + 64);   // wrapping drops spaces and rules, never adds text
			CHECK(f.lines().size() < e.text.size() / 15);   // a line carries at least 15 bytes on average
			CHECK(f.lines().size() >= e.text.size() / 130);
		}
	}
}
} // namespace

int main() {
	testEntries();
	testParagraphs();
	testBackReturnsToList();
	testFlowShapes();
	testCopyrightStructure();
	for (int i = 0; i < licensecontent::count(); i++)
		for (float w : {326.0f, 450.0f, 600.0f}) {
			testFlow(licensecontent::entry(i).text, w);
			testSlices(licensecontent::entry(i).text, w);
		}
	testBounds();
	return checkReport("license_test");
}
