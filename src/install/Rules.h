// SPDX-License-Identifier: GPL-3.0-or-later
// Pure install rules: archive entry names, case folding, system and own roots, the subdirectory hint filter.
// No SDL, libogc or file access. Case folding is ASCII-only and locale-independent. Links with core/NameRules.cpp
// (isReservedDeviceName); catalog/Catalog.cpp (installRefusal) uses filterSubdirHint, so Rules.cpp must not depend on
// the catalog.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace install {

constexpr size_t kMaxEntryNameBytes = 240;
constexpr size_t kMaxEntrySegments = 16;

enum class NameReject {
	None,
	Empty,
	Backslash,
	Absolute,
	DrivePrefix,
	BadSegment,    // "." or ".." or an empty segment
	TrailingDotSpace,
	BadChar,       // FAT-illegal character, control character or DEL
	BadUnicode,    // valid UTF-8 that is unsafe in a file name: above U+FFFF, C1 control, invisible or bidi, fold look-alike
	LeadingSpace,  // a segment starting with a space
	BadUtf8,
	ReservedName,
	FatAlias,      // "~<digit>" in a segment (the FAT 8.3 alias pattern; see core/FileUtil.h)
	TooLong,
	TooDeep,
};

struct EntryName {
	bool ok = false;
	bool isDir = false;              // the name ended in one '/'
	std::string relPath;             // segments joined with '/', no trailing '/'
	std::vector<std::string> segments;
	NameReject reason = NameReject::None;
};

// Validates one zip entry name (untrusted bytes). A backslash is never turned into a separator: it rejects the name.
EntryName validateEntryName(std::string_view name);
const char* describe(NameReject r);

// ASCII case fold for FAT (case-insensitive) collision checks. Bytes above 127 are left alone.
std::string foldKey(std::string_view path);

// Like foldKey, plus simple (1:1) Unicode case folding of Latin-1 Supplement, Latin Extended-A/B, Greek and Cyrillic, so
// "apps/x/\xc3\xa9" and "apps/x/\xc3\x89" (e-acute, E-acute) collide the way FAT's case-insensitive lookup treats them. The
// input is decoded as UTF-8, each code point folded, and the result re-encoded; a byte that is not valid UTF-8 is copied as is.
// Only the extraction's collision check uses it (foldKey stays ASCII-only for the other callers).
std::string foldKeyUnicode(std::string_view path);

// The OVER-CLAIMING key (Increment 12 review H1), for every question of the form "does another app's record claim this path": ASCII
// lower case, and EVERY non-ASCII code point collapsed to one placeholder byte (0x01), whatever it is. FAT's up-case table folds more than
// foldKeyUnicode knows (Armenian, Latin Extended Additional, fullwidth forms, ...), so two names that differ only in non-ASCII characters
// are treated as ONE name here: a claim is then never missed, and a wrong claim only means Delete keeps something. The few non-ASCII
// code points whose case partner is ASCII (U+0130 and U+0131 with 'i', U+017F with 's', U+212A with 'k') map to that letter. An invalid
// UTF-8 byte counts as one code point. Never use it for identity (two different names share a key); only for "is it claimed?".
// It also NORMALISES the spelling first (Increment 12 review round 2, M1), because a record is untrusted text: '\' counts as '/', a leading "sd:" or
// "usb:" (any case) and a leading '/' are dropped, empty and "." segments are dropped and every segment loses its trailing dots and spaces. So
// "apps/Foo/", "apps\\Foo", "./apps/Foo", "apps//Foo", "apps/Foo.", "apps/Foo ", "SD:/apps/Foo" and "/apps/Foo" all have the key of "apps/foo".
// OVER-CLAIMING COSTS: two different folder names that differ only in same-length runs of non-ASCII characters share a key, so an Install of the
// second can be refused as FolderOwned (the first app "owns" it). That is rare and fails safe (nothing is overwritten or deleted).
std::string claimKey(std::string_view path);

// topSegment is one path segment (no slashes), compared case-insensitively.
// "apps", case-insensitive (a single segment).
bool isAppsRoot(std::string_view topSegment);
bool isSystemRoot(std::string_view topSegment);
// "apps/OpenShop" itself or anything below it; a leading and trailing '/' are ignored; case-insensitive.
bool isOwnRoot(std::string_view path);
bool isJunkRoot(std::string_view topSegment); // __MACOSX

// Drops the hints extraction would never write: "/", "/apps", anything under a system root, "/apps/OpenShop" (and below)
// and "/__MACOSX". Each drop is logged. The order of the kept entries is unchanged.
std::vector<std::string> filterSubdirHint(const std::vector<std::string>& subdirectories);

} // namespace install
