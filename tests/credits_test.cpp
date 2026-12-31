// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 4d: the Credits text (screens/CreditsContent), its layout (ui/CreditsLayout) on a fake monospace font, and the scroll rules the Credits and
// Licenses screens share (ui/ScrollPane.h, the pure part). Checks the approved blocks, that M3's libraries are named, the wording rules (plain HTTP only:
// no mention of connection security), and that the layout wraps inside the columns, never trims text and never overlaps lines at 640x480 and 854x480.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <sstream>
#include <string>

#include "Check.h"
#include "core/Version.h"
#include "screens/CreditsContent.h"
#include "ui/CreditsLayout.h"
#include "ui/ScrollPane.h"

using namespace creditslayout;

namespace {
// Half the point size a character, bold a little wider: a fair stand-in for the real font.
int fakeWidth(Style s, std::string_view t) {
	const auto sp = spec(s);
	return (int)std::ceil((double)t.size() * sp.pt * 0.5 * (sp.bold ? 1.08 : 1.0));
}

std::string lower(std::string s) {
	for (char& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

void testContent() {
	const Header h = creditscontent::header();
	CHECK(h.title == kAppName);
	CHECK(h.sub == std::string(OPENSHOP_VERSION) + " \xC2\xB7 an Open Shop Channel client");
	const auto& b = creditscontent::blocks();
	CHECK(b.size() == 5);
	CHECK(b[4].label == "CURSORS" && b[4].text == "Wii Homebrew Cursors by drmr");
	CHECK(b[0].label == "APP CATALOG" && b[0].text == "The Open Shop Channel and the OSC Team, via Repository Manager");
	CHECK(b[1].label == "APPS" && b[1].text == "Every app, icon and description belongs to its authors");
	CHECK(b[2].label == "FONT" && b[2].text == "M PLUS Rounded 1c, M+ FONTS Project (SIL Open Font License 1.1). Also in fonts/fallback.ttf, for Japanese and other text.");
	CHECK(b[3].label == "BUILT WITH");
	// The approved list, in order, then M3's libraries (user decision Q5 = A).
	const std::string& bw = b[3].text;
	const char* order[] = {"devkitPro", "libogc", "SDL2", "SDL2_ttf", "SDL2_mixer", "SDL2_image", "jansson", "libzip", "bzip2", "MD5"};
	size_t at = 0;
	for (const char* name : order) {
		const size_t f = bw.find(name, at);
		CHECK(f != std::string::npos);
		if (f != std::string::npos) at = f;
	}
	CHECK(bw.find("libzip (BSD-3-Clause)") != std::string::npos);
	CHECK(std::string(creditscontent::fineLine()) == "OpenShop is a fan project and is not affiliated with or endorsed by Nintendo.");
	// Every label is in capitals and short enough never to wrap (it is not wrapped).
	for (const Block& bl : b) {
		CHECK(!bl.label.empty() && bl.label.size() <= 14);
		for (char c : bl.label) CHECK(!std::islower((unsigned char)c));
	}
}

// Plain HTTP only, and nothing the wording check forbids, in every string a user can read here.
void testWording() {
	std::string all = creditscontent::header().sub + "\n" + creditscontent::fineLine();
	for (const Block& b : creditscontent::blocks()) all += "\n" + b.label + "\n" + b.text;
	all = lower(all);
	for (const char* w : {"secure", "security", "verif", "tamper", "safe", "https", "encrypt", "ssl", "tls"}) CHECK(all.find(w) == std::string::npos);
}

float maxRight(const Doc& d, float x0, float x1) {   // widest right edge among runs starting in [x0, x1)
	float r = 0;
	for (const Run& run : d.runs)
		if (run.x >= x0 && run.x < x1) r = std::max(r, run.x + (float)fakeWidth(run.style, run.text));
	return r;
}

void testLayout(float width) {
	const Doc d = build(creditscontent::header(), creditscontent::blocks(), creditscontent::fineLine(), width, fakeWidth);
	CHECK(d.height > 0);
	CHECK(!d.runs.empty());
	// Nothing is wider than the column it sits in, and nothing starts or ends outside the content.
	const float colW = std::floor((width - kColGap) / 2);
	for (const Run& r : d.runs) {
		const float w = (float)fakeWidth(r.style, r.text);
		CHECK(r.x >= 0 && r.x + w <= width + 0.5f);
		CHECK(r.y >= 0 && r.y + lineHeight(r.style) <= d.height + 0.5f);
		if (r.style == Style::Body) CHECK(w <= colW + 0.5f);
	}
	for (const Rect& r : d.rules) CHECK(r.x == 0 && r.w == width && r.y >= 0 && r.y < d.height);
	// Every word of the text is there (wrapped, never trimmed): the Body lines are split into words and each word of each block must be one of them.
	std::set<std::string> have;
	for (const Run& r : d.runs) {
		if (r.style != Style::Body) continue;
		std::istringstream in(r.text);
		for (std::string w; in >> w;) have.insert(w);
	}
	std::string body;
	for (const Run& r : d.runs) if (r.style == Style::Body) body += r.text + " ";
	for (const Block& b : creditscontent::blocks()) {
		std::istringstream in(b.text);
		for (std::string w; in >> w;) CHECK(have.count(w) == 1);
	}
	CHECK(body.find("...") == std::string::npos && body.find("\xE2\x80\xA6") == std::string::npos);
	// The labels: APP CATALOG, FONT and CURSORS in the left column, APPS and BUILT WITH in the right one.
	for (const Run& r : d.runs) {
		if (r.style != Style::Label) continue;
		if (r.text == "APP CATALOG" || r.text == "FONT" || r.text == "CURSORS") CHECK(r.x == 0);
		else CHECK(r.x == colW + kColGap);
	}
	// A row's two labels share a top; the second row starts below everything in the first.
	float yApp = -1, yApps = -1, yFont = -1, yBuilt = -1, bottomRow1 = 0;
	for (const Run& r : d.runs) {
		if (r.style == Style::Label) {
			if (r.text == "APP CATALOG") yApp = r.y;
			if (r.text == "APPS") yApps = r.y;
			if (r.text == "FONT") yFont = r.y;
			if (r.text == "BUILT WITH") yBuilt = r.y;
		}
	}
	CHECK(yApp == yApps && yFont == yBuilt && yFont > yApp);
	for (const Run& r : d.runs) if (r.style == Style::Body && r.y < yFont) bottomRow1 = std::max(bottomRow1, r.y + lineHeight(Style::Body));
	CHECK(bottomRow1 <= yFont);
	// No two lines of one column overlap.
	for (size_t i = 0; i < d.runs.size(); i++)
		for (size_t j = i + 1; j < d.runs.size(); j++) {
			const Run &a = d.runs[i], &b = d.runs[j];
			const bool sameCol = std::abs(a.x - b.x) < 1 && a.style != Style::Version && b.style != Style::Version;
			if (!sameCol) continue;
			CHECK(a.y + lineHeight(a.style) <= b.y + 0.5f || b.y + lineHeight(b.style) <= a.y + 0.5f);
		}
	// The fine print is the last thing and is as wide as the content allows.
	const Run* last = nullptr;
	for (const Run& r : d.runs) if (!last || r.y > last->y) last = &r;
	CHECK(last && last->style == Style::Fine);
	CHECK(maxRight(d, 0, 1) <= width + 0.5f);
}

// Header: the version line sits right after the name on the same baseline when it fits (854), under it when it does not.
void testHeader() {
	const Header h = creditscontent::header();
	const Doc wide = build(h, creditscontent::blocks(), creditscontent::fineLine(), 600, fakeWidth);
	const Run* title = nullptr; const Run* sub = nullptr;
	for (const Run& r : wide.runs) { if (r.style == Style::Title) title = &r; if (r.style == Style::Version && !sub) sub = &r; }
	CHECK(title && sub);
	if (title && sub) {
		CHECK(sub->x > 0 && sub->text == h.sub);   // beside the name, on one line
		CHECK(std::abs((sub->y + lineHeight(Style::Version)) - (title->y + lineHeight(Style::Title))) <= 3);   // bottoms line up (same baseline, near enough)
	}
	const Doc narrow = build(h, creditscontent::blocks(), creditscontent::fineLine(), 200, fakeWidth);
	int subLines = 0;
	for (const Run& r : narrow.runs) if (r.style == Style::Version) { subLines++; CHECK(r.x == 0 && r.y >= lineHeight(Style::Title)); }
	CHECK(subLines >= 1);
	// An odd number of blocks and no fine print lay out too.
	const std::vector<Block> three(creditscontent::blocks().begin(), creditscontent::blocks().begin() + 3);
	const Doc d3 = build(h, three, "", 400, fakeWidth);
	CHECK(d3.height > 0);
	const Doc d0 = build(h, {}, "", 400, fakeWidth);
	CHECK(d0.height > 0 && d0.height < wide.height);
}

void testScrollRules() {
	using scrollpane::moved;
	const float lh = 21, view = 200;
	// Nothing to scroll: always 0.
	CHECK(moved(50, 0, view, lh, BTN_DOWN, BTN_PLUS, -3) == 0);
	// D-pad: two lines; clamp both ends.
	CHECK(moved(0, 500, view, lh, BTN_DOWN, 0, 0) == 2 * lh);
	CHECK(moved(10, 500, view, lh, BTN_UP, 0, 0) == 0);
	CHECK(moved(490, 500, view, lh, BTN_DOWN, 0, 0) == 500);
	// Ignored when the D-pad is not in the card.
	CHECK(moved(100, 500, view, lh, BTN_DOWN, 0, 0, false) == 100);
	// + / -: a page less one and a half lines (always at least one line).
	CHECK(moved(0, 500, view, lh, 0, BTN_PLUS, 0) == view - lh * 1.5f);
	CHECK(moved(300, 500, view, lh, 0, BTN_MINUS, 0) == 300 - (view - lh * 1.5f));
	CHECK(moved(0, 500, 10, lh, 0, BTN_PLUS, 0) == lh);
	// The wheel: three lines a step, up is positive.
	CHECK(moved(200, 500, view, lh, 0, 0, 1) == 200 - 3 * lh);
	CHECK(moved(200, 500, view, lh, 0, 0, -2) == 200 + 6 * lh);
	CHECK(moved(100, 500, view, lh, 0, 0, 0) == 100);
	// + keeps working with the D-pad disabled (a pointer resting on the card).
	CHECK(moved(0, 500, view, lh, BTN_DOWN, BTN_PLUS, 0, false) == view - lh * 1.5f);
}
} // namespace

int main() {
	testContent();
	testWording();
	testLayout(392 - scrollpane::kScrollGap);   // 640x480: card 448 wide, 28 padding each side
	testLayout(662 - 56 - scrollpane::kScrollGap);   // 854x480: card 662 wide
	testHeader();
	testScrollRules();
	return checkReport("credits_test");
}
