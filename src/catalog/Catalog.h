#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "catalog/InstallLimits.h"
#include "core/Console.h"
#include "core/I18n.h"
#include "core/NameRules.h"

enum class PackageType { Unknown, Dol, Elf };

// Why an entry can't be installed (AppEntry::installRefusal). Order is the order the rules are checked.
enum class InstallRefusal {
	None,
	NoArchiveUrl,    // blank, or not an allowed OSC archive URL
	BadMd5,          // not 32 hex digits
	UnknownPackage,  // package type is neither dol nor elf
	BadArchiveSize,  // 0, or 4 GiB or more
	ArchiveTooLarge, // above kMaxArchiveBytes
	BadInstallSize,  // uncompressed size 0
	InstallTooLarge, // uncompressed size above kMaxInstallBytes
	NoAppDir,        // no subdirectory under /apps/
};

// Fields are declared in the order MockCatalog.cpp initialises them (C++20 designated initialisers must follow
// declaration order). Add new fields with a default value, never reorder.
struct AppEntry {
	std::string slug, name, author, category;
	std::string shortDesc, longDesc, version;
	std::vector<std::string> authors, contributors; // `author` stays the display string
	std::string iconUrl;
	std::string archiveUrl, archiveMd5;
	std::string binaryUrl, binaryMd5;
	std::string metaUrl;
	uint64_t iconSize = 0, archiveSize = 0, binarySize = 0, uncompressedSize = 0;
	uint32_t downloads = 0;
	int64_t releaseDate = 0; // unix seconds
	PackageType packageType = PackageType::Unknown;
	std::vector<std::string> peripherals, platforms, flags, subdirectories;

	// Derived by Catalog::finalize(): case-folded search fields (foldCase). Do not fill these by hand.
	// The `{}` initialisers keep -Wmissing-field-initializers quiet for generated aggregate initialisation.
	std::string nameL{}, slugL{}, authorL{}, descL{}; // descL = shortDesc + " " + longDesc

	bool hasFlag(std::string_view f) const;
	// The only gate for installing (M3 must check it). First failing rule wins; None means installable. An empty MD5
	// means "refuse", never "skip the check"; the MD5 detects corruption only.
	InstallRefusal installRefusal() const;
	bool installable() const { return installRefusal() == InstallRefusal::None; }
};

struct Category {
	std::string name, display;
	std::string singular, plural;
};

// The name a screen shows for a category, in the current language.
std::string categoryTitle(const Category& c);

enum class SortMode { Popular, Newest, Name, Relevance };

// What browsing leaves out (M4 Increment 27, the two Catalog settings). It hides apps from browsing only (Home's featured card and counts, lists and
// Search); find() and `apps` always hold everything, so My apps, Downloads, installs and an open Detail page are unaffected. The default hides nothing.
struct BrowseFilter {
	bool showDeprecated = true;      // false: apps with the DEPRECATED flag are left out
	bool showUnsupported = true;     // false: apps consolerules::unsupported() on `console` are left out
	Console console = Console::Wii;  // the console OpenShop runs on (platform::console())

	bool shows(const AppEntry& a) const;
	bool operator==(const BrowseFilter&) const = default;
};

class Catalog {
public:
	std::vector<Category> categories;
	std::vector<AppEntry> apps;
	std::string featuredSlug;
	// When this catalog was fetched (unix seconds, 0 = unknown). Mock: when the mock catalog was built; a catalog read
	// from the SD cache carries the cache's fetch time. Shown by the "Couldn't refresh" message and the offline chip.
	int64_t fetchedAt = 0;
	// True when the network was not used because it failed (stale cache fallback) or was switched off (`offline` dev
	// option): Home then says "Offline: catalog from <date>". A fresh cache read at startup is not offline.
	bool offline = false;

	// Must be called once after `apps`, `categories` and `featuredSlug` are filled (loadMockCatalog and the API
	// parser both do). It sanitizes every text field (see sanitizeText), computes the lowercase search fields, the
	// slug index, per-category counts and the featured app. Mutating `apps` afterwards requires calling it again.
	void finalize();

	// Changes what browsing shows and recounts; a no-op for the filter already set. Screens that keep a list of apps compare viewGeneration() and
	// ask again; the entries themselves are not touched, so pointers to them stay valid.
	void setFilter(const BrowseFilter& f);
	const BrowseFilter& filter() const { return filter_; }
	uint32_t viewGeneration() const { return viewGeneration_; }
	// For the catalog that is about to replace `previous`: moves this one's generation past it, so a screen that kept a number from the old
	// catalog never mistakes the new one for it.
	void followView(const Catalog& previous) { viewGeneration_ = previous.viewGeneration_ + 1; }

	const AppEntry* find(std::string_view slug) const; // never filtered
	// featured(), inCategory(), count() and search() are browsing views: they leave out what filter() hides.
	const AppEntry* featured() const; // the shop's featured app, or the newest visible one when that is missing or hidden
	const Category* category(std::string_view name) const;
	std::string categoryDisplay(std::string_view name) const;

	// Empty category = all apps.
	std::vector<const AppEntry*> inCategory(std::string_view category) const;
	int count(std::string_view category) const;
	static void sort(std::vector<const AppEntry*>& list, SortMode mode);

	// Every query word must match the name, author, slug or description (words of 4+ letters also match a name as a
	// loose subsequence, ranked below real substring hits). Results are ordered by relevance (name matches first),
	// then popularity. Does not allocate per app. Relevance order only exists as search()'s output: sort() with
	// SortMode::Relevance is a no-op, so callers that re-sort must keep the original list as their base.
	std::vector<const AppEntry*> search(std::string_view query) const;

private:
	void rebuildViews(); // categoryCounts, visibleCount and featuredIdx, from apps, slugIndex and filter_

	BrowseFilter filter_;
	uint32_t viewGeneration_ = 0;
	int visibleCount = 0;
	// Derived by finalize(). Indices into `apps`, so Catalog stays safely copyable and movable.
	std::map<std::string, size_t, std::less<>> slugIndex;
	std::map<std::string, int, std::less<>> categoryCounts;
	size_t featuredIdx = static_cast<size_t>(-1);
};

void loadMockCatalog(Catalog& c);

// Text hygiene for catalog strings (used by Catalog::finalize, the one place text is sanitized):
// "\r\n" becomes "\n", tabs become spaces, other control characters (including a lone "\r" and DEL) are dropped,
// UTF-8 bytes are left alone. singleLine also turns every "\n" into a space (name, author, short description,
// version, URLs...), so those fields never contain a line break.
std::string sanitizeText(std::string_view s, bool singleLine);

// Lower case for Search and the name sort: ASCII, Latin-1 and Latin Extended-A letters (UTF-8); every other byte is left alone.
std::string foldCase(std::string_view s);

// True for "http://" or "https://" (any case) followed by at least one character, with no space or control character.
bool isHttpUrl(std::string_view url);

// Display helpers. formatSize, formatDate, formatDateTime and formatCount are core/I18n.h's (M4 16), included here for the screens.
std::string peripheralName(std::string_view id);
std::string platformName(std::string_view id);
