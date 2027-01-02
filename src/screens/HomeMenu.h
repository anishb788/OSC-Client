// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Drawing and sounds of the HOME menu (M5 H14a, H14b). The state is core/HomeMenu.h's.
#include "core/HomeMenu.h"
#include "ui/Ui.h"

namespace homemenu {

// HOME opens or closes the menu: the HOME sound on opening, Back on closing, nothing when it changes nothing.
void openMenu(State& state, bool animate);
void closeMenu(State& state, bool animate);

// The overlay over the screen already drawn: the dim, the "HOME Menu" top bar, the Exit button and the bottom bar. `batteries` null = no
// battery strip (the PC). Draws on the current Ui layer; the caller pushes it. True when Exit was pressed (its Select has played).
bool draw(Ui& ui, const State& state, const battery::Slots* batteries);

} // namespace homemenu
