// SPDX-License-Identifier: GPL-3.0-or-later
// How the paged screens split their rows (M4 Increment 9: Large text makes rows taller, so a page holds fewer). Pure and header only, for the
// screens and the host tests.
#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

#include "gfx/TextSize.h"
#include "install/ProgressText.h"

namespace paging {

// The app lists: rows per page (two lines of Large text need a taller row), and the pages `items` rows take (at least one).
inline int listPerPage() { return textsize::large() ? 4 : 5; }
inline int pageCount(int items, int perPage) { return std::max(1, (items + perPage - 1) / perPage); }

// Downloads: the section label, the gap above a label that follows another section, the gap between rows, and the row heights.
inline float dlHeadH() { return textsize::box(20, 25); }
inline constexpr float kDlSecGap = 4, kDlRowGap = 4;
inline float dlRowHeight(install::DlSection s) { return s == install::DlSection::Now ? textsize::box(58, 70) : textsize::box(50, 58); }

// Index of the first row of every page. A row starts a new page when it (and its section label, when the page has none for it yet) no longer fits.
inline std::vector<size_t> downloadPageStarts(const std::vector<install::DlRow>& rows, float avail) {
	std::vector<size_t> starts{0};
	float y = 0;
	bool haveSection = false;
	install::DlSection cur = install::DlSection::Now;
	for (size_t i = 0; i < rows.size(); i++) {
		const bool head = !haveSection || rows[i].section != cur;
		const float need = (head ? (haveSection ? kDlSecGap : 0.0f) + dlHeadH() : 0.0f) + dlRowHeight(rows[i].section);
		if (y + need > avail && y > 0) {
			starts.push_back(i);
			y = 0;
			haveSection = false;
			i--; // lay this row out again at the top of the new page
			continue;
		}
		y += need + kDlRowGap;
		cur = rows[i].section;
		haveSection = true;
	}
	return starts;
}

} // namespace paging
