// SPDX-License-Identifier: GPL-3.0-or-later
// Increment 18 Part 4: the debug log's hold mode (logmem=1). DebugLog.cpp is compiled with OPENSHOP_DEBUGTOOLS for this test only. Checks: lines are kept in memory
// and written only by writeHeld / setHold(false) / endSection / flushNow / closeFile, in order; the 20000-line cap drops the newest lines and says so; a per-test
// section gets exactly the lines pushed while it was open.
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "Check.h"
#include "core/DebugLog.h"

static std::vector<std::string> lines(const std::string& path) {
	std::ifstream f(path);
	std::vector<std::string> v;
	std::string s;
	while (std::getline(f, s)) v.push_back(s);
	return v;
}

int main() {
	char tmpl[] = "/tmp/debuglog_test_XXXXXX";
	const std::string dir = mkdtemp(tmpl);
	const std::string main1 = dir + "/main.txt", sec = dir + "/section.txt";

	debuglog::init();
	debuglog::openFile(main1);
	debuglog::setHold(true);
	debuglog::push("A1");
	debuglog::push("A2");
	debuglog::pump();
	CHECK(lines(main1).empty()); // held: nothing reached the file
	debuglog::writeHeld();
	CHECK((lines(main1) == std::vector<std::string>{"A1", "A2"}));
	debuglog::writeHeld(); // nothing new: nothing twice
	CHECK(lines(main1).size() == 2);

	// ordering across a section: a section gets the lines pushed while it was open, and the main file all of them, in order.
	debuglog::push("B1");
	CHECK(debuglog::beginSection(sec)); // writes B1 (held) to the main file first; the section starts empty
	CHECK(debuglog::sectionOpen());
	debuglog::push("B2");
	debuglog::pump();
	CHECK(lines(sec).empty() && lines(main1).size() == 3); // B2 still held
	debuglog::endSection(); // writes the held B2 to the main file AND the section, then closes it
	CHECK(!debuglog::sectionOpen());
	CHECK((lines(sec) == std::vector<std::string>{"B2"}));
	debuglog::push("B3");
	debuglog::flushNow(); // writes held lines and syncs
	CHECK((lines(main1) == std::vector<std::string>{"A1", "A2", "B1", "B2", "B3"}));
	CHECK((lines(sec) == std::vector<std::string>{"B2"})); // the closed section is not touched

	// the cap: 20000 lines are kept, later ones are dropped and counted, and the marker comes last
	debuglog::clear();
	for (int i = 0; i < 20005; i++) {
		debuglog::push("L%d", i);
		if (i % 100 == 99) debuglog::pump(); // the ring holds 600; pump often enough that nothing falls out of it
	}
	debuglog::writeHeld();
	std::vector<std::string> all = lines(main1);
	CHECK(all.size() == 5 + 20000 + 1);
	CHECK(all[5] == "L0" && all[5 + 19999] == "L19999");
	CHECK(all.back().find("[debuglog] 5 later line(s) did not fit in memory") == 0);

	// setHold(false) writes what is held and goes back to writing every pump
	debuglog::push("C1");
	debuglog::pump();
	CHECK(lines(main1).size() == all.size()); // still held
	debuglog::setHold(false);
	CHECK(lines(main1).size() == all.size() + 1 && lines(main1).back() == "C1");
	debuglog::push("C2");
	debuglog::pump();
	CHECK(lines(main1).back() == "C2"); // no longer held

	// closeFile writes the held lines too
	debuglog::setHold(true);
	debuglog::push("D1");
	debuglog::closeFile();
	CHECK(lines(main1).back() == "D1");

	// the in-memory ring that the debug screen and the writer read is capped at 600 lines however many are pushed (the heap creep seen on the
	// console at ~1 KB per perf sample is this ring filling up, not a leak)
	debuglog::clear();
	for (int i = 0; i < 5000; i++) debuglog::push("ring line %d with some padding to make it a heap string", i);
	std::vector<std::string> ring;
	debuglog::tail(ring, 100000);
	CHECK(ring.size() == 600 && ring.back().find("ring line 4999") == 0);

	std::system(("rm -rf '" + dir + "'").c_str());
	return checkReport("debuglog_test");
}
