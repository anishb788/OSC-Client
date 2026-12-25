// SPDX-License-Identifier: GPL-3.0-or-later
// The debug overlay's numbers and text (M4 2 and 2b), and the frame cap used when there is no vsync. No SDL, no libogc: host-tested in
// tests/diag_test.cpp. App::drawDebugOverlay() gathers the Stats and draws the lines.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "net/NetTiming.h"

namespace diag {

inline constexpr double kWindowMs = 1000.0;         // the lines are rebuilt, and the frame numbers cover, this long
inline constexpr double kFrameCapMs = 1000.0 / 60;  // the shortest frame when the renderer has no vsync

// How long to wait before presenting when `elapsedMs` have passed since the last present (whole milliseconds, rounded up, so never more than 60 a second).
inline uint32_t paceDelayMs(double elapsedMs) {
	if (!(elapsedMs >= 0) || elapsedMs >= kFrameCapMs) return 0;
	return static_cast<uint32_t>(std::ceil(kFrameCapMs - elapsedMs));
}

struct Stats {
	size_t textCount = 0, textBytes = 0;
	size_t iconCount = 0, iconBytes = 0;
	bool memKnown = false;
	size_t mem1 = 0, mem2 = 0;   // bytes claimed from each arena (platform::memoryClaimed)
	bool vsync = true;
	net::NetStats net;
};

class Overlay {
public:
	// Takes one frame's time. True when the lines are due: on the first frame after reset(), then once every kWindowMs.
	bool addFrame(double ms);
	// Makes the lines from the last whole window's frame times and `s`.
	void rebuild(const Stats& s, std::string_view appName, std::string_view version, long long buildTime);
	const std::vector<std::string>& lines() const { return lines_; }
	// Forgets everything, so turning the overlay on again starts afresh.
	void reset();

private:
	bool started_ = false;
	double sum_ = 0, worst_ = 0;
	int frames_ = 0;
	double avgShown_ = -1, worstShown_ = -1; // -1: no whole window yet
	std::vector<std::string> lines_;
};

std::string netLine(const net::NetStats& n);

} // namespace diag
