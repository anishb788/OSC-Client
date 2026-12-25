// SPDX-License-Identifier: GPL-3.0-or-later
// What the debug overlay shows about the network (M4 2b). Plain data, no includes beyond the basics.
#pragma once
#include <cstdint>

namespace net {

// One request, as HttpTransfer saw it, in wall-clock time. -1: that point was never reached.
struct Timing {
	int connectMs = -1;    // from beginConnect to connected, including any time other jobs held the thread; the last hop's
	int firstByteMs = -1;  // the LAST hop's first response byte, timed from the start of the WHOLE request (earlier hops included)
	int totalMs = -1;      // from the request's start to its end
	uint64_t bytes = 0;    // body bytes received
	bool failed = false;
};

struct NetStats {
	bool any = false;      // `last` holds a finished request
	Timing last;
	int inFlight = 0;      // requests started and not finished
};

} // namespace net
