#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// A small, pure key=value document (no SDL, no file I/O): the text layer under core/Settings.
//
// Reading: an optional UTF-8 BOM, LF or CRLF line ends, an unterminated last line, "#" and ";" comments, blank lines. Keys and
// values are trimmed. Keys are matched ignoring ASCII case and keep the spelling they had. A repeated key: the LAST one wins.
// A line without "=" is kept as it is (so a rewrite loses nothing) and counted in ignoredLines().
// Writing: serialize() gives LF line ends with a final newline. set() on an existing key rewrites that line in place, a new key
// is appended. Comments, unknown keys and their order survive a parse, set, serialize round trip.
#include <optional>
#include <string>
#include <utility>
#include <vector>

class Ini {
public:
	static Ini parse(const std::string& text);

	std::optional<std::string> get(const std::string& key) const;
	bool has(const std::string& key) const { return get(key).has_value(); }
	void set(const std::string& key, const std::string& value); // in place if the key exists (the last one), else appended
	void setFirst(const std::string& key, const std::string& value); // like set(), but a new key goes on the first line
	std::string serialize() const;

	// Every key = value line in file order (a repeated key appears as often as written).
	std::vector<std::pair<std::string, std::string>> entries() const;

	bool empty() const { return lines_.empty(); }
	size_t ignoredLines() const { return ignored_; } // lines that were neither a comment, blank nor key=value

private:
	struct Line {
		std::string raw; // comments, blanks and ignored lines, verbatim (without the line end)
		bool isKey = false;
		std::string key, value;
	};
	std::vector<Line> lines_;
	size_t ignored_ = 0;
	int find(const std::string& key) const; // index of the last matching line, or -1
};

namespace ini {
std::string trim(const std::string& s);
std::string lower(const std::string& s);
} // namespace ini
