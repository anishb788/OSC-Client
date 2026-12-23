// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/LicenseLayout.h"

#include <algorithm>
#include <utility>

#include "gfx/Wrap.h"

namespace licenselayout {

namespace {
// One physical line of the source, without its line break, with tabs expanded: {indent, body}.
struct Raw { int indent = 0; std::string body; };

Raw readLine(std::string_view src, size_t& pos) {
	size_t nl = src.find('\n', pos);
	size_t end = nl == std::string_view::npos ? src.size() : nl;
	std::string_view line = src.substr(pos, end - pos);
	pos = nl == std::string_view::npos ? src.size() : nl + 1;
	std::string s;
	s.reserve(line.size());
	bool leading = true;   // a tab before the first character is an indent (four columns); a tab inside the line ("1.<tab>The origin") is one space
	for (char c : line) {
		if (c == '\r') continue;
		if (c != ' ' && c != '\t') leading = false;
		if (c == '\t') s += leading ? "    " : " ";
		else s += c;
	}
	size_t a = 0;
	while (a < s.size() && s[a] == ' ') a++;
	size_t b = s.size();
	while (b > a && s[b - 1] == ' ') b--;
	return {(int)a, s.substr(a, b - a)};
}

bool isRule(const std::string& s) {
	if (s.size() < 8) return false;
	const char c = s[0];
	if (c != '=' && c != '-' && c != '_' && c != '*' && c != '~' && c != '#') return false;
	return s.find_first_not_of(c) == std::string::npos;
}
// The columns of a table (the summary at the top of the notices file): exactly one run of three or more spaces inside the line and no other run of two
// or more. Justified prose has many runs, so it is not a table.
bool isTableRow(const std::string& s) {
	int wide = 0, runs = 0;
	for (size_t i = 0; i < s.size();) {
		if (s[i] != ' ') { i++; continue; }
		size_t j = i;
		while (j < s.size() && s[j] == ' ') j++;
		const size_t n = j - i;
		if (n >= 3) wide++;
		if (n >= 2) runs++;
		i = j;
	}
	return wide == 1 && runs == 1;
}

// Prose: runs of spaces (justified text, two spaces after a full stop) become one space.
std::string squeeze(const std::string& s) {
	std::string o;
	o.reserve(s.size());
	for (char c : s)
		if (c != ' ' || o.empty() || o.back() != ' ') o += c;
	return o;
}

bool startsWith(const std::string& s, const char* p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }

// A line that starts a list item ("* ", "- ", "+ ", "o ", "12. ", "a) ", "(a) ") or a copyright line ("Copyright ...", "(c) ...", "(C) ...", "© ...";
// each is its own line of the notice): it is never the continuation of the line above. A bare "(1) " is not an item: in the GPL it is the next
// words of a sentence ("(1) assert copyright on the software"). A two-letter "it) " is not one either (a continuation in the GPL's section 7).
bool startsItem(const std::string& s) {
	if (s.size() >= 2 && (s[0] == '*' || s[0] == '-' || s[0] == '+' || s[0] == 'o') && s[1] == ' ') return true;
	if (startsWith(s, "Copyright") || startsWith(s, "(c)") || startsWith(s, "(C)") || startsWith(s, "\xC2\xA9")) return true;
	const bool paren = !s.empty() && s[0] == '(';
	const size_t a = paren ? 1 : 0;
	if (s.size() >= a + 3 && s[a + 1] == ')' && s[a + 2] == ' ' && s[a] >= 'a' && s[a] <= 'z') return true;   // "a) " and "(a) "
	size_t i = 0;
	while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
	if (!paren && (i == 1 || i == 2) && s.size() > i + 1 && s[i] == ')' && s[i + 1] == ' ') return true;   // "1) " and "12) "
	return i > 0 && i <= 3 && i + 1 < s.size() && s[i] == '.' && s[i + 1] == ' ';
}

// Splits a table row at its first run of three or more spaces: {name, description}. Without such a run the whole text is the name.
std::pair<std::string, std::string> splitColumns(const std::string& s) {
	const size_t at = s.find("   ");
	if (at == std::string::npos) return {s, std::string()};
	size_t b = at;
	while (b < s.size() && s[b] == ' ') b++;
	return {s.substr(0, at), s.substr(b)};
}

// Can a line that was `cols` columns wide and has this body continue on the next line?
bool joinsNext(const Raw& cur, int cols) {
	return cols >= kJoinMinCols && !cur.body.empty() && !isRule(cur.body) && !isTableRow(cur.body);
}
} // namespace

bool nextParagraph(std::string_view src, size_t& pos, Paragraph& out) {
	if (pos >= src.size()) return false;
	Raw first = readLine(src, pos);
	out.indent = first.indent;
	out.text = first.body;
	if (first.body.empty()) { out.indent = 0; return true; }
	int cols = first.indent + (int)first.body.size();
	Raw cur = first;
	bool isFirst = true;
	while (pos < src.size() && joinsNext(cur, cols)) {
		size_t peek = pos;
		Raw nxt = readLine(src, peek);
		if (nxt.body.empty() || isRule(nxt.body) || isTableRow(nxt.body) || startsItem(nxt.body)) break;
		// The same indent continues the paragraph. After its first line a paragraph may also change indent a little: an indented first line
		// ("  The GNU ..." then flush-left lines) or a hanging indent ("1. The origin ..." then lines indented under it).
		const int diff = nxt.indent > cur.indent ? nxt.indent - cur.indent : cur.indent - nxt.indent;
		if (diff != 0 && !(isFirst && diff <= kMaxIndentChange)) break;
		pos = peek;
		out.text += ' ';
		out.text += nxt.body;
		out.indent = std::min(out.indent, nxt.indent);
		cur = nxt;
		cols = nxt.indent + (int)nxt.body.size();
		isFirst = false;
	}
	if (!isTableRow(out.text)) out.text = squeeze(out.text);
	return true;
}

Flow::Flow(std::string_view source, float width, MeasureFn measure) : src_(source), width_(width), measure_(std::move(measure)) {
	spaceW_ = (float)std::max(1, measure_(" "));
	if (src_.empty()) done_ = true;
}

bool Flow::step(const std::function<bool()>& yield) {
	Paragraph p;
	while (!done_) {
		if (!nextParagraph(src_, pos_, p)) { done_ = true; break; }
		if (p.text.empty()) {
			if (++blankRun_ <= kMaxBlankRun) lines_.push_back({});
		} else if (isRule(p.text)) {
			blankRun_ = 0;
			Line l;
			l.rule = true;
			lines_.push_back(l);
		} else {
			blankRun_ = 0;
			// A deep indent (a centred title) is drawn at a fixed small one; the text is wrapped inside what is left.
			const float indent = std::min((float)p.indent, (float)kMaxIndentCols) * spaceW_;
			if (isTableRow(p.text)) {
				// The columns of a table cannot line up in a proportional font: the first column on a line, the second under it, set in.
				const auto cols = splitColumns(p.text);
				addWrapped(cols.first, indent);
				addWrapped(squeeze(cols.second), indent + 2 * spaceW_);
			} else {
				addWrapped(p.text, indent);
			}
		}
		if (pos_ >= src_.size()) done_ = true;
		if (!done_ && yield && yield()) return false;
	}
	return true;
}

void Flow::addWrapped(const std::string& text, float indent) {
	// The wrap sums the widths of the words, which ignores kerning and the rounding of each word, so a finished line can measure wider than the column
	// (17 px on a 326 px column with the real font). Each line is measured whole; when one is too wide, the paragraph is wrapped again, narrower by the
	// excess (the word widths are cached, so a retry is cheap). A few tries (kMaxRewraps), then the lines are taken as they are.
	int maxW = std::max(1, (int)(width_ - indent));
	const int limit = maxW;
	std::vector<std::string> lines;
	for (int attempt = 0; attempt < kMaxRewraps; attempt++) {
		textwrap::Wrapper w([this](std::string_view s) { return measure_(s); }, text, maxW);
		w.step();
		lines = w.lines();
		int worst = 0;
		for (const std::string& ln : lines) worst = std::max(worst, measure_(ln) - limit);
		if (worst <= 0 || maxW <= 1) break;
		maxW = std::max(1, maxW - worst - 1);
	}
	for (std::string& ln : lines) lines_.push_back({indent, std::move(ln), false});
}

float Flow::progress() const {
	if (done_ || src_.empty()) return 1.0f;
	return std::min(1.0f, (float)pos_ / (float)src_.size());
}

float Flow::estimatedHeight() const {
	const float p = progress();
	if (p >= 1.0f || p <= 0.0f) return height();
	return std::max(height(), height() / p);
}

} // namespace licenselayout
