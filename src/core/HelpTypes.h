// SPDX-License-Identifier: GPL-3.0-or-later
// The shapes of the Help text (M4 Increment 4c): the blocks of a topic and the rows of the Controls table. Plain data with no behaviour, so the layout
// (ui/HelpLayout.h) can use them without depending on the screen's content (screens/HelpContent.h), which fills them in.
#pragma once
#include <string>
#include <vector>

namespace helpcontent {

// A block of a topic's text. Heading is a bold line (long ones wrap), Para is body text, Note is muted body text, Table is the Controls table (one per topic at most).
enum class BlockKind { Heading, Para, Note, Table };
struct Block {
	BlockKind kind;
	std::string text;
};
// The Controls table. Each cell lists the buttons (drawn as key caps; two caps in one cell read "A or B"); an empty list means "no such button".
// KEEP IN STEP WITH platform::poll (src/platform/Platform.cpp): a row here is true only while poll maps the same buttons to the same action
// (Classic FULL_R / FULL_L = + / -, no Classic music button). Increment 12 generates this table from the mapping.
struct ControlRow {
	std::vector<std::string> wii, classic;
	std::string action;
};
// The table's column headers, as text keys (core/I18nStrings.cpp).
inline constexpr const char* kControlHeaderKeys[3] = {"help.table.wii_remote", "help.table.classic", "help.table.action"};
} // namespace helpcontent
