// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Per-phase frame timing for perf=1 (M3 Increment 18 Part 4, "UI hitches"). Header only, no SDL, so the host tests and every other source file can use it.
//
// WHAT IT ANSWERS. A "slow frame" line used to say only "before draw 716 ms": a poll, a lock, a card access or a log write could all hide in
// that. The main loop now brackets its steps with Scope (a named Phase), the text cache reports each texture it had to create (noteText),
// the file helpers report every file call made on the MAIN thread (IoScope: label = the call and the file's last path part) and the main
// thread's lock acquisitions report their wait (LockWait). A slow frame then logs its largest phases by name.
//
// COST. Disabled (the default, and every release build: App enables it only for perf=1 in a DEBUGTOOLS build) every hook is one relaxed atomic load.
// Enabled it is a steady_clock read per bracket. Only the thread that called markMainThread() is ever measured: the workers' card access is
// the point of the question, not the thing measured, and they would race on the frame's numbers.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>

namespace perfphase {

enum Phase : int {
	Poll,       // platform::poll: SDL events, WPAD / GC pads
	SysTick,    // Reset / Power flags and the dev exit triggers
	Results,    // net worker's results (closures run on the main thread: catalog arrival, icon decodes)
	JobsUpdate, // Jobs::update: results from the install worker, starting the next job, the snapshot
	Indexing,   // the installed-apps index, job toasts, confirmation, dev triggers
	LogPump,    // debuglog::pump: the log file write and fflush (DEBUGTOOLS only; the one part the release build does not have)
	UiBegin,    // transitions, Ui::beginFrame
	IconsBegin, // IconCache::beginFrame (texture uploads), icon prune start
	Draw,       // the screen's draw (includes the text it creates), toasts, dialog
	Present,    // gfx.endFrame: the present / vsync wait
	EndFrame,   // text.endFrame (eviction), icons endFrame
	PerfBlock,  // the perf=1 lines of the PREVIOUS frame (they are written after that frame's own time was taken, so no other phase holds them)
	kPhases
};

inline const char* phaseName(int p) {
	static const char* const n[kPhases] = {"poll", "system tick", "net results", "jobs update", "index / toasts", "log pump (debug only)",
	                                       "ui begin", "icons begin", "draw", "present", "end of frame", "perf lines (prev. frame)"};
	return p >= 0 && p < kPhases ? n[p] : "?";
}

// One thing that ate time inside a phase: a file call, a lock wait or a text texture burst.
struct Item {
	char label[56] = {};
	double ms = 0;
};

struct Frame {
	double phaseMs[kPhases] = {};
	int textMade = 0;
	double textMs = 0;
	int ioCount = 0;
	double ioMs = 0;
	int lockCount = 0;
	double lockMs = 0;
	int logCount = 0;  // LOG() console writes by the main thread this frame (SYS_Report / stderr: the UART path, paid by every build)
	double logMs = 0;
	int ringCount = 0; // debuglog::push calls by the main thread (DEBUGTOOLS only): the format and the ring lock, which a logging worker can hold
	double ringMs = 0;
	static constexpr int kKeep = 3;
	Item io[kKeep];   // the longest file calls, longest first
	Item lock[kKeep]; // the longest lock waits
	// The sum of the phases of THIS frame (not PerfBlock, which is the previous frame's perf lines); what the frame's wall time is compared with.
	double accounted() const {
		double t = 0;
		for (int p = 0; p < kPhases; p++)
			if (p != PerfBlock) t += phaseMs[p];
		return t;
	}
};

inline void keepLongest(Item* list, const char* label, double ms) {
	int at = -1;
	for (int i = 0; i < Frame::kKeep; i++)
		if (ms > list[i].ms) { at = i; break; }
	if (at < 0) return;
	for (int i = Frame::kKeep - 1; i > at; i--) list[i] = list[i - 1];
	std::snprintf(list[at].label, sizeof list[at].label, "%s", label);
	list[at].ms = ms;
}

// What a frame spent, ranked: "draw 40.1, file read cache/x 33.0 ..." Only entries of at least `minMs` are listed, at most `max`.
// The phases and the file / lock / text items are listed together, so the cause of a phase shows next to the phase.
inline std::string describe(const Frame& f, double minMs, int max = 6, size_t maxLen = 200) {
	struct E { std::string s; double ms; };
	E e[kPhases + 2 * Frame::kKeep + 3];
	int n = 0;
	char buf[96];
	for (int p = 0; p < kPhases; p++)
		if (f.phaseMs[p] >= minMs) { std::snprintf(buf, sizeof buf, "%s %.1f", phaseName(p), f.phaseMs[p]); e[n++] = {buf, f.phaseMs[p]}; }
	for (int i = 0; i < Frame::kKeep; i++) {
		if (f.io[i].ms >= minMs) { std::snprintf(buf, sizeof buf, "[file %s %.1f]", f.io[i].label, f.io[i].ms); e[n++] = {buf, f.io[i].ms}; }
		if (f.lock[i].ms >= minMs) { std::snprintf(buf, sizeof buf, "[lock %s %.1f]", f.lock[i].label, f.lock[i].ms); e[n++] = {buf, f.lock[i].ms}; }
	}
	if (f.logMs >= minMs) { std::snprintf(buf, sizeof buf, "[LOG(): %d lines %.1f]", f.logCount, f.logMs); e[n++] = {buf, f.logMs}; }
	if (f.ringMs >= minMs) { std::snprintf(buf, sizeof buf, "[log ring: %d lines %.1f]", f.ringCount, f.ringMs); e[n++] = {buf, f.ringMs}; }
	if (f.textMs >= minMs) { std::snprintf(buf, sizeof buf, "[text: %d made %.1f]", f.textMade, f.textMs); e[n++] = {buf, f.textMs}; }
	std::stable_sort(e, e + n, [](const E& a, const E& b) { return a.ms > b.ms; });
	std::string out;
	// At most `maxLen` characters (the debug log keeps 511 per line; the caller's own text and the file:line prefix come on top of this).
	for (int i = 0; i < n && i < max; i++) {
		if (!out.empty() && out.size() + 2 + e[i].s.size() > maxLen) break;
		out += (out.empty() ? "" : ", ") + e[i].s;
	}
	return out.empty() ? std::string("nothing over the limit") : out;
}

// The name of the phase that took most of the frame (for the tally of slow frames by cause). A file call or lock wait that is more than half of
// the worst phase is named instead, because the cause matters more than the phase that contains it.
inline std::string dominant(const Frame& f) {
	int best = 0;
	for (int p = 1; p < kPhases; p++)
		if (f.phaseMs[p] > f.phaseMs[best]) best = p;
	const double top = f.phaseMs[best];
	if (f.io[0].ms > top * 0.5 && f.io[0].ms > 0) return std::string("file ") + f.io[0].label;
	if (f.lock[0].ms > top * 0.5 && f.lock[0].ms > 0) return std::string("lock ") + f.lock[0].label;
	if (f.textMs > top * 0.5 && f.textMs > 0) return "text creation";
	if (f.logMs > top * 0.5 && f.logMs > 0) return "LOG() lines";
	if (f.ringMs > top * 0.5 && f.ringMs > 0) return "log ring";
	return phaseName(best);
}

// Counts of slow frames by the dominant name, for the window summary.
class Tally {
public:
	void add(const std::string& name) {
		for (int i = 0; i < n_; i++)
			if (names_[i] == name) { counts_[i]++; return; }
		if (n_ < kMax) { names_[n_] = name; counts_[n_++] = 1; }
		else other_++;
	}
	// The `maxItems` most frequent causes; the rest is added up as "other" (one debug log line holds 511 characters).
	std::string text(int maxItems = 6) const {
		int idx[kMax];
		for (int i = 0; i < n_; i++) idx[i] = i;
		std::stable_sort(idx, idx + n_, [&](int a, int b) { return counts_[a] > counts_[b]; });
		std::string out;
		int rest = other_;
		for (int i = 0; i < n_; i++) {
			if (i < maxItems) out += (out.empty() ? "" : ", ") + names_[idx[i]].substr(0, 60) + " " + std::to_string(counts_[idx[i]]);
			else rest += counts_[idx[i]];
		}
		if (rest) out += ", other " + std::to_string(rest);
		return out.empty() ? std::string("none") : out;
	}
	int total() const {
		int t = other_;
		for (int i = 0; i < n_; i++) t += counts_[i];
		return t;
	}
private:
	static constexpr int kMax = 24;
	std::string names_[kMax];
	int counts_[kMax] = {};
	int n_ = 0, other_ = 0;
};

// Sums over many frames (a 120-frame block, a job window): average and worst per phase, the time no phase accounts for, and the counts of text
// textures, file calls, lock waits and LOG() lines. The text comes in two pieces (phasesText, countersText) because each goes in its own debug log
// line: one line holds 511 characters and the first version, one line with everything, was cut off.
class Sums {
public:
	// `rawMs` is the frame's wall time (top of the loop to after present); the part no phase holds is "unaccounted". -1 = not known.
	void add(const Frame& f, double rawMs = -1) {
		frames_++;
		for (int p = 0; p < kPhases; p++) {
			sum_[p] += f.phaseMs[p];
			worst_[p] = std::max(worst_[p], f.phaseMs[p]);
		}
		if (rawMs >= 0) {
			const double u = std::max(0.0, rawMs - f.accounted());
			unaccSum_ += u;
			unaccWorst_ = std::max(unaccWorst_, u);
		}
		textMade_ += f.textMade; textMs_ += f.textMs; worstText_ = std::max(worstText_, f.textMs);
		ioCount_ += f.ioCount; ioMs_ += f.ioMs; worstIo_ = std::max(worstIo_, f.io[0].ms);
		lockCount_ += f.lockCount; lockMs_ += f.lockMs; worstLock_ = std::max(worstLock_, f.lock[0].ms);
		logCount_ += f.logCount; logMs_ += f.logMs; worstLog_ = std::max(worstLog_, f.logMs);
		ringCount_ += f.ringCount; ringMs_ += f.ringMs; worstRing_ = std::max(worstRing_, f.ringMs);
	}
	long frames() const { return frames_; } // used by the tests
	// "poll 0.20/3.1, draw 11.00/48.2, ..." (average ms per frame / worst ms in one frame) for the phases whose average is at least 0.05 ms or worst at least 5 ms.
	std::string phasesText() const {
		std::string out;
		char buf[96];
		for (int p = 0; p < kPhases; p++) {
			const double avg = frames_ ? sum_[p] / (double)frames_ : 0;
			if (avg < 0.05 && worst_[p] < 5) continue;
			std::snprintf(buf, sizeof buf, "%s %.2f/%.1f", phaseName(p), avg, worst_[p]);
			out += (out.empty() ? "" : ", ") + std::string(buf);
		}
		std::snprintf(buf, sizeof buf, "%sunaccounted %.2f/%.1f", out.empty() ? "" : ", ", frames_ ? unaccSum_ / (double)frames_ : 0.0, unaccWorst_);
		out += buf;
		return out;
	}
	std::string countersText() const {
		char buf[512];
		std::snprintf(buf, sizeof buf,
		              "text textures made %ld (%.1f ms total, worst frame %.1f ms); main-thread file calls %ld (%.1f ms total, worst %.1f ms); "
		              "timed lock waits %ld (%.1f ms total, worst %.1f ms); LOG() console writes %ld (%.1f ms total, worst frame %.1f ms); "
		              "debug log ring pushes %ld (%.1f ms total, worst frame %.1f ms)",
		              textMade_, textMs_, worstText_, ioCount_, ioMs_, worstIo_, lockCount_, lockMs_, worstLock_, logCount_, logMs_, worstLog_,
		              ringCount_, ringMs_, worstRing_);
		return buf;
	}
	std::string text() const { return phasesText() + "; " + countersText(); }
private:
	long frames_ = 0, textMade_ = 0, ioCount_ = 0, lockCount_ = 0, logCount_ = 0, ringCount_ = 0;
	double logMs_ = 0, worstLog_ = 0, ringMs_ = 0, worstRing_ = 0, unaccSum_ = 0, unaccWorst_ = 0;
	double sum_[kPhases] = {}, worst_[kPhases] = {};
	double textMs_ = 0, worstText_ = 0, ioMs_ = 0, worstIo_ = 0, lockMs_ = 0, worstLock_ = 0;
};

// ---- the live state (main thread writes; `on` and `mainId` are read by every thread) ----
struct State {
	std::atomic<bool> on{false};
	std::atomic<size_t> mainId{0}; // hash of the main thread's id (a 32-bit value on the Wii: 32-bit PPC has no 64-bit atomics)
	Frame frame;
	double carryPerfMs = 0; // the perf lines' time, handed to the next frame (see notePerfBlock)
	int ioDepth = 0; // nested file helpers (writeFileAtomic -> commitFile) count once
	// Text textures made since the last takeTextSamples(): the strings, for the block line (the cause of text growth at idle).
	static constexpr int kSamples = 6;
	char sample[kSamples][56] = {};
	int sampleCount = 0;   // distinct-ish strings kept
	long madeSinceTake = 0;
};
inline State& state() {
	static State s;
	return s;
}

inline void enable(bool on) { state().on.store(on, std::memory_order_relaxed); }
inline bool enabled() { return state().on.load(std::memory_order_relaxed); }
inline size_t thisThread() { return std::hash<std::thread::id>{}(std::this_thread::get_id()); }
inline void markMainThread() { state().mainId.store(thisThread(), std::memory_order_relaxed); }
// True when measuring is on AND the caller is the main thread.
inline bool active() {
	State& s = state();
	return s.on.load(std::memory_order_relaxed) && s.mainId.load(std::memory_order_relaxed) == thisThread();
}
inline double nowMs() {
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}
inline void beginFrame() {
	if (!enabled()) return;
	State& s = state();
	s.frame = Frame{};
	s.frame.phaseMs[PerfBlock] = s.carryPerfMs; // what the previous frame's perf lines cost
	s.carryPerfMs = 0;
}
// Main thread, at the end of a loop iteration: how long that iteration's perf=1 bookkeeping (log lines, heap probes) took after its time was taken.
inline void notePerfBlock(double ms) {
	if (active()) state().carryPerfMs = ms;
}
inline const Frame& frame() { return state().frame; }

// Time spent in one phase of the main loop, added to the frame when the scope ends (a phase can be entered twice in a frame).
class Scope {
public:
	explicit Scope(Phase p) : p_(p), t0_(active() ? nowMs() : -1) {}
	~Scope() { end(); }
	void end() {
		if (t0_ >= 0) state().frame.phaseMs[p_] += nowMs() - t0_;
		t0_ = -1;
	}
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
private:
	Phase p_;
	double t0_;
};

// A file call on the main thread. `what` is the call ("read", "write", "stat", ...); `path` is shortened to its last two parts. Nested calls count once.
class IoScope {
public:
	IoScope(const char* what, std::string_view path = {}) : t0_(-1) {
		if (!active()) return;
		State& s = state();
		if (s.ioDepth++ > 0) { nested_ = true; return; }
		t0_ = nowMs();
		size_t cut = path.size();
		for (int parts = 0; cut > 0 && parts < 2;) {
			size_t k = path.rfind('/', cut - 1);
			if (k == std::string_view::npos) { cut = 0; break; }
			cut = k;
			parts++;
		}
		const std::string_view tail = cut == 0 ? path : path.substr(cut + 1);
		std::snprintf(label_, sizeof label_, "%s %.*s", what, (int)std::min<size_t>(tail.size(), 40), tail.data());
	}
	~IoScope() {
		if (t0_ < 0 && !nested_) return;
		State& s = state();
		s.ioDepth--;
		if (nested_) return;
		const double ms = nowMs() - t0_;
		s.frame.ioCount++;
		s.frame.ioMs += ms;
		keepLongest(s.frame.io, label_, ms);
	}
	IoScope(const IoScope&) = delete;
	IoScope& operator=(const IoScope&) = delete;
private:
	double t0_;
	bool nested_ = false;
	char label_[56] = {};
};

// The main thread waiting to take a lock (the time before the lock is held, not the time it is held).
class LockWait {
public:
	explicit LockWait(const char* label) : label_(label), t0_(active() ? nowMs() : -1) {}
	void acquired() {
		if (t0_ < 0) return;
		const double ms = nowMs() - t0_;
		State& s = state();
		s.frame.lockCount++;
		s.frame.lockMs += ms;
		keepLongest(s.frame.lock, label_, ms);
		t0_ = -1;
	}
private:
	const char* label_;
	double t0_;
};

// One half of a LOG() call on the main thread (Log.h). LogScope() times the console write (SYS_Report on the Wii: EXI UART bytes, whatever is attached),
// which every build pays; LogScope(true) times debuglog::push (DEBUGTOOLS only: the formatting and the ring's lock, which a logging worker can hold). The
// log FILE write is the "log pump" phase, not this.
class LogScope {
public:
	explicit LogScope(bool ring = false) : ring_(ring), t0_(active() ? nowMs() : -1) {}
	~LogScope() {
		if (t0_ < 0) return;
		State& s = state();
		const double ms = nowMs() - t0_;
		if (ring_) { s.frame.ringCount++; s.frame.ringMs += ms; }
		else { s.frame.logCount++; s.frame.logMs += ms; }
	}
	LogScope(const LogScope&) = delete;
	LogScope& operator=(const LogScope&) = delete;
private:
	bool ring_;
	double t0_;
};

// A text texture was created on the main thread (Text::get, a cache miss): `ms` includes the render, the upload and the cache insert.
// `style` is a short tag of the font and size ("B18" = bold 18 px), so two sizes of one string show apart.
inline void noteText(double ms, std::string_view str, const char* style = "") {
	if (!active()) return;
	State& s = state();
	s.frame.textMade++;
	s.frame.textMs += ms;
	s.madeSinceTake++;
	if (s.sampleCount < State::kSamples) {
		char tag[56];
		std::snprintf(tag, sizeof tag, "%s%s%.*s", style, style[0] ? " " : "", (int)std::min<size_t>(str.size(), 40), str.data());
		for (int i = 0; i < s.sampleCount; i++)
			if (std::strcmp(s.sample[i], tag) == 0) return; // one string made again and again must not fill every slot
		std::snprintf(s.sample[s.sampleCount++], sizeof s.sample[0], "%s", tag);
	}
}
// "N new text textures; e.g. \"...\", ..." since the last call, and resets; empty when none.
inline std::string takeTextSamples() {
	State& s = state();
	std::string out;
	if (s.madeSinceTake > 0) {
		out = std::to_string(s.madeSinceTake) + " text textures created";
		for (int i = 0; i < s.sampleCount; i++) out += std::string(i ? ", \"" : ": \"") + s.sample[i] + "\"";
	}
	s.madeSinceTake = 0;
	s.sampleCount = 0;
	return out;
}

// ---- the debug log lines (App.cpp writes them with LOG("%s", ...)) ----
// One debug log line holds 511 characters including the "[File.cpp:1234] " prefix (debuglog::push); a longer one is cut silently. Every perf=1 line is built
// here so a test can check its worst case; kMaxMessage leaves room for the longest prefix.
constexpr size_t kMaxMessage = 460;
inline std::string clip(std::string m) { // a guard only: the builders below are tested to stay under the limit
	if (m.size() > kMaxMessage) { m.resize(kMaxMessage - 3); m += "..."; }
	return m;
}
inline std::string windowPhasesLine(const Sums& s) { return "perf: job window phases (avg/worst ms per frame): " + s.phasesText(); }
inline std::string windowCountersLine(const Sums& s) { return "perf: job window counters: " + s.countersText(); }
inline std::string windowSlowLine(const Tally& t) {
	return "perf: job window frames over 50 ms (" + std::to_string(t.total()) + "), by what took most of the frame: " + t.text();
}
inline std::string blockPhasesLine(const Sums& s) { return "perf: phases (avg/worst ms per frame): " + s.phasesText(); }
inline std::string blockCountersLine(const Sums& s) { return "perf: counters: " + s.countersText(); }
// `where` is "in a job window" or "(no job running)"; `job` is what the install worker is doing ("" = nothing / unknown).
inline std::string slowFrameLine(const char* where, double raw, double before, double draw, double present, const Frame& f, const std::string& job) {
	char buf[200];
	std::snprintf(buf, sizeof buf, "perf: slow frame %.1f ms %s: before draw %.1f ms, draw %.1f ms, present %.1f ms; unaccounted %.1f ms; where it went: ", raw, where,
	              before, draw, present, std::max(0.0, raw - f.accounted()));
	std::string out = buf + describe(f, 3.0, 6, 190);
	if (!job.empty()) out += "; job: " + job.substr(0, 60);
	return out;
}
// "N text textures created: ..." (see noteText) is built by takeTextSamples(): at most 6 strings of at most 55 characters.

} // namespace perfphase
