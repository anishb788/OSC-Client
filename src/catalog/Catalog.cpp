#include "catalog/Catalog.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "catalog/OscApi.h"
#include "install/Rules.h"
#include "gfx/GlyphText.h"

namespace {
// Latin-1 and Latin Extended-A letters (U+00C0..U+017F, but not the signs × and ÷) as UTF-8: the two-byte sequence starting at s[i].
bool latinLetterAt(std::string_view s, size_t i) {
	const unsigned char a = (unsigned char)s[i];
	if (a < 0xC3 || a > 0xC5 || i + 1 >= s.size()) return false;
	const unsigned char b = (unsigned char)s[i + 1];
	return (b & 0xC0) == 0x80 && !(a == 0xC3 && (b == 0x97 || b == 0xB7));
}

// The length of the punctuation character that starts at s[i] and separates words although it is not ASCII: × ÷, U+00A0..U+00BF (signs and
// « » and the like) and U+2000..U+206F (curly quotes, dashes, spaces). 0 = none: every other byte >= 0x80 is part of a word, whatever the script.
size_t separatorAt(std::string_view s, size_t i) {
	const auto byte = [&](size_t n) { return i + n < s.size() ? (unsigned char)s[i + n] : 0u; };
	if (byte(0) == 0xC3) return byte(1) == 0x97 || byte(1) == 0xB7 ? 2 : 0;
	if (byte(0) == 0xC2) return byte(1) >= 0xA0 && byte(1) <= 0xBF ? 2 : 0;
	if (byte(0) != 0xE2) return 0;
	if (byte(1) == 0x80) return byte(2) >= 0x80 ? 3 : 0;
	return byte(1) == 0x81 && byte(2) >= 0x80 && byte(2) <= 0xAF ? 3 : 0;
}

// The words of a query (already folded): runs of letters, digits, ' . - + and any non-ASCII character that separatorAt does not name.
std::vector<std::string> words(std::string_view q) {
	std::vector<std::string> out;
	std::string cur;
	for (size_t i = 0; i < q.size(); i++) {
		const char c = q[i];
		const size_t sep = separatorAt(q, i);
		if (!sep && ((unsigned char)c >= 0x80 || std::isalnum((unsigned char)c) || c == '\'' || c == '.' || c == '-' || c == '+')) {
			cur += c;
			continue;
		}
		if (!cur.empty()) {
			out.push_back(std::move(cur));
			cur.clear();
		}
		if (sep) i += sep - 1;
	}
	if (!cur.empty()) out.push_back(std::move(cur));
	return out;
}

bool startsWordAt(const std::string& hay, size_t pos) {
	if (pos == 0) return true;
	const unsigned char prev = (unsigned char)hay[pos - 1];
	if (prev < 0x80) return !std::isalnum(prev);
	return (pos >= 2 && separatorAt(hay, pos - 2) == 2) || (pos >= 3 && separatorAt(hay, pos - 3) == 3);
}

// Letters of `needle` appear in order in `hay` (e.g. "usbgx" in "usb loader gx").
bool subsequence(std::string_view needle, std::string_view hay) {
	size_t i = 0;
	for (char c : hay) if (i < needle.size() && c == needle[i]) i++;
	return i == needle.size();
}

// Fuzzy (subsequence) matching only for words this long: 3-letter words match almost every long name.
constexpr size_t kMinFuzzy = 4;

// `w` is already lowercase; the app's search fields were lowercased once by finalize().
int scoreWord(const std::string& w, const AppEntry& a) {
	int best = 0;
	const std::string& name = a.nameL;
	if (name == w) best = 100;
	size_t p = name.find(w);
	if (p != std::string::npos) best = std::max(best, startsWordAt(name, p) ? (p == 0 ? 80 : 60) : 40);
	if (a.slugL.find(w) != std::string::npos) best = std::max(best, 35);
	if (a.authorL.find(w) != std::string::npos) best = std::max(best, 30);
	if (w.size() >= 2 && a.descL.find(w) != std::string::npos) best = std::max(best, 10);
	// Fuzzy hits rank below every real substring hit.
	if (best == 0 && w.size() >= kMinFuzzy && subsequence(w, name)) best = 5;
	return best;
}
} // namespace

std::string foldCase(std::string_view s) {
	std::string out;
	out.reserve(s.size());
	for (size_t i = 0; i < s.size(); i++) {
		const unsigned char a = (unsigned char)s[i];
		if (a < 0x80) {
			out += (char)std::tolower(a);
			continue;
		}
		if (!latinLetterAt(s, i)) {
			out += s[i];
			continue;
		}
		unsigned cp = (unsigned)(a & 0x1F) << 6 | ((unsigned char)s[i + 1] & 0x3F);
		if (cp <= 0xDE) cp += 0x20;                        // À..Þ (× never gets here)
		else if (cp == 0x130) cp = 'i';                    // İ
		else if (cp >= 0x100 && cp <= 0x137) cp |= 1;      // pairs: capital even, small odd
		else if (cp >= 0x139 && cp <= 0x148) cp += cp & 1; // capital odd
		else if (cp >= 0x14A && cp <= 0x177) cp |= 1;
		else if (cp == 0x178) cp = 0xFF;                   // Ÿ
		else if (cp >= 0x179 && cp <= 0x17E) cp += cp & 1;
		else if (cp == 0x17F) cp = 's';                    // long s
		if (cp < 0x80) out += (char)cp;
		else out += (char)(0xC0 | cp >> 6), out += (char)(0x80 | (cp & 0x3F));
		i++;
	}
	return out;
}

bool AppEntry::hasFlag(std::string_view f) const {
	return std::find(flags.begin(), flags.end(), f) != flags.end();
}

bool BrowseFilter::shows(const AppEntry& a) const {
	if (!showDeprecated && a.hasFlag("DEPRECATED")) return false;
	return showUnsupported || !consolerules::unsupported(a.platforms, console);
}

std::string sanitizeText(std::string_view s, bool singleLine) {
	std::string out;
	out.reserve(s.size());
	for (char ch : s) {
		unsigned char c = (unsigned char)ch;
		if (c == '\r') continue; // "\r\n" keeps its "\n"; a lone "\r" is dropped
		if (c == '\n') out += singleLine ? ' ' : '\n';
		else if (c == '\t') out += ' ';
		else if (c < 0x20 || c == 0x7F) continue;
		else out += (char)c;
	}
	return glyphtext::stripReserved(out); // after the controls are gone: what they separated can't become a button's mark
}

InstallRefusal AppEntry::installRefusal() const {
	if (!oscapi::isAllowedDownloadUrl(archiveUrl)) return InstallRefusal::NoArchiveUrl;
	// The URL must be this entry's own: its slug segment is the entry's slug (rebuildArchiveUrl guarantees it at parse
	// time; this keeps a hand-built or mutated entry honest too).
	const std::string ownPrefix = std::string(oscapi::kContentsUrl) + "/" + slug + "/";
	if (archiveUrl.compare(0, ownPrefix.size(), ownPrefix) != 0) return InstallRefusal::NoArchiveUrl;
	if (archiveMd5.size() != 32 ||
	    !std::all_of(archiveMd5.begin(), archiveMd5.end(), [](char c) { return std::isxdigit((unsigned char)c) != 0; }))
		return InstallRefusal::BadMd5;
	if (packageType != PackageType::Dol && packageType != PackageType::Elf) return InstallRefusal::UnknownPackage;
	// Increment 9's "Can't be installed" text should present a size >= 4 GiB as "too large", not as a bad size.
	if (archiveSize == 0 || archiveSize > kFat32MaxFile) return InstallRefusal::BadArchiveSize;
	if (archiveSize > kMaxArchiveBytes) return InstallRefusal::ArchiveTooLarge;
	if (uncompressedSize == 0) return InstallRefusal::BadInstallSize;
	if (uncompressedSize > kMaxInstallBytes) return InstallRefusal::InstallTooLarge;
	// Hints extraction would never write ("/apps", system roots, OpenShop's own folder, junk) do not count as an app dir.
	const std::vector<std::string> hints = install::filterSubdirHint(subdirectories);
	bool appDir = std::any_of(hints.begin(), hints.end(),
	                          [](const std::string& d) { return d.size() > 6 && d.compare(0, 6, "/apps/") == 0; });
	return appDir ? InstallRefusal::None : InstallRefusal::NoAppDir;
}

bool isHttpUrl(std::string_view url) {
	size_t pre = 0;
	auto starts = [&](std::string_view p) {
		if (url.size() <= p.size()) return false;
		for (size_t i = 0; i < p.size(); i++) {
			if (std::tolower((unsigned char)url[i]) != p[i]) return false;
		}
		pre = p.size();
		return true;
	};
	if (!starts("http://") && !starts("https://")) return false;
	for (char ch : url.substr(pre)) {
		if ((unsigned char)ch <= 0x20 || ch == 0x7F) return false;
	}
	return true;
}

void Catalog::finalize() {
	auto one = [](std::string& s) { s = sanitizeText(s, true); };
	auto many = [&](std::vector<std::string>& v) { for (auto& s : v) one(s); };
	for (auto& c : categories) { one(c.name); one(c.display); one(c.singular); one(c.plural); }
	for (auto& a : apps) {
		one(a.slug); one(a.name); one(a.author); one(a.category); one(a.shortDesc); one(a.version);
		a.longDesc = sanitizeText(a.longDesc, false);
		many(a.authors); many(a.contributors);
		one(a.iconUrl); one(a.archiveUrl); one(a.archiveMd5); one(a.binaryUrl); one(a.binaryMd5); one(a.metaUrl);
		many(a.peripherals); many(a.platforms); many(a.flags); many(a.subdirectories);
		a.nameL = foldCase(a.name);
		a.slugL = foldCase(a.slug);
		a.authorL = foldCase(a.author);
		a.descL = foldCase(a.shortDesc) + " " + foldCase(a.longDesc);
	}
	one(featuredSlug);

	slugIndex.clear();
	for (size_t i = 0; i < apps.size(); i++) slugIndex.emplace(apps[i].slug, i); // first duplicate wins
	rebuildViews();
}

void Catalog::setFilter(const BrowseFilter& f) {
	if (f == filter_) return;
	filter_ = f;
	viewGeneration_++;
	rebuildViews();
}

void Catalog::rebuildViews() {
	categoryCounts.clear();
	visibleCount = 0;
	featuredIdx = (size_t)-1;
	size_t newest = (size_t)-1;
	for (size_t i = 0; i < apps.size(); i++) {
		if (!filter_.shows(apps[i])) continue;
		categoryCounts[apps[i].category]++;
		visibleCount++;
		if (newest == (size_t)-1 || apps[i].releaseDate > apps[newest].releaseDate) newest = i;
	}
	auto it = slugIndex.find(featuredSlug);
	// Fall back to the newest visible app by releaseDate.
	featuredIdx = it != slugIndex.end() && filter_.shows(apps[it->second]) ? it->second : newest;
}

const AppEntry* Catalog::find(std::string_view slug) const {
	auto it = slugIndex.find(slug);
	return it == slugIndex.end() ? nullptr : &apps[it->second];
}

const AppEntry* Catalog::featured() const {
	return featuredIdx < apps.size() ? &apps[featuredIdx] : nullptr;
}

const Category* Catalog::category(std::string_view name) const {
	for (auto& c : categories) if (c.name == name) return &c;
	return nullptr;
}

std::string categoryTitle(const Category& c) {
	// The five the app knows by name (OscApi's table, the mock catalog) come from the string table; a name the shop words itself is shown as sent.
	static constexpr struct { const char *name, *english, *key; } kOurs[] = {
		{"demos", "Demos", "category.demos"}, {"emulators", "Emulators", "category.emulators"}, {"games", "Games", "category.games"},
		{"media", "Media", "category.media"}, {"utilities", "Utilities", "category.utilities"}};
	for (const auto& k : kOurs)
		if (c.name == k.name && c.display == k.english) return std::string(tr(k.key));
	return c.display;
}

std::string Catalog::categoryDisplay(std::string_view name) const {
	const Category* c = category(name);
	return c ? categoryTitle(*c) : std::string(name);
}

std::vector<const AppEntry*> Catalog::inCategory(std::string_view cat) const {
	std::vector<const AppEntry*> out;
	for (auto& a : apps) if ((cat.empty() || a.category == cat) && filter_.shows(a)) out.push_back(&a);
	return out;
}

int Catalog::count(std::string_view cat) const {
	if (cat.empty()) return visibleCount;
	auto it = categoryCounts.find(cat);
	return it == categoryCounts.end() ? 0 : it->second;
}

void Catalog::sort(std::vector<const AppEntry*>& list, SortMode mode) {
	switch (mode) {
	case SortMode::Popular:
		std::stable_sort(list.begin(), list.end(), [](auto* a, auto* b) { return a->downloads > b->downloads; });
		break;
	case SortMode::Newest:
		std::stable_sort(list.begin(), list.end(), [](auto* a, auto* b) { return a->releaseDate > b->releaseDate; });
		break;
	case SortMode::Name:
		std::stable_sort(list.begin(), list.end(), [](auto* a, auto* b) { return a->nameL < b->nameL; });
		break;
	case SortMode::Relevance:
		break; // relevance order only exists as search() output; callers keep that list as their base
	}
}

std::vector<const AppEntry*> Catalog::search(std::string_view query) const {
	std::vector<std::string> ws = words(foldCase(query));
	std::vector<std::pair<int, const AppEntry*>> scored;
	if (ws.empty()) return {};

	for (auto& a : apps) {
		if (!filter_.shows(a)) continue;
		int total = 0;
		for (auto& w : ws) {
			int s = scoreWord(w, a);
			if (s == 0) { total = 0; break; }
			total += s;
		}
		if (total > 0) scored.emplace_back(total, &a);
	}
	std::stable_sort(scored.begin(), scored.end(), [](auto& x, auto& y) {
		if (x.first != y.first) return x.first > y.first;
		return x.second->downloads > y.second->downloads;
	});
	std::vector<const AppEntry*> out;
	for (auto& [s, a] : scored) out.push_back(a);
	return out;
}

std::string peripheralName(std::string_view id) {
	static constexpr std::pair<std::string_view, std::string_view> names[] = {
		{"wii_remote", "peripheral.wii_remote"}, {"nunchuk", "peripheral.nunchuk"}, {"classic_controller", "peripheral.classic_controller"},
		{"gamecube_controller", "peripheral.gamecube_controller"}, {"usb_keyboard", "peripheral.usb_keyboard"},
		{"wii_zapper", "peripheral.wii_zapper"}, {"sdhc", "peripheral.sdhc"},
	};
	for (auto& [k, v] : names) if (k == id) return std::string(tr(v));
	return std::string(id);
}

std::string platformName(std::string_view id) {
	if (id == "wii") return std::string(tr("console.wii"));
	if (id == "vwii") return std::string(tr("console.vwii"));
	if (id == "wii_mini") return std::string(tr("console.wii_mini"));
	return std::string(id);
}
