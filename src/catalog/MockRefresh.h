// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Dev knobs for the MOCK catalog on a Refresh (M3 Increment 13b): they make a Refresh change what the app sees, so the survival of jobs, history, toasts and
// the installed index across a generation change can be watched (and run under ASan) without a network.
//   mockdrop=<slug>[:<from>[:<count>]]   the app is missing from the catalog that Refresh number <from> (default 1) and the following ones; <count> > 0 limits it
//                                        to that many Refreshes, so the app comes back afterwards (0 / absent = stays gone).
//   mockbump=<slug>[:<from>[:<count>]]   the same range; the app's version becomes "<version>+r<N>" (N = the Refresh number): an update for the installed index.
// Refresh numbers count from 1: the first Refresh after start-up is 1 (App passes catalogGeneration() when the Refresh starts). Startup loads (refreshNo 0)
// are never touched. Pure values, no pointers.
#include <algorithm>
#include <string>

#include "catalog/Catalog.h"

struct MockRefreshKnob {
	std::string slug;
	int from = 1;
	int count = 0;
	bool set() const { return !slug.empty(); }
	bool active(int refreshNo) const {
		if (!set() || refreshNo < 1 || refreshNo < from) return false;
		return count <= 0 || refreshNo < from + count;
	}
};

inline MockRefreshKnob parseMockRefreshKnob(const std::string& v) {
	MockRefreshKnob k;
	auto num = [](const std::string& s, int def) {
		if (s.empty() || s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos) return def;
		return std::max(0, std::stoi(s));
	};
	const size_t c1 = v.find(':');
	k.slug = v.substr(0, c1);
	if (c1 == std::string::npos) return k;
	const size_t c2 = v.find(':', c1 + 1);
	k.from = std::max(1, num(v.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1), 1));
	if (c2 != std::string::npos) k.count = num(v.substr(c2 + 1), 0);
	return k;
}

// Applies both knobs to a freshly built mock catalog (before it is handed to App). Returns true when anything changed.
inline bool applyMockRefresh(Catalog& c, const MockRefreshKnob& drop, const MockRefreshKnob& bump, int refreshNo) {
	bool changed = false;
	if (bump.active(refreshNo))
		for (AppEntry& a : c.apps)
			if (a.slug == bump.slug) {
				a.version += "+r" + std::to_string(refreshNo);
				changed = true;
			}
	if (drop.active(refreshNo)) {
		const size_t before = c.apps.size();
		c.apps.erase(std::remove_if(c.apps.begin(), c.apps.end(), [&](const AppEntry& a) { return a.slug == drop.slug; }), c.apps.end());
		changed = changed || c.apps.size() != before;
	}
	if (changed) c.finalize(); // the slug index and the counts are derived from `apps`
	return changed;
}
