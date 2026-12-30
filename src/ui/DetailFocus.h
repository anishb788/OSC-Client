// SPDX-License-Identifier: GPL-3.0-or-later
// The D-pad's way in and out of Detail's description panel (M5 H5b), apart from the screen so it can be host-tested. Right from the primary capsule
// or Delete reaches the panel; Up / Down scroll it, and only a fresh press leaves it at an end; Left goes back to the button it was reached from.
#pragma once
#include "core/Input.h"
#include "ui/Ui.h"

namespace detailfocus {

struct Description {
	Id from = 0; // the button the D-pad was last on
	// Once per frame while the description scrolls, after the panel's item(). `del` is 0 without a Delete button. `target` is the scroll the panel is
	// going to, `maxScroll` the furthest it can.
	void link(Ui& ui, Id panel, Id download, Id del, float target, float maxScroll) {
		if (ui.focused(download)) from = download;
		else if (del && ui.focused(del)) from = del;
		ui.link(download, BTN_RIGHT, panel);
		if (del) ui.link(del, BTN_RIGHT, panel);
		ui.link(panel, BTN_LEFT, del && from == del ? del : download);
		ui.holdLink(panel, BTN_UP | BTN_DOWN);                  // a held direction never leaves the panel
		if (target > 0.5f) ui.link(panel, BTN_UP, 0);            // nowhere: it scrolls
		if (target < maxScroll - 0.5f) ui.link(panel, BTN_DOWN, 0);
	}
};

} // namespace detailfocus
