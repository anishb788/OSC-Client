// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Exit-test mode (Increment 18, DEBUGTOOLS builds, devstart key `exittest=1`): every launch is its own numbered run with its own files, so a tester can
// relaunch as often as they like and copy all the logs afterwards in one go. These are the pure parts (counter, names, labels, the
// summary of the previous run); the file handling is in App.cpp.
#include <cstdio>
#include <cstdlib>
#include <string>

namespace exittest {

constexpr int kMaxRuns = 200; // no new files past this run: the log falls back to the plain debuglog.txt

// counter.txt: the number of the last run that started. Anything that is not a plain number (empty, junk, negative, absurdly large) reads as 0,
// so the next run is run 1 and nothing is ever skipped by a damaged file.
inline int parseCounter(const std::string& text) {
	size_t i = 0;
	while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) ++i;
	if (i >= text.size() || text[i] < '0' || text[i] > '9') return 0;
	long n = 0;
	for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
		n = n * 10 + (text[i] - '0');
		if (n > 1000000) return 0;
	}
	return (int)n;
}

inline bool runAllowed(int run) { return run >= 1 && run <= kMaxRuns; }

// The number this launch gets: the one after the counter, but never a number whose files already exist (a damaged, emptied or reset counter.txt must
// not make a new run overwrite an old log). `exists(run)` says whether run-NNN-debuglog.txt is there. Stops at the first free number or past kMaxRuns.
template <class Exists>
inline int firstFreeRun(int counter, Exists exists) {
	int run = counter + 1;
	if (run < 1) run = 1;
	while (runAllowed(run) && exists(run)) ++run;
	return run;
}

// "run-007-debuglog.txt" (kind = "debuglog").
inline std::string runFile(int run, const std::string& kind) {
	char buf[16];
	std::snprintf(buf, sizeof buf, "%03d", run);
	return std::string("run-") + buf + "-" + kind + ".txt";
}

// The small label drawn on every screen and the first log line.
inline std::string label(int run) { return "Exit test - run " + std::to_string(run); }

// The Wiimote step's result, as logged. `connected` is the bit mask of the WPAD channels that were connected when the step started (bit n = channel n, 0-3 the
// Wiimotes, 4 the Balance Board), `done` the mask of channels that reported their disconnect before the step ended. "none connected" is a normal result.
inline std::string channelNumbers(unsigned mask) { // "0, 2, 4"
	std::string s;
	for (int ch = 0; ch < 8; ++ch) {
		if (!(mask & (1u << ch))) continue;
		if (!s.empty()) s += ", ";
		s += std::to_string(ch);
	}
	return s;
}
inline std::string listChannels(unsigned connected) { return connected == 0 ? "none connected" : "connected: " + channelNumbers(connected); }
inline std::string describeChannels(unsigned connected, unsigned done) {
	if (connected == 0) return "none connected";
	std::string s;
	for (int ch = 0; ch < 8; ++ch) {
		if (!(connected & (1u << ch))) continue;
		if (!s.empty()) s += ", ";
		s += "channel " + std::to_string(ch) + ((done & (1u << ch)) ? ": disconnected" : ": no disconnect report (still connected, or it went away by itself before the step started watching)");
	}
	return s;
}

// The marker line App.cpp logs (and the next run looks for in this run's log). EXIT_STEP prefixes "[exit] ". App::handOver builds its EXIT_STEP format from
// the same macro, so rewording the handover line cannot silently break describePrevious (quit_test checks the pieces).
#define EXITTEST_HANDOVER_TEXT "handover:"
constexpr const char* kHandoverMarker = "[exit] " EXITTEST_HANDOVER_TEXT;

// One log line about the previous run: whether its log reached the handover line. `logText` is (the tail of) the previous
// run's debug log, `logExists` says whether the file was there.
inline std::string describePrevious(int prevRun, bool logExists, const std::string& logText) {
	if (prevRun < 1) return "exittest: no previous run";
	std::string s = "exittest: previous run " + std::to_string(prevRun) + ": ";
	if (!logExists) return s + "log missing";
	return s + (logText.find(kHandoverMarker) != std::string::npos ? "its log reached the handover line" : "its log did NOT reach the handover line (hang, crash, power cut or killed)");
}

} // namespace exittest
