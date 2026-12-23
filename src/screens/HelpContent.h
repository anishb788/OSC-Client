// SPDX-License-Identifier: GPL-3.0-or-later
// The text of the Help screen (M4 Increment 4c), kept in one place so Increment 16 can move it behind tr(). Plain data, no SDL: the layout
// (ui/HelpLayout.h) and the screen read it, and tests/help_test.cpp checks it. Every sentence describes what ships today; where a later increment
// changes the behaviour a `CONTENT PASS` comment in HelpContent.cpp says which one, and Increment 29 re-checks the lot.
#pragma once
#include <string>
#include <vector>

#include "core/HelpTypes.h"

namespace helpcontent {

enum class Topic { Controls, Installing, Music, Troubleshooting };
inline constexpr int kTopicCount = 4;
const char* topicTitle(Topic t);

const std::vector<Block>& topicBlocks(Topic t);

const std::vector<ControlRow>& controlRows();

} // namespace helpcontent
