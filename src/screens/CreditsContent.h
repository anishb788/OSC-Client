// SPDX-License-Identifier: GPL-3.0-or-later
// The text of the Credits screen (M4 Increment 4d), kept in one place so Increment 16 can move it behind tr() and so a later increment adds a line
// (15: the fallback font under FONT) by appending to one list. Plain data; the layout is ui/CreditsLayout.h.
#pragma once
#include <string>
#include <vector>

#include "ui/CreditsLayout.h"

namespace creditscontent {

// The app name and, muted beside it, "<version> · an Open Shop Channel client" (the version is OPENSHOP_VERSION).
creditslayout::Header header();
// APP CATALOG, APPS, FONT, BUILT WITH, in that order (two columns, left to right).
const std::vector<creditslayout::Block>& blocks();
// The full-width line under the blocks.
const char* fineLine();

} // namespace creditscontent
