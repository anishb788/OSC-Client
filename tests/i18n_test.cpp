// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for M4 Increment 16: core/I18n (lookup, English fallback, substitution, lang files, language codes), the formatters, and Search's case
// folding for Latin-1 and Latin Extended-A.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <new>
// GCC 14 with -O1 and the sanitizers (SAN=1) warns "may be used uninitialized" inside std::regex's own std::function
// (a known false positive in libstdc++'s regex compiler); WERROR=1 would turn it into an error. Test code only.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include <regex>
#include <set>
#include <string>
#include <sys/stat.h>

#include "Check.h"
#include "catalog/Catalog.h"
#include "core/I18n.h"
#include "gfx/GlyphText.h"

// Counts the heap allocations, so "tr() allocates nothing" is measured, not assumed. Not under AddressSanitizer, which owns new and delete.
static size_t g_allocations = 0;
#ifndef __SANITIZE_ADDRESS__
__attribute__((noinline)) void* operator new(size_t n) {
	g_allocations++;
	if (void* p = std::malloc(n ? n : 1)) return p;
	std::abort();
}
__attribute__((noinline)) void operator delete(void* p) noexcept { std::free(p); }
__attribute__((noinline)) void operator delete(void* p, size_t) noexcept { std::free(p); }
#endif

using File = i18n::LoadResult::File;

static void testTable() {
	std::set<std::string> seen;
	for (int i = 0; i < i18n::kEnglishCount; i++) {
		const std::string k = i18n::kEnglish[i].key, t = i18n::kEnglish[i].text;
		CHECK(seen.insert(k).second);
		CHECK(!t.empty() && t.front() != ' ' && t.back() != ' ');
		CHECK(std::string(tr(k)) == glyphtext::encode(t)); // every key is found through the sorted index, its buttons as marks
	}
}

// M5 H6c: no English text names a controller button as a word: buttons are {btn:NAME} glyphs. The exceptions are listed, each with its reason.
static void testNoButtonWords() {
	const std::map<std::string, const char*> allowed = {
	    {"help.music.sliders", "\"- or +\" are the on-screen buttons of the Music screen's sliders"},
	    {"help.ctrl.exit", "\"HOME Menu\" is the name of the screen it opens; the row's button cell is the glyph"},
	    {"homemenu.title", "\"HOME Menu\" is the name of the screen"},
	};
	const std::regex placeholder("\\{btn:[A-Z0-9]+\\}");
	const std::regex named(
	    "\\b([Pp]ress|[Pp]resses|[Pp]ressing|[Hh]old|[Hh]olding|[Pp]ush)( the)? (A|B|Z|1|2|HOME|Home button|Plus|Minus|D-pad|\\+|-)($|[ .,;:)/])"
	    "|\\((A|B|1|2|Z|\\+|-|HOME)\\)"
	    "|\\bHOME\\b|\\b[Dd]-[Pp]ad\\b"
	    "|\\b(A|B|Z|1|2|Plus|Minus|Home) [Bb]utton\\b|\\b[Bb]utton (A|B|Z|1|2)\\b"
	    "|\\+ ?/ ?-|\\b(A|B) to ");
	for (const char* bad : {"Press A to switch.", "press A.", "Use (B) to go back", "Hold B and drag", "Press + / - to scroll", "the HOME menu", "the 1 button", "Press 1"})
		CHECK(std::regex_search(bad, named));
	for (const char* good : {"Press Page Down / Page Up to scroll", "Press F2 to toggle music", "press Download.", "the Refresh button"})
		CHECK(!std::regex_search(good, named));
	std::set<std::string> used;
	for (int i = 0; i < i18n::kEnglishCount; i++) {
		const std::string key = i18n::kEnglish[i].key, text = std::regex_replace(std::string(i18n::kEnglish[i].text), placeholder, "*");
		if (!std::regex_search(text, named)) continue;
		if (allowed.count(key)) used.insert(key);
		else std::printf("  %s names a button: %s\n", key.c_str(), text.c_str());
		CHECK(allowed.count(key) == 1);
	}
	CHECK(used.size() == allowed.size()); // no stale exception
}

static void testLookup() {
	i18n::reset();
	CHECK(tr("button.back") == "Back");
	CHECK(std::strcmp(trc("home.search"), "Search apps") == 0);
	CHECK(tr("no.such.key") == "no.such.key" && std::strcmp(trc("no.such.key"), "no.such.key") == 0);
	CHECK(tr("") == "" && tr("button.bac") == "button.bac" && tr("button.backk") == "button.backk");
	// no allocation per lookup
	tr("button.back");
	const size_t before = g_allocations;
	size_t total = 0;
	for (int i = 0; i < 1000; i++) total += tr("settings.check.ask_body").size() + std::strlen(trc("button.cancel")) + tr("no.such.key").size();
	CHECK(total > 0 && g_allocations == before);
}

static void testSubstitution() {
	using i18n::format;
	CHECK(format("{0} of {1} MB", {"1.0", "2.0"}) == "1.0 of 2.0 MB");
	CHECK(format("{1}/{0}", {"a", "b"}) == "b/a");
	CHECK(format("{0} and {0}", {"x"}) == "x and x");
	CHECK(format("{0} {1}", {"only"}) == "only {1}");       // a missing argument shows
	CHECK(format("{0}", {"a", "unused"}) == "a");           // an extra one is ignored
	CHECK(format("{{0}} {{ }} {0}", {"v"}) == "{0} { } v"); // escapes
	CHECK(format("{", {"v"}) == "{" && format("}", {"v"}) == "}" && format("{x}", {"v"}) == "{x}" && format("{10}", {"v"}) == "{10}");
	CHECK(format("{0}", {"{1}"}) == "{1}" && format("{0}{1}", {"{1}", "b"}) == "{1}b"); // an argument is never expanded again
	CHECK(format("", {}) == "");
	CHECK(trf("app.by_author", {"Tantric"}) == "by Tantric");
	CHECK(trf("count.app.other", {"12"}) == "12 apps");
}

static void testLangFile() {
	const std::string ini = "\xEF\xBB\xBF# comment\r\n; another\r\n\r\n"
	                        "button.back = Zurueck \r\n"
	                        "BUTTON.Cancel=Abbrechen\r\n"                 // keys ignore case
	                        "home.search=first\r\nhome.search=second\r\n" // the last one wins
	                        "this line is wrong\r\n"
	                        "=no key\r\n"
	                        "not.a.key=x\r\n"
	                        "home.popular=\r\n"                            // empty: English
	                        "home.newest=a=b {0}\r\n"
	                        "settings.check.ask_body=one\\n\\ntwo\\s\\\\n\r\n"
	                        "app.by_author=\\s{0}\\s\r\n"
	                        "home.my_apps=a\tb\x01" "c";                    // control characters: a tab is a space, others go; no final newline
	const unsigned before = i18n::generation();
	const i18n::LoadResult r = i18n::applyOverride(ini);
	CHECK(i18n::generation() != before);
	CHECK(tr("button.back") == "Zurueck");
	CHECK(tr("button.cancel") == "Abbrechen");
	CHECK(tr("home.search") == "second");
	CHECK(tr("home.popular") == "Popular");
	CHECK(tr("home.newest") == "a=b {0}");
	CHECK(tr("settings.check.ask_body") == "one\n\ntwo \\n");
	CHECK(trf("app.by_author", {"x"}) == " x ");
	CHECK(tr("home.my_apps") == "a bc");
	CHECK(tr("home.subtitle") == "Open Shop Channel client"); // not in the file
	CHECK(r.file == File::Read && r.unknown == 1 && r.badLines == 2 && r.empty == 1 && r.applied == 7);
	const i18n::LoadResult big = i18n::applyOverride("button.back=" + std::string(i18n::kMaxValueBytes + 1, 'x') + "\n");
	CHECK(big.applied == 0 && big.badLines == 1 && tr("button.back") == "Back");
	CHECK(tr("button.cancel") == "Cancel"); // a new file starts from English
	i18n::reset();
}

static void testLoad() {
	const char* tmp = std::getenv("TMPDIR");
	const std::string dir = tmp && *tmp ? tmp : "/tmp";
	const std::string path = dir + "/openshop-i18n-test-xx.ini";
	const std::string code = "openshop-i18n-t"; // 15 characters
	const std::string file = dir + "/" + code + ".ini";
	if (std::FILE* f = std::fopen(file.c_str(), "wb")) {
		std::fputs("button.back=Loaded\n", f);
		std::fclose(f);
	}
	CHECK(i18n::load(code, dir).file == File::Read && tr("button.back") == "Loaded");
	CHECK(i18n::load("nothing-here", dir).file == File::Missing && tr("button.back") == "Back"); // no file: English
	CHECK(i18n::load("../" + code, dir).file == File::Missing && i18n::load("", dir).file == File::Missing && i18n::load(std::string(17, 'a'), dir).file == File::Missing);
	if (std::FILE* f = std::fopen(file.c_str(), "wb")) {
		const std::string huge(i18n::kMaxFileBytes + 1, '#');
		std::fwrite(huge.data(), 1, huge.size(), f);
		std::fclose(f);
	}
	CHECK(i18n::load(code, dir).file == File::TooLarge && tr("button.back") == "Back");
	std::remove(file.c_str());
	// a directory in the file's place opens but cannot be read
	mkdir(file.c_str(), 0700);
	CHECK(i18n::load(code, dir).file == File::ReadError && tr("button.back") == "Back");
	std::remove(file.c_str());
	i18n::reset();
}

// The pseudo-language used to look at the screens: every line is taken (run from the repository root, as `make test` does).
static void testFixture() {
	const i18n::LoadResult r = i18n::load("xx", "tests/fixtures/lang");
	CHECK(r.file == File::Read && r.unknown == 0 && r.badLines == 0 && r.empty == 0 && r.applied > 200);
	CHECK(tr("button.back") == "[Bàck]" && formatSize(5976883) == "5,7 MB" && formatCount(263119) == "263.119");
	CHECK(trf("app.by_author", {"x"}) == "[by x]");
	i18n::reset();
}

static void testCodes() {
	using namespace i18n;
	const char* wii[] = {"ja", "en", "de", "fr", "es", "it", "nl", "zh-Hans", "zh-Hant", "ko"};
	for (int i = 0; i < 10; i++) CHECK(codeFromWii(i) == wii[i] && validCode(wii[i]));
	CHECK(codeFromWii(-1) == "en" && codeFromWii(10) == "en" && codeFromWii(-9) == "en");
	CHECK(codeFromLocale("de_DE.UTF-8") == "de" && codeFromLocale("EN_us") == "en" && codeFromLocale("fr") == "fr" && codeFromLocale("ja_JP@x") == "ja");
	CHECK(codeFromLocale("") == "en" && codeFromLocale("C") == "en" && codeFromLocale("POSIX") == "en" && codeFromLocale("C.UTF-8") == "en");
	CHECK(codeFromLocale("zh_CN.UTF-8") == "zh-Hans" && codeFromLocale("zh_TW") == "zh-Hant" && codeFromLocale("zh_HK.big5") == "zh-Hant" && codeFromLocale("zh") == "zh-Hans");
	CHECK(codeFromLocale("../x") == "en");
}

static void testFormatters() {
	i18n::reset();
	setenv("TZ", "UTC", 1);
	tzset();
	CHECK(formatSize(0) == "0 B" && formatSize(1023) == "1023 B" && formatSize(1024) == "1 KB" && formatSize(1536) == "2 KB");
	CHECK(formatSize(493568) == "482 KB" && formatSize(1048575) == "1024 KB" && formatSize(1048576) == "1.0 MB" && formatSize(5976883) == "5.7 MB");
	CHECK(formatSize(5368709120ull) == "5120.0 MB");
	CHECK(formatDate(1794960000) == "Nov 18, 2026" && formatDate(0) == "Unknown" && formatDate(-5) == "Unknown");
	CHECK(formatDate(1704067200) == "Jan 1, 2024" && formatDate(1735689599) == "Dec 31, 2024");
	CHECK(formatDateTime(1794960000 + 14 * 3600 + 5 * 60) == "Nov 18, 2026, 14:05" && formatDateTime(0) == "an unknown date");
	CHECK(formatCount(0) == "0" && formatCount(999) == "999" && formatCount(1000) == "1,000" && formatCount(263119) == "263,119" && formatCount(4294967295u) == "4,294,967,295");
	i18n::applyOverride("format.decimal=,\nformat.group=\\s\ndate.month.11=November\ndate.day={1}. {0} {2}\nsize.mb={0}\\sMo\n");
	CHECK(formatSize(5976883) == "5,7 Mo" && formatCount(263119) == "263 119" && formatDate(1794960000) == "18. November 2026");
	i18n::reset();
}

static std::vector<std::string> found(const Catalog& c, const char* q) {
	std::vector<std::string> out;
	for (const AppEntry* a : c.search(q)) out.push_back(a->slug);
	return out;
}

static void testSearchFolding() {
	Catalog c;
	auto add = [&](const char* slug, const char* name, const char* author) {
		AppEntry a;
		a.slug = slug;
		a.name = name;
		a.author = author;
		c.apps.push_back(a);
	};
	add("urban", "CAFÉ Ürban", "Jānis Rūcis");
	add("lodz", "Łódź Żaba", "ŠŽ");
	add("ij", "Ĳ Œuvre Ÿ", "İzmir");
	add("plain", "Cafe Plain", "x\xC3\x97y"); // × is not a letter
	c.finalize();
	const std::vector<std::string> cafe{"urban"}, lodz{"lodz"}, ij{"ij"};
	CHECK(found(c, "café") == cafe && found(c, "CAFÉ") == cafe && found(c, "Café") == cafe);
	CHECK(found(c, "ürban") == cafe && found(c, "ÜRBAN") == cafe && found(c, "rūcis") == cafe && found(c, "RŪCIS") == cafe && found(c, "jānis") == cafe);
	CHECK(found(c, "łódź") == lodz && found(c, "ŁÓDŹ") == lodz && found(c, "żaba") == lodz && found(c, "šž") == lodz);
	CHECK(found(c, "ĳ") == ij && found(c, "œuvre") == ij && found(c, "Œ") == ij && found(c, "ÿ") == ij && found(c, "izmir") == ij);
	CHECK(found(c, "cafe") == std::vector<std::string>{"plain"}); // accents are not stripped, only case is folded
	CHECK(found(c, "y") != cafe);                                  // × still ends a word
	CHECK(found(c, "“café”") == cafe);                             // other punctuation is still a separator
	// an accented letter inside a word is not a word start: "ban" sits mid-word in "Ürban"
	CHECK(c.search("ban").size() == 1);

	// Other scripts are words too, and Ș (U+0218, outside the folded ranges) does not split one.
	add("jp-test", "テストアプリ 日本語版", "テスト作者");
	add("cyr", "Игры Ελλάδα", "x");
	add("ro", "MașȘina", "x");
	c.finalize();
	const std::vector<std::string> jp{"jp-test"}, cyr{"cyr"}, ro{"ro"};
	CHECK(found(c, "日本語") == jp && found(c, "テストアプリ") == jp && found(c, "テスト作者") == jp);
	CHECK(found(c, "Игры") == cyr && found(c, "Ελλάδα") == cyr && found(c, "гры") == cyr);
	CHECK(found(c, "MașȘina") == ro && found(c, "șȘin") == ro);
	// curly quotes, dashes, guillemets, a no-break space, × and ÷ separate words
	CHECK(found(c, "\xE2\x80\x98urban\xE2\x80\x99") == cafe && found(c, "«urban»") == cafe);
	CHECK(found(c, "urban\xE2\x80\x94rūcis") == cafe && found(c, "urban\xC2\xA0rūcis") == cafe);
	CHECK(found(c, "urban×rūcis") == cafe && found(c, "urban÷rūcis") == cafe);
	CHECK(found(c, "“日本語”") == jp);
}

// Category names: the app's own five come from the table; any other wording from the shop is shown as sent.
static void testCategoryTitle() {
	i18n::reset();
	CHECK(categoryTitle({"games", "Games", "game", "games"}) == "Games");
	i18n::applyOverride("category.games=Spiele\n");
	CHECK(categoryTitle({"games", "Games", "game", "games"}) == "Spiele");
	CHECK(categoryTitle({"games", "Homebrew Games", "", ""}) == "Homebrew Games" && categoryTitle({"other", "Other", "", ""}) == "Other");
	i18n::reset();
}

static void testFold() {
	const struct { const char *in, *out; } cases[] = {
		{"ABCxyz09", "abcxyz09"}, {"ÀÉÎÕÜÝÞ", "àéîõüýþ"}, {"×÷ß", "×÷ß"}, {"ĀĂĄĆĈĊČĎĐ", "āăąćĉċčďđ"}, {"ĲĴĶ", "ĳĵķ"}, {"ĸĹĻĽĿŁŃŅŇ", "ĸĺļľŀłńņň"},
		{"ŉŊŌŎŐŒŔ", "ŉŋōŏőœŕ"}, {"ŚŜŞŠŢŤŦŨŪŬŮŰŲŴŶ", "śŝşšţťŧũūŭůűųŵŷ"}, {"ŸŹŻŽſ", "ÿźżžs"}, {"İı", "iı"}, {"Ω Б 日本", "Ω Б 日本"}, {"", ""},
	};
	for (const auto& k : cases) CHECK(foldCase(k.in) == k.out);
	CHECK(foldCase("\xC3") == "\xC3" && foldCase("a\xC5") == "a\xC5"); // a cut sequence passes through
}

int main() {
	testTable();
	testNoButtonWords();
	testLookup();
	testSubstitution();
	testLangFile();
	testLoad();
	testFixture();
	testCodes();
	testFormatters();
	testFold();
	testCategoryTitle();
	testSearchFolding();
	return checkReport("i18n_test");
}
