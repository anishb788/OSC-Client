// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Ini.h"

#include <cctype>

namespace ini {
std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
std::string lower(const std::string& s) {
	std::string t = s;
	for (char& c : t) c = (char)std::tolower((unsigned char)c);
	return t;
}
} // namespace ini

Ini Ini::parse(const std::string& text) {
	Ini d;
	size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0; // UTF-8 BOM
	while (pos < text.size()) {
		size_t end = text.find('\n', pos);
		if (end == std::string::npos) end = text.size();
		std::string line = text.substr(pos, end - pos);
		pos = end + 1;
		if (!line.empty() && line.back() == '\r') line.pop_back();
		Line l;
		const std::string t = ini::trim(line);
		const size_t eq = line.find('=');
		if (t.empty() || t[0] == '#' || t[0] == ';') {
			l.raw = line;
		} else if (eq == std::string::npos || ini::trim(line.substr(0, eq)).empty()) {
			l.raw = line;
			d.ignored_++;
		} else {
			l.isKey = true;
			l.key = ini::trim(line.substr(0, eq));
			l.value = ini::trim(line.substr(eq + 1));
		}
		d.lines_.push_back(std::move(l));
	}
	return d;
}

int Ini::find(const std::string& key) const {
	const std::string k = ini::lower(key);
	for (int i = (int)lines_.size() - 1; i >= 0; i--)
		if (lines_[i].isKey && ini::lower(lines_[i].key) == k) return i;
	return -1;
}

std::optional<std::string> Ini::get(const std::string& key) const {
	int i = find(key);
	if (i < 0) return std::nullopt;
	return lines_[i].value;
}

std::vector<std::pair<std::string, std::string>> Ini::entries() const {
	std::vector<std::pair<std::string, std::string>> out;
	for (const Line& l : lines_)
		if (l.isKey) out.emplace_back(l.key, l.value);
	return out;
}

void Ini::set(const std::string& key, const std::string& value) {
	int i = find(key);
	if (i >= 0) {
		lines_[i].value = value;
		return;
	}
	Line l;
	l.isKey = true;
	l.key = key;
	l.value = value;
	lines_.push_back(std::move(l));
}

void Ini::setFirst(const std::string& key, const std::string& value) {
	if (find(key) >= 0) {
		set(key, value);
		return;
	}
	Line l;
	l.isKey = true;
	l.key = key;
	l.value = value;
	lines_.insert(lines_.begin(), std::move(l));
}

std::string Ini::serialize() const {
	std::string out;
	for (const Line& l : lines_) {
		if (l.isKey) out += l.key + "=" + l.value;
		else out += l.raw;
		out += '\n';
	}
	return out;
}
