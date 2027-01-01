// textwrap::Wrapper (gfx/Wrap.h) with a fake font: ASCII is 10 px wide, any other character 25 px. No SDL.
#include <cstdio>
#include <string>
#include <vector>

#include <algorithm>

#include "gfx/GlyphText.h"
#include "gfx/TextRuns.h"
#include "gfx/Wrap.h"

static int failures = 0;
#define CHECK(c) \
	do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

using namespace textwrap;

static int g_calls = 0;
static int fakeWidth(std::string_view s) {
	g_calls++;
	int w = 0;
	for (size_t i = 0; i < s.size(); i = charEnd(s, i)) w += (unsigned char)s[i] < 0x80 ? 10 : 25;
	return w;
}

static std::vector<std::string> wrapAll(std::string_view text, int maxW, size_t maxLines = 0, bool* truncated = nullptr) {
	Wrapper w(fakeWidth, text, maxW, maxLines);
	w.step();
	CHECK(w.done());
	if (truncated) *truncated = w.truncated();
	return w.lines();
}

static bool validUtf8(const std::string& s) {
	for (size_t i = 0; i < s.size();) {
		unsigned char c = (unsigned char)s[i];
		size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
		if (!n || i + n > s.size()) return false;
		for (size_t k = 1; k < n; k++) if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
		i += n;
	}
	return true;
}

static void testBasic() {
	auto l = wrapAll("one two three four", 100);   // 10 characters per line
	CHECK((l == std::vector<std::string>{"one two", "three four"}));
	CHECK((wrapAll("", 90) == std::vector<std::string>{""}));   // one blank paragraph
	// Paragraphs, blank lines, CR dropped.
	l = wrapAll("a b\r\n\r\nc", 90);
	CHECK((l == std::vector<std::string>{"a b", "", "c"}));
	l = wrapAll("a\n", 90);
	CHECK((l == std::vector<std::string>{"a", ""}));
	// A word that exactly fits, and one that is one pixel over.
	CHECK((wrapAll("abcdefghi", 90) == std::vector<std::string>{"abcdefghi"}));
	CHECK((wrapAll("abcdefghi", 89) == std::vector<std::string>{"abcdefgh", "i"}));
}

static void testHardBreak() {
	auto l = wrapAll("abcdefghijklmnopqrstuvwxyz", 100);
	CHECK((l == std::vector<std::string>{"abcdefghij", "klmnopqrst", "uvwxyz"}));
	// After a short word on the line.
	l = wrapAll("ab abcdefghijklmnopqrstuv", 100);
	CHECK((l == std::vector<std::string>{"ab", "abcdefghij", "klmnopqrst", "uv"}));
	// Multibyte glyphs break between characters, never inside one.
	l = wrapAll("ééééééééé", 100);   // 25 px each: four per line
	CHECK(l.size() == 3 && l[0] == "éééé" && l[1] == "éééé" && l[2] == "é");
	for (auto& s : l) CHECK(validUtf8(s));
}

// A glyph wider than the whole line used to make the hard-break loop spin; now each line takes one character.
static void testGlyphWiderThanLine() {
	auto l = wrapAll("ééé", 10);
	CHECK((l == std::vector<std::string>{"é", "é", "é"}));
	l = wrapAll("x 日本語 y", 12);
	CHECK(l.size() >= 5);
	for (auto& s : l) CHECK(validUtf8(s) && !s.empty());
	// Damaged text (a lone continuation byte) still terminates.
	l = wrapAll(std::string("\x80\x80\x80 a", 5), 5);
	CHECK(!l.empty());
	// maxW 0 and negative: still terminates, one character per line.
	CHECK(wrapAll("abc", 0).size() == 3);
	CHECK(wrapAll("abc", -5).size() == 3);
}

static void testMaxLines() {
	bool t = false;
	auto l = wrapAll("one two three four five six", 100, 2, &t);
	CHECK((l == std::vector<std::string>{"one two", "three four"}) && t);
	// Exactly two lines of text: nothing is cut, no flag.
	l = wrapAll("one two three four", 100, 2, &t);
	CHECK(l.size() == 2 && !t);
	// Only whitespace left over: not truncated.
	l = wrapAll("one two three four   \n \n", 100, 2, &t);
	CHECK(l.size() == 2 && !t);
	// Text left after a hard break, after a paragraph end, and after a blank line.
	l = wrapAll("abcdefghijklmnopqrstuvwxyz", 100, 1, &t);
	CHECK(l.size() == 1 && t);
	l = wrapAll("a\nb", 90, 1, &t);
	CHECK(l.size() == 1 && t);
	l = wrapAll("\nb", 90, 1, &t);
	CHECK(l.size() == 1 && l[0].empty() && t);
	l = wrapAll("a", 90, 1, &t);
	CHECK(l.size() == 1 && !t);
}

// Every word is measured once (plus the characters of a hard-broken word): linear, not quadratic.
static void testLinearMeasuring() {
	std::string text;
	const int words = 5000;
	for (int i = 0; i < words; i++) text += (i % 17 == 0 ? "wordy" : "ab") + std::string(i % 7 == 0 ? "\n" : " ");
	g_calls = 0;
	auto l = wrapAll(text, 400);
	CHECK(!l.empty());
	CHECK(g_calls <= words + 10);
}

// Stepping in slices gives exactly the lines of a single run.
static void testIncremental() {
	std::string text;
	for (int i = 0; i < 3000; i++) text += (i % 5 == 0 ? "lorem" : i % 11 == 0 ? "ipsumdolorsitamet" : "x") + std::string(i % 13 == 0 ? "\n" : " ");
	auto whole = wrapAll(text, 120);
	Wrapper w(fakeWidth, text, 120);
	int slices = 0;
	while (!w.step([] { return true; })) {   // yields at the first check, which is every 32 words
		if (++slices > 100000) { CHECK(false); break; }
	}
	CHECK(slices > 10);
	CHECK(w.lines() == whole);
	// A yield that never fires equals one run too.
	Wrapper w2(fakeWidth, text, 120);
	CHECK(w2.step([] { return false; }) && w2.lines() == whole);
	// Lines grow monotonically while stepping.
	Wrapper w3(fakeWidth, text, 120);
	size_t prev = 0;
	while (!w3.step([] { return true; })) { CHECK(w3.lines().size() >= prev); prev = w3.lines().size(); }
}

// M4 Increment 9: a real line can be wider than its words' sum. With Large text the line near the edge is measured whole, so it
// stays inside; at Normal, and with measureWhole off, the sum alone decides (Normal's line breaks do not move).
static void testMeasureWhole() {
	// Every space in a whole string costs 3 px more than the space measured on its own.
	const auto width = [](std::string_view s) { return (int)s.size() * 10 + (s.size() > 1 ? 3 * (int)std::count(s.begin(), s.end(), ' ') : 0); };
	const std::string text = "aa bb cc dd";   // the sum is 110, the whole line 119
	const auto lines = [&](size_t n, bool whole) {
		Wrapper w(width, text, 112, n, whole);
		w.step();
		return w.lines().size();
	};
	CHECK(lines(0, false) == 1);
	CHECK(lines(0, true) == 2);
	Wrapper normal(width, text, 112);
	normal.step();
	CHECK(normal.lines().size() == 1);
	textsize::setScale(textsize::kLargeScale);
	Wrapper large(width, text, 112);
	large.step();
	textsize::setScale(1.0f);
	CHECK(large.lines().size() == 2);
	for (const std::string& l : large.lines()) CHECK(width(l) <= 112);
}

// M4 Increment 14: decoding, what needs no glyph, and the runs by coverage (fake fonts: the primary has ASCII, the fallback has kana).
static void testRuns() {
	const auto decode = [](std::string_view s) {
		std::vector<uint32_t> out;
		for (size_t i = 0; i < s.size();) out.push_back(textruns::next(s, i));
		return out;
	};
	CHECK((decode("a\xC3\xA9\xE3\x81\x82\xF0\x9F\x8E\xAE") == std::vector<uint32_t>{'a', 0xE9, 0x3042, 0x1F3AE}));
	CHECK((decode("\x80\xC3") == std::vector<uint32_t>{0xFFFD, 0xFFFD}));                  // a stray byte, a cut sequence
	CHECK((decode("\xC0\xAF") == std::vector<uint32_t>{0xFFFD, 0xFFFD}));                  // overlong
	CHECK((decode("\xE3\x81z") == std::vector<uint32_t>{0xFFFD, 0xFFFD, 'z'}));
	CHECK((decode("\xED\xA0\x80").front() == 0xFFFD));                                    // a surrogate
	const auto ascii = [](uint32_t cp) { return cp >= 32 && cp < 127; };
	const auto kana = [](uint32_t cp) { return cp >= 0x3040 && cp < 0x3100; };
	using textruns::Kind;
	CHECK(textruns::allPrimary("plain text", ascii));
	CHECK(textruns::allPrimary("tab\there \xEF\xBB\xBF\xE2\x80\x8B", ascii)); // nothing to show: no chain needed
	CHECK(!textruns::allPrimary("a\xE3\x81\x82", ascii));
	auto r = textruns::split("ab\tかな한🎮\xEF\xB8\x8Fz\xE2\x80\x8D", ascii, kana);
	CHECK(r.size() == 4);
	CHECK(r[0].kind == Kind::Primary && r[0].text == "ab ");
	CHECK(r[1].kind == Kind::Fallback && r[1].text == "かな");
	CHECK(r[2].kind == Kind::Box && (r[2].boxes == std::vector<uint32_t>{0xD55C, 0x1F3AE})); // the variation selector after the emoji is no box
	CHECK(r[3].kind == Kind::Primary && r[3].text == "z");
	// A combining mark from the fallback takes its base character (and any marks between) into its run; without the base there, it stays apart.
	const auto marks = [](uint32_t cp) { return cp == 0x301 || cp == 0x302 || cp == 'e'; };
	r = textruns::split("Cafe\xCC\x81\xCC\x82!", ascii, marks);
	CHECK(r.size() == 3 && r[0].text == "Caf" && r[1].kind == Kind::Fallback && r[1].text == "e\xCC\x81\xCC\x82" && r[2].text == "!");
	r = textruns::split("e\xCC\x81", ascii, marks);
	CHECK(r.size() == 1 && r[0].kind == Kind::Fallback);
	r = textruns::split("x\xCC\x81", ascii, marks);
	CHECK(r.size() == 2 && r[0].text == "x" && r[1].text == "\xCC\x81");
	r = textruns::split("\xCC\x81" "a", ascii, marks);
	CHECK(r.size() == 2 && r[0].kind == Kind::Fallback);
	// Without a fallback, kana are boxes too; a stray byte is handed on as a whole U+FFFD.
	r = textruns::split("かな", ascii, [](uint32_t) { return false; });
	CHECK(r.size() == 1 && r[0].kind == Kind::Box && r[0].boxes.size() == 2);
	r = textruns::split("\x80", ascii, [](uint32_t cp) { return cp == 0xFFFD; });
	CHECK(r.size() == 1 && r[0].text == "\xEF\xBF\xBD");
	for (int pt = 8; pt <= 60; pt++)
		for (uint32_t cp : {0x61u, 0x3042u, 0xD55Cu, 0x1F3AEu, 0x3000u, 0x416u}) {
			const int a = textruns::boxAdvance(cp, pt);
			CHECK(a > 0 && a <= pt); // never more than an em: the Replace fit check counts on it
		}
	CHECK(textruns::space(0x3000) && !textruns::space(0x3042));
}

// M4 15: a line does not start with closing punctuation or a small mark and does not end with an opening bracket (fake font: 25 px).
static void testKinsoku() {
	using V = std::vector<std::string>;
	// Four characters fit: the plain cut would start the second line with the mark.
	CHECK((wrapAll("あいうえ。かき", 100) == V{"あいう", "え。かき"}));
	CHECK((wrapAll("あいうえ、かき", 100) == V{"あいう", "え、かき"}));
	CHECK((wrapAll("あいうえっかき", 100) == V{"あいう", "えっかき"}));
	CHECK((wrapAll("アイウエーカキ", 100) == V{"アイウ", "エーカキ"}));
	CHECK((wrapAll("あいうえ」かき", 100) == V{"あいう", "え」かき"}));
	// Two marks in a row take the character before them along.
	CHECK((wrapAll("あいう。」かき", 100) == V{"あい", "う。」か", "き"}));
	// An opening bracket is pushed to the next line.
	CHECK((wrapAll("あいう「えお", 100) == V{"あいう", "「えお"}));
	CHECK((wrapAll("あい「（えお", 100) == V{"あい", "「（えお"}));
	// Nothing to obey with: a run of marks longer than the line is cut where it must be, and the wrap ends.
	CHECK((wrapAll("。。。。。。", 100) == V{"。。。。", "。。"}));
	CHECK((wrapAll("。。", 10) == V{"。", "。"}));
	CHECK((wrapAll("「「「", 10) == V{"「", "「", "「"}));
	// No line ever gets wider, at any width, and nothing is lost.
	const std::string text = "「テスト」は、ちょっと長い（説明）です。ゲームを『遊ぼう』！いいですか？はい・いいえ。";
	for (const float scale : {1.0f, textsize::kLargeScale}) {
		textsize::setScale(scale);
		for (int w = 75; w <= 500; w++) {
			std::string joined;
			const V lines = wrapAll(text, w);
			for (size_t i = 0; i < lines.size(); i++) {
				CHECK(fakeWidth(lines[i]) <= w);
				if (i) CHECK(!noLineStart(codepoint(lines[i], 0)));
				joined += lines[i];
				size_t last = lines[i].size() - 1;
				while (last > 0 && ((unsigned char)lines[i][last] & 0xC0) == 0x80) last--;
				if (i + 1 < lines.size()) CHECK(!noLineEnd(codepoint(lines[i], last)));
			}
			CHECK(joined == text);
		}
		textsize::setScale(1.0f);
	}
	// Latin text has none of these characters: ASCII punctuation breaks as before.
	CHECK((wrapAll("abcd.efgh", 40) == V{"abcd", ".efg", "h"}));
	CHECK((wrapAll("abc(defg", 40) == V{"abc(", "defg"}));
}

// M5 H6b: a button's mark is one character to the wrapper (25 px in this fake font), so it is never split.
static void testButtonMarks() {
	const std::string a = glyphtext::mark(glyphs::Button::A);
	CHECK((wrapAll("Press " + a + " now", 100) == std::vector<std::string>{"Press " /* 60 */ + a, "now"}));
	CHECK((wrapAll(a + " starts and ends " + a, 75) == std::vector<std::string>{a, "starts", "and", "ends " + a})); // at a line start and end
	const auto l = wrapAll(a + a + a + a + a, 60); // a word too wide: broken between the glyphs, two per line
	CHECK((l == std::vector<std::string>{a + a, a + a, a}));
	CHECK((wrapAll("abc" + a, 40) == std::vector<std::string>{"abc", a}));
	CHECK((wrapAll(a, 10) == std::vector<std::string>{a})); // wider than the line: still whole
}

int main() {
	testButtonMarks();
	testKinsoku();
	testRuns();
	testMeasureWhole();
	testBasic();
	testHardBreak();
	testGlyphWiderThanLine();
	testMaxLines();
	testLinearMeasuring();
	testIncremental();
	if (failures) { std::printf("wrap_test: %d failure(s)\n", failures); return 1; }
	std::puts("wrap_test: all passed");
	return 0;
}
