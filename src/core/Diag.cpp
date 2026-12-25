// SPDX-License-Identifier: GPL-3.0-or-later
// Every string here is on screen (the debug overlay), so tools/wording_check.py scans this file.
#include "core/Diag.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace diag {

namespace {
std::string megabytes(size_t bytes) {
	char b[32];
	std::snprintf(b, sizeof b, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
	return b;
}
std::string millis(int ms) { return ms < 0 ? std::string("-") : std::to_string(ms) + " ms"; }
} // namespace

std::string netLine(const net::NetStats& n) {
	if (!n.any && n.inFlight <= 0) return "net: idle";
	const std::string active = std::to_string(n.inFlight) + " active";
	if (!n.any) return "net: " + active;
	char kb[32];
	std::snprintf(kb, sizeof kb, "%.1f KB", (double)n.last.bytes / 1024.0);
	return std::string(n.last.failed ? "net (failed): " : "net: ") + "connect " + millis(n.last.connectMs) + ", first byte " + millis(n.last.firstByteMs) +
	       ", total " + millis(n.last.totalMs) + ", " + kb + ", " + active;
}

bool Overlay::addFrame(double ms) {
	sum_ += ms;
	worst_ = std::max(worst_, ms);
	frames_++;
	const bool window = sum_ >= kWindowMs;
	if (window) {
		avgShown_ = sum_ / frames_;
		worstShown_ = worst_;
		sum_ = worst_ = 0;
		frames_ = 0;
	}
	const bool first = !started_;
	started_ = true;
	return first || window;
}

void Overlay::reset() {
	if (!started_) return;
	*this = Overlay{};
}

void Overlay::rebuild(const Stats& s, std::string_view appName, std::string_view version, long long buildTime) {
	char b[160];
	const char* vsync = s.vsync ? "vsync on" : "vsync off, capped at 60";
	lines_.clear();
	if (avgShown_ < 0) std::snprintf(b, sizeof b, "frame: - avg, - worst, %s", vsync);
	else std::snprintf(b, sizeof b, "frame: %.1f ms avg, %.1f ms worst, %s", avgShown_, worstShown_, vsync);
	lines_.emplace_back(b);
	std::snprintf(b, sizeof b, "textures: text %zu (%zu KB), icons %zu (%zu KB)", s.textCount, s.textBytes / 1024, s.iconCount, s.iconBytes / 1024);
	lines_.emplace_back(b);
	lines_.push_back(s.memKnown ? "claimed: MEM1 " + megabytes(s.mem1) + ", MEM2 " + megabytes(s.mem2) : std::string("claimed: MEM1 n/a, MEM2 n/a"));
	lines_.push_back(netLine(s.net));

	const std::time_t t = (std::time_t)buildTime;
	char when[32] = "unknown";
	if (const std::tm* utc = std::gmtime(&t)) std::strftime(when, sizeof when, "%Y-%m-%d %H:%M UTC", utc);
	lines_.push_back(std::string(appName) + " " + std::string(version) + ", built " + when);
}

} // namespace diag
