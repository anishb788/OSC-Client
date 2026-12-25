// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increments 2 and 2b: the debug overlay's frame window and lines (src/core/Diag.*), and the no-vsync frame cap.
#include <string>

#include "Check.h"
#include "core/Diag.h"

namespace {

void testPace() {
	CHECK(diag::paceDelayMs(0) == 17); // rounded up: never more than 60 a second
	CHECK(diag::paceDelayMs(5.0) == 12);
	CHECK(diag::paceDelayMs(16.0) == 1);
	CHECK(diag::paceDelayMs(16.7) == 0);
	CHECK(diag::paceDelayMs(20.0) == 0); // 50 Hz video is never slowed
	CHECK(diag::paceDelayMs(1e9) == 0);
	CHECK(diag::paceDelayMs(-1) == 0);
}

void testNetLine() {
	net::NetStats n;
	CHECK(diag::netLine(n) == "net: idle");
	n.inFlight = 2;
	CHECK(diag::netLine(n) == "net: 2 active");
	n.any = true;
	n.inFlight = 0;
	n.last = {12, 80, 300, 46285, false};
	CHECK(diag::netLine(n) == "net: connect 12 ms, first byte 80 ms, total 300 ms, 45.2 KB, 0 active");
	n.last = {-1, -1, 10000, 0, true};
	CHECK(diag::netLine(n) == "net (failed): connect -, first byte -, total 10000 ms, 0.0 KB, 0 active");
}

void testWindowAndLines() {
	diag::Overlay o;
	diag::Stats s;
	s.textCount = 84;
	s.textBytes = 1234 * 1024;
	s.iconCount = 24;
	s.iconBytes = 300 * 1024;
	CHECK(o.lines().empty());
	CHECK(o.addFrame(10)); // the first frame: show something at once
	o.rebuild(s, "OpenShop", "0.3.0", 0);
	CHECK(o.lines().size() == 5);
	CHECK(o.lines()[0] == "frame: - avg, - worst, vsync on");
	CHECK(o.lines()[1] == "textures: text 84 (1234 KB), icons 24 (300 KB)");
	CHECK(o.lines()[2] == "claimed: MEM1 n/a, MEM2 n/a");
	CHECK(o.lines()[3] == "net: idle");
	CHECK(o.lines()[4] == "OpenShop 0.3.0, built 1970-01-01 00:00 UTC");

	// 10 + 9 x 100 + 90 = 1000 ms over 11 frames; nothing is due before that.
	for (int i = 0; i < 9; i++) CHECK(!o.addFrame(100));
	CHECK(o.addFrame(90));
	s.memKnown = true;
	s.mem1 = 20u << 20;
	s.mem2 = (8u << 20) + (1u << 19);
	s.vsync = false;
	o.rebuild(s, "OpenShop", "0.3.0", 0);
	CHECK(o.lines()[0] == "frame: 90.9 ms avg, 100.0 ms worst, vsync off, capped at 60");
	CHECK(o.lines()[2] == "claimed: MEM1 20.0 MB, MEM2 8.5 MB");

	// The next window starts clean: the earlier worst is gone.
	for (int i = 0; i < 49; i++) CHECK(!o.addFrame(20));
	CHECK(o.addFrame(20));
	o.rebuild(s, "OpenShop", "0.3.0", 0);
	CHECK(o.lines()[0] == "frame: 20.0 ms avg, 20.0 ms worst, vsync off, capped at 60");

	o.reset();
	CHECK(o.lines().empty());
	CHECK(o.addFrame(16));
	o.rebuild(s, "OpenShop", "0.3.0", 0);
	CHECK(o.lines()[0].rfind("frame: - avg", 0) == 0);
}

} // namespace

int main() {
	testPace();
	testNetLine();
	testWindowAndLines();
	return checkReport("diag_test");
}
