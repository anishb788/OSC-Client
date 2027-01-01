// SPDX-License-Identifier: GPL-3.0-or-later
// Localization (M4 Increment 16). Every converted user-visible string is a key into the English table in core/I18nStrings.cpp. A tester can override
// keys with <dataDir>/lang/<code>.ini (UTF-8, "key = text" lines, read through core/Ini); a key the file lacks, or leaves empty, stays English.
//
// Lookup (tr / trc) is a binary search over a sorted index built once: it never allocates, so it is fine per frame. The override file is read once, at
// start-up (i18n::load), before any worker thread exists and before anything caches a text; after that the table only changes in tests.
//
// Substitution (trf / i18n::format): {0} .. {9} are replaced by the arguments in one pass (an argument is never expanded again). "{{" is "{" and "}}" is
// "}". A placeholder with no argument stays as written ("{3}"), so a mistake shows on screen instead of crashing; an argument no placeholder names is
// ignored. Braces mean something only in texts used through trf: tr() returns a text as it is. No text is ever a printf format.
//
// Buttons (M5 H6b): a text names a controller button as {btn:B} (gfx/GlyphText.h lists the names). tr() gives it with a mark that gfx/Text draws as
// the button's glyph; glyphtext::plain() gives its text form. A lang file's text must name the same buttons as the English one, or the English stays.
//
// In a lang file a value is one line: "\n" is a new line, "\s" a space (values are trimmed, so this is how one starts or ends with a space) and "\\"
// a backslash. Other control characters are dropped.
#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// The text of `key`: the override if the lang file has one, else English. An unknown key gives the key itself (tools/i18n_check.py refuses one in
// the sources), so pass a string that outlives the result: a literal.
std::string_view tr(std::string_view key);
// The same, NUL-terminated.
const char* trc(std::string_view key);
// tr(key) with {0}.. filled from `args`.
std::string trf(std::string_view key, std::initializer_list<std::string_view> args);

// The formatters every screen uses. The month names, the order of the parts, the units, the decimal mark and the digit-group mark are table entries.
std::string formatSize(uint64_t bytes);          // "5.7 MB", "482 KB", "12 B"
std::string formatDate(int64_t unixSeconds);     // "Nov 18, 2026" (the UTC day); "Unknown" for none
std::string formatDateTime(int64_t unixSeconds); // "Nov 18, 2026, 14:05" (local time); "an unknown date" for none
std::string formatCount(uint32_t n);             // "263,119"

namespace i18n {

struct Entry {
	const char* key;
	const char* text;
};
extern const Entry kEnglish[]; // core/I18nStrings.cpp
extern const int kEnglishCount;

std::string format(std::string_view fmt, std::initializer_list<std::string_view> args);
// Whether a lang file's `value` names the buttons `english` does ({btn:} placeholders or their marks, in any order), and none that doesn't exist.
bool sameButtons(std::string_view value, std::string_view english);
// A number with its decimal point written the language's way ("5.7" from printf).
std::string localDecimal(std::string_view printed);

struct LoadResult {
	enum class File { Missing, Read, TooLarge, ReadError }; // anything but Read leaves all English
	File file = File::Missing;
	int applied = 0;     // keys taken from it
	int unknown = 0;     // lines whose key the table lacks
	int badLines = 0;    // lines that are not "key = text"
	int empty = 0;       // keys with no text (English stays)
	std::vector<std::string> badButtons; // keys whose {btn:} placeholders differ from English's (English stays)
};
// Back to English, then the overrides of `iniText` (tests, and load()).
LoadResult applyOverride(const std::string& iniText);
// Start-up: reads <langDir>/<code>.ini when there is one. A code that is not a plain file name (letters, digits, '-', '_') reads nothing.
LoadResult load(const std::string& code, const std::string& langDir);
void reset(); // English only (tests)
// Changes whenever the texts do: a cache of translated text made once keys on it.
unsigned generation();

inline constexpr size_t kMaxFileBytes = 256 * 1024, kMaxValueBytes = 4096;

// The language code for the Wii's setting (CONF_GetLanguage: 0 ja, 1 en, 2 de, 3 fr, 4 es, 5 it, 6 nl, 7 zh-Hans, 8 zh-Hant, 9 ko); anything else
// (an error) is "en".
std::string codeFromWii(int confLanguage);
// The code for a POSIX locale name ("de_DE.UTF-8" -> "de", "zh_TW" -> "zh-Hant"); "", "C" and "POSIX" are "en".
std::string codeFromLocale(std::string_view locale);
bool validCode(std::string_view code);

} // namespace i18n
