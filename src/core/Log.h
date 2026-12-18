#pragma once

// __FILE_NAME__ (basename only) needs GCC 12+ or a recent Clang; fall back to the full __FILE__.
#ifdef __FILE_NAME__
#define OPENSHOP_LOG_FILE __FILE_NAME__
#else
#define OPENSHOP_LOG_FILE __FILE__
#endif

// Debug logging that bypasses the on-screen UI.
//   Wii:  SYS_Report -> OSReport UART -> Dolphin's OSREPORT log (streamed by ./dev run)
//   PC:   stderr
// perf=1 in a DEBUGTOOLS build times every LOG() the main thread makes (PerfPhase.h; one relaxed atomic load when off, which is every release build).
#include "core/PerfPhase.h"
#ifdef __wii__
#include <ogc/system.h>
#define OPENSHOP_LOG_RAW(fmt, ...)                                                                  \
	do {                                                                                            \
		::perfphase::LogScope perfLogScope_;                                                        \
		SYS_Report("[%s:%d] " fmt "\n", OPENSHOP_LOG_FILE, __LINE__, ##__VA_ARGS__);                \
	} while (0)
#else
#include <cstdio>
#define OPENSHOP_LOG_RAW(fmt, ...)                                                                  \
	do {                                                                                            \
		::perfphase::LogScope perfLogScope_;                                                        \
		std::fprintf(stderr, "[%s:%d] " fmt "\n", OPENSHOP_LOG_FILE, __LINE__, ##__VA_ARGS__);       \
	} while (0)
#endif

// Debug builds (DEBUGTOOLS=1) also keep every line for the on-screen log and debuglog.txt (core/DebugLog.h).
#ifdef OPENSHOP_DEBUGTOOLS
#include "core/DebugLog.h"
#define LOG(fmt, ...)                                                                        \
	do {                                                                                     \
		OPENSHOP_LOG_RAW(fmt, ##__VA_ARGS__);                                                \
		::perfphase::LogScope perfRingScope_(true); /* perf=1: the push (format + ring lock) timed apart from the console write */ \
		::debuglog::push("[%s:%d] " fmt, OPENSHOP_LOG_FILE, __LINE__, ##__VA_ARGS__);        \
	} while (0)
#else
#define LOG(fmt, ...) OPENSHOP_LOG_RAW(fmt, ##__VA_ARGS__)
#endif
