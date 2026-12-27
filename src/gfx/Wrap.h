#pragma once
// Word wrapping with no SDL and no fonts: the caller supplies the width measure, so the host tests can use a fake
// monospace font. Text::wrap runs it to completion; DetailScreen steps it a few milliseconds per frame, so a 27 KB
// description from the live catalog never stalls a frame on the Wii.
//
// Each word is measured once and widths are summed (line + one space + word), instead of re-measuring "line word"
// for every candidate, which made long descriptions quadratic. Kerning across the joint is ignored, so a sum can run
// short of the real line by about a pixel a word. With Large text that is enough to leave the box, so a line near the
// edge is then measured whole (M4 9; Normal keeps its line breaks).
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gfx/TextRuns.h"
#include "gfx/TextSize.h"

namespace textwrap {

using WidthFn = std::function<int(std::string_view)>;

// Byte index just past the UTF-8 character that starts at `pos` (a lone continuation byte counts as one character).
inline size_t charEnd(std::string_view s, size_t pos) {
	if (pos >= s.size()) return s.size();
	pos++;
	while (pos < s.size() && ((unsigned char)s[pos] & 0xC0) == 0x80) pos++;
	return pos;
}

// Japanese line breaking, the basic rule (M4 15): a line does not start with closing punctuation or a small mark, and does not end with an
// opening bracket. It applies where a word is broken between characters, which is where Japanese text breaks; none of these characters is
// Latin, so Latin text wraps as before. The break only ever moves back, so no line gets wider.
inline uint32_t codepoint(std::string_view s, size_t pos) { return textruns::next(s, pos); }

inline bool noLineStart(uint32_t cp) {
	static constexpr std::u32string_view set = U"。、，．・：；？！ヽヾゝゞ々ー」』）］｝〉》】〕ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ";
	return set.find((char32_t)cp) != std::u32string_view::npos;
}
inline bool noLineEnd(uint32_t cp) {
	static constexpr std::u32string_view set = U"「『（［｛〈《【〔";
	return set.find((char32_t)cp) != std::u32string_view::npos;
}

// Where to break w, whose piece from `off` fits up to `end` (< w.size()): the last character boundary at or before `end` that obeys the rule
// and leaves at least one character on the line. `end` itself when there is none (a run of marks longer than the line).
inline size_t breakAt(std::string_view w, size_t off, size_t end) {
	for (size_t at = end; at > off;) {
		size_t prev = at - 1;
		while (prev > off && ((unsigned char)w[prev] & 0xC0) == 0x80) prev--;
		if (!noLineStart(codepoint(w, at)) && !noLineEnd(codepoint(w, prev))) return at;
		if (prev == off) break;
		at = prev;
	}
	return end;
}

class Wrapper {
public:
	// maxLines 0 = unlimited. '\r' is dropped (it has no glyph). measureWhole off: sums only, for a width that is already an
	// upper bound (the Replace fit check, which must answer the same at both text sizes).
	Wrapper(WidthFn width, std::string_view text, int maxW, size_t maxLines = 0, bool measureWhole = textsize::large())
	    : width_(std::move(width)), maxW_(maxW), maxLines_(maxLines), measureWhole_(measureWhole) {
		text_.reserve(text.size());
		for (char c : text) if (c != '\r') text_ += c;
		spaceW_ = width_(" ");
	}

	// Wraps until the text is finished, maxLines is reached, or `yield` (checked every 32 words) returns true.
	// Returns done().
	bool step(const std::function<bool()>& yield = nullptr) {
		unsigned words = 0;
		while (!done_) {
			if (!inPara_ && !startParagraph()) continue;
			while (i_ < pe_) {
				if (yield && (++words & 31) == 0 && yield()) return false;
				if (!word()) return true;
			}
			// End of the paragraph: its last line.
			inPara_ = false;
			if (!line_.empty() && push(std::move(line_), pos_)) return true;
			line_.clear();
			lineW_ = 0;
		}
		return true;
	}

	bool done() const { return done_; }
	// True when maxLines was reached with text left over (the caller marks the last line with an ellipsis).
	bool truncated() const { return truncated_; }
	const std::vector<std::string>& lines() const { return lines_; }

private:
	// Begins the next paragraph; returns false when it was an empty one (already pushed as a blank line) or the
	// text is over.
	bool startParagraph() {
		if (pos_ > text_.size()) { done_ = true; return false; }
		size_t nl = text_.find('\n', pos_);
		pb_ = i_ = pos_;
		pe_ = nl == std::string::npos ? text_.size() : nl;
		pos_ = nl == std::string::npos ? text_.size() + 1 : nl + 1;
		line_.clear();
		lineW_ = 0;
		if (pb_ == pe_) { push(std::string(), pos_); return false; }
		inPara_ = true;
		return true;
	}

	// One word. Returns false when the line limit ended the wrap.
	bool word() {
		const size_t start = i_;
		size_t sp = text_.find(' ', i_);
		if (sp == std::string::npos || sp > pe_) sp = pe_;
		std::string_view w = std::string_view(text_).substr(i_, sp - i_);
		i_ = sp < pe_ ? sp + 1 : pe_;

		if (w.empty()) { // a run of spaces: keep one separator, as the old code did
			if (!line_.empty()) { line_ += ' '; lineW_ += spaceW_; }
			return true;
		}
		const int ww = width_(w);
		int need = line_.empty() ? ww : lineW_ + spaceW_ + ww;
		if (measureWhole_ && !line_.empty() && need <= maxW_ && need > maxW_ * 3 / 4) need = width_(line_ + ' ' + std::string(w));
		if (need <= maxW_) {
			if (!line_.empty()) line_ += ' ';
			line_ += w;
			lineW_ = need;
			return true;
		}
		if (!line_.empty()) {
			if (push(std::move(line_), start)) return false;
			line_.clear();
			lineW_ = 0;
		}
		if (ww <= maxW_) { line_ = std::string(w); lineW_ = ww; return true; }

		// A single word wider than the line: hard-break it, at least one whole character per line (a multibyte glyph
		// wider than maxW still goes on a line of its own instead of looping forever).
		size_t off = 0;
		while (off < w.size()) {
			size_t end = off;
			int sum = 0;
			while (end < w.size()) {
				size_t next = charEnd(w, end);
				int cw = width_(w.substr(end, next - end));
				// As for words: the whole piece is measured only near the edge.
				const bool near = measureWhole_ && end > off && sum + cw > maxW_ * 3 / 4;
				const int grown = near ? width_(w.substr(off, next - off)) : sum + cw;
				if (end > off && grown > maxW_) break;
				sum = grown;
				end = next;
			}
			if (end < w.size()) {
				end = breakAt(w, off, end);
				if (push(std::string(w.substr(off, end - off)), start + end)) return false;
			} else {
				line_ = std::string(w.substr(off));
				lineW_ = sum;
			}
			off = end;
		}
		return true;
	}

	// Adds a line. `rest` is the byte offset where the unconsumed text starts. Returns true when that was the last
	// line allowed (then done_ is set, and truncated_ if any visible text follows).
	bool push(std::string line, size_t rest) {
		lines_.push_back(std::move(line));
		if (maxLines_ == 0 || lines_.size() < maxLines_) return false;
		done_ = true;
		for (size_t k = rest; k < text_.size(); k++)
			if (text_[k] != ' ' && text_[k] != '\n') { truncated_ = true; break; }
		return true;
	}

	WidthFn width_;
	int maxW_;
	size_t maxLines_;
	bool measureWhole_;
	int spaceW_ = 0;
	std::string text_;
	std::vector<std::string> lines_;
	size_t pos_ = 0;      // start of the next paragraph
	size_t pb_ = 0, pe_ = 0, i_ = 0; // the current paragraph [pb_, pe_) and the next word in it
	std::string line_;
	int lineW_ = 0;
	bool inPara_ = false, done_ = false, truncated_ = false;
};

} // namespace textwrap
