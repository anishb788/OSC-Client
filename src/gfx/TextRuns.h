// SPDX-License-Identifier: GPL-3.0-or-later
// Splitting a string by font coverage (M4 14), with no SDL and no fonts: the caller says which font has a character, so the host tests use fakes.
// The chain is primary -> fallback (M4 15) -> a box that Text draws itself.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace textruns {

// The character at s[pos] (pos < s.size()); pos moves past it. A byte that does not start a whole, well-formed sequence is one U+FFFD.
inline uint32_t next(std::string_view s, size_t& pos) {
	const unsigned char c = (unsigned char)s[pos++];
	if (c < 0x80) return c;
	const int more = c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 0;
	if (!more) return 0xFFFD;
	uint32_t cp = c & (0x3F >> more);
	size_t p = pos;
	for (int i = 0; i < more; i++, p++) {
		if (p >= s.size() || ((unsigned char)s[p] & 0xC0) != 0x80) return 0xFFFD;
		cp = (cp << 6) | ((unsigned char)s[p] & 0x3F);
	}
	if (cp < (more == 2 ? 0x800u : more == 3 ? 0x10000u : 0x80u) || (cp >= 0xD800 && cp < 0xE000) || cp > 0x10FFFF) return 0xFFFD;
	pos = p;
	return cp;
}

// Controls and characters with nothing to show (joiners, direction marks, variation selectors, the byte order mark): never a box.
inline bool invisible(uint32_t cp) {
	return cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || cp == 0xAD || cp == 0x34F || cp == 0x180E || (cp >= 0x200B && cp <= 0x200F) ||
	       (cp >= 0x2028 && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF || (cp >= 0xE0000 && cp <= 0xE0FFF);
}

// Spaces: a font that lacks one gets blank room, not a box.
inline bool space(uint32_t cp) { return cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F || cp == 0x3000; }

// Characters that take a whole em: CJK, Hangul, full-width forms, pictographs.
inline bool wide(uint32_t cp) {
	return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7A3) ||
	       (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) ||
	       (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

// The room a box takes at `pt`. Never more than 16/15 of an em: the Replace fit check counts 16 px at 15 pt for any non-ASCII character.
inline int boxAdvance(uint32_t cp, int pt) { return wide(cp) ? pt : (int)std::lround((float)pt * 0.6f); }

// Non-spacing and enclosing marks: they are drawn on the character before them. The blocks a font here could hold.
inline bool combining(uint32_t cp) {
	return (cp >= 0x300 && cp <= 0x36F) || (cp >= 0x483 && cp <= 0x489) || (cp >= 0x591 && cp <= 0x5BD) || (cp >= 0x64B && cp <= 0x65F) || cp == 0x670 ||
	       cp == 0xE31 || (cp >= 0xE34 && cp <= 0xE3A) || (cp >= 0xE47 && cp <= 0xE4E) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
	       (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0x2DE0 && cp <= 0x2DFF) || (cp >= 0x302A && cp <= 0x302F) || (cp >= 0x3099 && cp <= 0x309A) ||
	       (cp >= 0xA66F && cp <= 0xA672) || (cp >= 0xA674 && cp <= 0xA67D) || (cp >= 0xFE20 && cp <= 0xFE2F);
}

// True when the primary font shows the whole string: it is then drawn and measured in one piece, as if there were no chain.
template <class Has>
bool allPrimary(std::string_view s, Has&& primaryHas) {
	for (size_t i = 0; i < s.size();) {
		const uint32_t cp = next(s, i);
		if (!invisible(cp) && !primaryHas(cp)) return false;
	}
	return true;
}

enum class Kind { Primary, Fallback, Box };

struct Run {
	Kind kind;
	std::string text;            // Primary / Fallback: the run's UTF-8
	std::vector<uint32_t> boxes; // Box: one entry per character
};

// The runs of a string the primary font does not cover entirely. Invisible characters are left out (a tab counts as a space).
// fallbackHas is asked only for characters the primary lacks, and for the character (and marks) that a combining mark from the fallback sits on: when the
// fallback has them too they move into its run, so that the mark is drawn attached. A space stays in the run before it when that font has one.
template <class HasP, class HasF>
std::vector<Run> split(std::string_view s, HasP&& primaryHas, HasF&& fallbackHas) {
	std::vector<Run> out;
	size_t base = std::string::npos; // where, in the last run's text, the last character that is not a combining mark starts
	for (size_t i = 0; i < s.size();) {
		const size_t at = i;
		uint32_t cp = next(s, i);
		std::string_view bytes = s.substr(at, i - at);
		if (cp == '\t') { cp = ' '; bytes = " "; }
		if (invisible(cp)) continue;
		const Kind kind = primaryHas(cp) ? Kind::Primary : fallbackHas(cp) ? Kind::Fallback : Kind::Box;
		const bool mark = combining(cp);
		if (mark && kind == Kind::Fallback && base != std::string::npos && !out.empty() && out.back().kind == Kind::Primary) {
			const std::string cluster = out.back().text.substr(base);
			bool all = true;
			for (size_t k = 0; k < cluster.size();) all = fallbackHas(next(cluster, k)) && all;
			if (all) {
				out.back().text.erase(base);
				if (out.back().text.empty()) out.pop_back();
				if (out.empty() || out.back().kind != Kind::Fallback) out.push_back({Kind::Fallback, {}, {}});
				base = out.back().text.size();
				out.back().text += cluster;
			}
		}
		if (out.empty() || out.back().kind != kind) {
			out.push_back({kind, {}, {}});
			if (mark) base = std::string::npos; // nothing in this run for the mark to sit on
		}
		if (!mark) base = kind == Kind::Box ? std::string::npos : out.back().text.size();
		if (kind == Kind::Box) out.back().boxes.push_back(cp);
		else if (cp == 0xFFFD && bytes.size() == 1) out.back().text += "\xEF\xBF\xBD"; // a stray byte: hand the font a whole character
		else out.back().text += bytes;
	}
	return out;
}

} // namespace textruns
