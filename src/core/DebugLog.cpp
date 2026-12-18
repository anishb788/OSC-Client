#include "core/DebugLog.h"

#ifdef OPENSHOP_DEBUGTOOLS
#include <SDL.h>

#include <cstdarg>
#include <cstdio>
#include <deque>

#include <unistd.h>

namespace debuglog {
namespace {
constexpr size_t kCap = 600;
SDL_mutex* g_mutex = nullptr;
std::deque<std::string> g_lines;
uint64_t g_pushed = 0;  // total lines ever pushed (the file catches up to this)
uint64_t g_written = 0; // lines already written to the file
std::FILE* g_file = nullptr;
std::FILE* g_section = nullptr; // the per-test log, if one is open
// logmem=1 (Increment 18 Part 4): while held, pump() keeps the new lines in memory (main thread only) instead of writing them, so a perf run has no card access from the logger.
bool g_hold = false;
std::vector<std::string> g_held;
size_t g_heldDropped = 0;
constexpr size_t kHeldCap = 20000; // lines (up to 20000 x 544 bytes = about 10 MB: each held line is a std::string of up to 511 characters plus its own overhead); past that the newest lines are dropped and counted

void writeLines(const std::vector<std::string>& lines, bool flush) {
	for (std::FILE* f : {g_file, g_section}) {
		if (!f) continue;
		for (auto& s : lines) {
			std::fputs(s.c_str(), f);
			std::fputc('\n', f);
		}
		if (flush) std::fflush(f); // a crash or a power-off still leaves everything up to the last frame on the card
	}
}

struct Lock {
	Lock() { if (g_mutex) SDL_LockMutex(g_mutex); }
	~Lock() { if (g_mutex) SDL_UnlockMutex(g_mutex); }
};
} // namespace

void init() {
	if (!g_mutex) g_mutex = SDL_CreateMutex();
}

void push(const char* fmt, ...) {
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	std::string s(buf);
	while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
	Lock l;
	g_lines.push_back(std::move(s));
	if (g_lines.size() > kCap) g_lines.pop_front();
	g_pushed++;
}

void openFile(const std::string& path) {
	if (g_file) std::fclose(g_file);
	g_file = std::fopen(path.c_str(), "w");
	{
		Lock l;
		// Write what is still buffered, i.e. the startup lines logged before the file was opened.
		g_written = g_pushed - g_lines.size();
	}
	pump();
}

void pump() {
	if (!g_file && !g_section) {
		Lock l;
		g_written = g_pushed;
		return;
	}
	std::vector<std::string> fresh;
	{
		Lock l;
		uint64_t oldest = g_pushed - g_lines.size();
		if (g_written < oldest) g_written = oldest; // the ring overflowed between pumps: those lines are lost
		for (uint64_t i = g_written; i < g_pushed; i++) fresh.push_back(g_lines[(size_t)(i - oldest)]);
		g_written = g_pushed;
	}
	if (fresh.empty()) return;
	if (g_hold) {
		for (auto& l : fresh) {
			if (g_held.size() < kHeldCap) g_held.push_back(std::move(l));
			else g_heldDropped++;
		}
		return;
	}
	writeLines(fresh, true);
}

void setHold(bool on) {
	if (g_hold && !on) writeHeld();
	g_hold = on;
	if (on) g_held.reserve(2048);
}

void writeHeld() {
	pump(); // takes the newest lines into the held list first
	if (g_held.empty() && !g_heldDropped) return;
	if (g_heldDropped) g_held.push_back("[debuglog] " + std::to_string(g_heldDropped) + " later line(s) did not fit in memory and were dropped");
	g_heldDropped = 0;
	writeLines(g_held, true);
	g_held.clear();
}

bool beginSection(const std::string& path) {
	endSection(); // also writes what was held and pumps, so earlier lines stay out of the new file
	g_section = std::fopen(path.c_str(), "w");
	return g_section != nullptr;
}

void endSection() {
	writeHeld();
	pump();
	if (g_section) std::fclose(g_section);
	g_section = nullptr;
}

bool sectionOpen() { return g_section != nullptr; }

void closeFile() {
	endSection();
	if (g_file) std::fclose(g_file);
	g_file = nullptr;
}

void flushNow() {
	// No lock held across the fflush / fsync on purpose: g_file and g_section are only ever assigned on the main thread (openFile, beginSection,
	// endSection, closeFile), which is the only caller here, and other threads touch only the line ring under the lock (push). pump() takes the lock
	// itself for the ring. Holding it over an fsync (slow on a card) would stall every logging thread for no gain.
	writeHeld();
	pump();
	for (std::FILE* f : {g_file, g_section}) {
		if (!f) continue;
		std::fflush(f);
		const int fd = ::fileno(f);
		if (fd >= 0) (void)::fsync(fd); // a card that cannot fsync (ENOSYS) just keeps the fflush
	}
}

void tail(std::vector<std::string>& out, size_t max) {
	Lock l;
	size_t n = std::min(max, g_lines.size());
	out.assign(g_lines.end() - (std::ptrdiff_t)n, g_lines.end());
}

void clear() {
	Lock l;
	g_written = g_pushed; // nothing pending is lost: pump() runs every frame, before anyone can press Clear
	g_lines.clear();
}
} // namespace debuglog
#endif
