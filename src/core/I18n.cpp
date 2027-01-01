// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/I18n.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <deque>
#include <vector>

#include "core/Ini.h"
#include "gfx/GlyphText.h"

namespace i18n {
namespace {

struct Item {
	std::string_view key;
	const char* english;
	const char* text; // english, or an override held in Table::owned
};

struct Table {
	std::vector<Item> items; // sorted by key
	std::deque<std::string> owned; // override texts; a deque never moves them
	std::deque<std::string> encoded; // the English texts that name a button, with the marks Text draws (gfx/GlyphText.h)
	unsigned generation = 1;
	Table() {
		items.reserve((size_t)kEnglishCount);
		for (int i = 0; i < kEnglishCount; i++) {
			const char* text = kEnglish[i].text;
			if (std::string_view(text).find("{btn:") != std::string_view::npos) text = encoded.emplace_back(glyphtext::encode(text)).c_str();
			items.push_back({kEnglish[i].key, text, text});
		}
		std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.key < b.key; });
	}
	Item* find(std::string_view key) {
		auto it = std::lower_bound(items.begin(), items.end(), key, [](const Item& a, std::string_view k) { return a.key < k; });
		return it != items.end() && it->key == key ? &*it : nullptr;
	}
};

Table& table() {
	static Table t;
	return t;
}

std::string unescape(const std::string& v) {
	std::string out;
	out.reserve(v.size());
	for (size_t i = 0; i < v.size(); i++) {
		const unsigned char c = (unsigned char)v[i];
		if (c == '\\' && i + 1 < v.size() && (v[i + 1] == 'n' || v[i + 1] == 's' || v[i + 1] == '\\')) {
			i++;
			out += v[i] == 'n' ? '\n' : v[i] == 's' ? ' ' : '\\';
		} else if (c >= 0x20 && c != 0x7F) {
			out += v[i];
		} else if (c == '\t') {
			out += ' ';
		}
	}
	return out;
}

// The buttons a text names, in no particular order (a translation may move them).
std::vector<int> buttonsIn(std::string_view s) {
	std::vector<int> out;
	for (size_t at = glyphtext::findMark(s); at != std::string_view::npos; at = glyphtext::findMark(s, at + glyphtext::kMarkBytes))
		out.push_back(glyphtext::markAt(s, at));
	std::sort(out.begin(), out.end());
	return out;
}

} // namespace

bool sameButtons(std::string_view value, std::string_view english) {
	// A name no button has is left in brackets by encode(), so it is looked for in the text as written. "{{btn:" is a literal brace.
	for (size_t at = value.find("{btn:"); at != std::string_view::npos; at = value.find("{btn:", at + 1)) {
		size_t end = 0;
		if (at && value[at - 1] == '{') continue;
		if (glyphtext::buttonNamed(glyphtext::placeholderAt(value, at, end)) < 0) return false;
	}
	return buttonsIn(glyphtext::encode(value)) == buttonsIn(glyphtext::encode(english));
}

std::string format(std::string_view fmt, std::initializer_list<std::string_view> args) {
	std::string out;
	size_t room = fmt.size();
	for (std::string_view a : args) room += a.size();
	out.reserve(room);
	for (size_t i = 0; i < fmt.size(); i++) {
		const char c = fmt[i];
		if ((c == '{' || c == '}') && i + 1 < fmt.size() && fmt[i + 1] == c) { // "{{" and "}}"
			out += c;
			i++;
			continue;
		}
		if (c == '{' && i + 2 < fmt.size() && fmt[i + 1] >= '0' && fmt[i + 1] <= '9' && fmt[i + 2] == '}') {
			const size_t n = (size_t)(fmt[i + 1] - '0');
			if (n < args.size()) {
				out += args.begin()[n];
				i += 2;
				continue;
			}
		}
		out += c;
	}
	return out;
}

std::string localDecimal(std::string_view printed) {
	std::string s(printed);
	const size_t dot = s.find('.');
	if (dot != std::string::npos) s.replace(dot, 1, tr("format.decimal"));
	return s;
}

LoadResult applyOverride(const std::string& iniText) {
	reset();
	Table& t = table();
	LoadResult r;
	r.file = LoadResult::File::Read;
	const Ini doc = Ini::parse(iniText);
	r.badLines = (int)doc.ignoredLines();
	for (const auto& [key, value] : doc.entries()) { // in file order, so the last of a repeated key wins
		Item* it = t.find(ini::lower(key));
		if (!it) {
			r.unknown++;
			continue;
		}
		if (value.size() > kMaxValueBytes) {
			r.badLines++;
			continue;
		}
		const std::string raw = glyphtext::stripReserved(unescape(value)); // a button is named by its placeholder only
		std::string text = glyphtext::encode(raw);
		if (text.empty()) {
			r.empty++;
			it->text = it->english;
			continue;
		}
		if (!sameButtons(raw, it->english)) {
			r.badButtons.emplace_back(it->key);
			it->text = it->english;
			continue;
		}
		t.owned.push_back(std::move(text));
		it->text = t.owned.back().c_str();
	}
	for (const Item& it : t.items) r.applied += it.text != it.english;
	return r;
}

LoadResult load(const std::string& code, const std::string& langDir) {
	reset();
	if (!validCode(code)) return {};
	std::FILE* f = std::fopen((langDir + "/" + code + ".ini").c_str(), "rb");
	LoadResult failed;
	if (!f) {
		if (errno != ENOENT) failed.file = LoadResult::File::ReadError;
		return failed;
	}
	std::string text;
	char buf[4096];
	for (size_t n; text.size() <= kMaxFileBytes && (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
	const bool readError = std::ferror(f) != 0;
	std::fclose(f);
	// Unreadable or absurdly large: all English rather than half a file.
	if (readError || text.size() > kMaxFileBytes) {
		failed.file = readError ? LoadResult::File::ReadError : LoadResult::File::TooLarge;
		return failed;
	}
	return applyOverride(text);
}

void reset() {
	Table& t = table();
	for (Item& it : t.items) it.text = it.english;
	t.owned.clear();
	t.generation++;
}

unsigned generation() { return table().generation; }

std::string codeFromWii(int confLanguage) {
	static constexpr const char* kCodes[] = {"ja", "en", "de", "fr", "es", "it", "nl", "zh-Hans", "zh-Hant", "ko"};
	return confLanguage >= 0 && confLanguage < (int)(sizeof kCodes / sizeof kCodes[0]) ? kCodes[confLanguage] : "en";
}

std::string codeFromLocale(std::string_view locale) {
	const std::string_view name = locale.substr(0, locale.find_first_of(".@"));
	const size_t sep = name.find_first_of("_-");
	std::string lang(name.substr(0, sep));
	for (char& c : lang)
		if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
	if (lang.empty() || lang == "c" || lang == "posix" || !validCode(lang)) return "en";
	if (lang == "zh") {
		const std::string_view region = sep == std::string_view::npos ? std::string_view() : name.substr(sep + 1);
		return region == "TW" || region == "HK" || region == "MO" || region == "Hant" ? "zh-Hant" : "zh-Hans";
	}
	return lang;
}

bool validCode(std::string_view code) {
	if (code.empty() || code.size() > 16) return false;
	for (char c : code)
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
	return true;
}

} // namespace i18n

const char* trc(std::string_view key) {
	const auto* it = i18n::table().find(key);
	return it ? it->text : key.data();
}

std::string_view tr(std::string_view key) {
	const auto* it = i18n::table().find(key);
	return it ? std::string_view(it->text) : key;
}

std::string trf(std::string_view key, std::initializer_list<std::string_view> args) { return i18n::format(tr(key), args); }

// ---- formatters -----------------------------------------------------------------------------------------------------------------------------

namespace {
constexpr const char* kMonthKeys[12] = {"date.month.1", "date.month.2", "date.month.3", "date.month.4",  "date.month.5",  "date.month.6",
                                        "date.month.7", "date.month.8", "date.month.9", "date.month.10", "date.month.11", "date.month.12"};

std::string number(const char* fmt, double v) {
	char buf[32];
	std::snprintf(buf, sizeof buf, fmt, v);
	return i18n::localDecimal(buf);
}
} // namespace

std::string formatSize(uint64_t bytes) {
	if (bytes >= 1024ull * 1024) return trf("size.mb", {number("%.1f", bytes / (1024.0 * 1024.0))});
	if (bytes >= 1024) return trf("size.kb", {number("%.0f", bytes / 1024.0)});
	return trf("size.b", {std::to_string(bytes)});
}

// Catalog release dates are calendar days stored as UTC midnight, so they are shown in UTC (local time could
// move them to the previous day).
std::string formatDate(int64_t t) {
	if (t <= 0) return std::string(tr("date.unknown"));
	std::time_t tt = (std::time_t)t;
	std::tm* tm = std::gmtime(&tt);
	if (!tm) return std::string(tr("date.unknown"));
	return trf("date.day", {tr(kMonthKeys[tm->tm_mon % 12]), std::to_string(tm->tm_mday), std::to_string(tm->tm_year + 1900)});
}

// fetchedAt is "now" when the catalog arrived, so it is shown in local time (the Wii has no time zone, so this
// equals UTC there; on PC it matches the user's clock).
std::string formatDateTime(int64_t t) {
	if (t <= 0) return std::string(tr("date.unknown_long"));
	std::time_t tt = (std::time_t)t;
	std::tm tmv{};
	if (!localtime_r(&tt, &tmv)) return std::string(tr("date.unknown_long"));
	char clock[16];
	std::snprintf(clock, sizeof clock, "%02d:%02d", tmv.tm_hour % 100, tmv.tm_min % 100);
	return trf("date.day_time", {tr(kMonthKeys[tmv.tm_mon % 12]), std::to_string(tmv.tm_mday), std::to_string(tmv.tm_year + 1900), clock});
}

std::string formatCount(uint32_t n) {
	std::string s = std::to_string(n);
	const std::string_view mark = tr("format.group");
	for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, mark);
	return s;
}
