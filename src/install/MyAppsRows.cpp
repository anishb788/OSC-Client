// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/MyAppsRows.h"

#include <algorithm>
#include <utility>

#include "catalog/Catalog.h" // formatSize
#include "install/ProgressText.h"
#include "install/Rules.h"        // foldKeyUnicode
#include "install/VersionLabel.h"

namespace install {

MyAppsCounts myAppsCounts(const InstalledIndex& ix) {
	MyAppsCounts c;
	for (const InstalledApp& a : ix.apps()) {
		if (a.leftover) continue;
		c.installed++;
		if (a.updatable) c.updates++;
	}
	return c;
}

MyAppsTab defaultTab(int updates) { return updates > 0 ? MyAppsTab::Updates : MyAppsTab::All; }
MyAppsTab effectiveTab(const std::optional<MyAppsTab>& chosen, int updates) { return chosen ? *chosen : defaultTab(updates); }

namespace {
struct Keyed {
	std::string key;
	MyAppsRow row;
};
} // namespace

std::vector<MyAppsRow> myAppsRows(MyAppsTab tab, const InstalledIndex& ix, const CatalogLookup& catalog) {
	std::vector<Keyed> all;
	all.reserve(ix.size());
	for (const InstalledApp& a : ix.apps()) {
		if (a.leftover) continue;
		MyAppsRow r;
		r.dir = a.dir;
		r.slug = a.slug;
		r.installed = versionLabel(a.version);
		CatalogInfo info;
		const bool inCat = !a.slug.empty() && catalog && catalog(a.slug, info);
		const std::string& fallback = a.name.empty() ? a.dir : a.name;
		r.name = shownName(inCat && !info.name.empty() ? info.name : fallback);
		if (a.slug.empty()) {
			r.kind = MyRowKind::NotInCatalog;
		} else if (a.updatable) {
			r.kind = MyRowKind::Update;
			r.available = versionLabel(a.catalogVersion);
			if (inCat && info.archiveSize) r.sizeText = formatSize(info.archiveSize);
		} else {
			r.kind = MyRowKind::UpToDate;
		}
		if (tab == MyAppsTab::Updates && r.kind != MyRowKind::Update) continue;
		Keyed k;
		k.key = foldKeyUnicode(r.name) + '\x01' + foldKeyUnicode(r.dir);
		k.row = std::move(r);
		all.push_back(std::move(k));
	}
	std::stable_sort(all.begin(), all.end(), [](const Keyed& x, const Keyed& y) {
		if (x.row.kind != y.row.kind) return x.row.kind < y.row.kind; // Update, UpToDate, NotInCatalog
		return x.key < y.key;
	});
	std::vector<MyAppsRow> out;
	out.reserve(all.size());
	for (Keyed& k : all) out.push_back(std::move(k.row));
	return out;
}

std::string tabLabel(MyAppsTab tab, const MyAppsCounts& c) {
	return tab == MyAppsTab::Updates ? "Updates (" + std::to_string(c.updates) + ")" : "All installed (" + std::to_string(c.installed) + ")";
}

std::string myAppsSubtitle(const InstalledIndex& ix, bool hasAppsDevice, Device device) {
	if (!hasAppsDevice) return "No SD card or USB drive";
	const std::string card = cardLabel(device);
	if (!ix.ready()) return "Checking your " + card + "…";
	const MyAppsCounts c = myAppsCounts(ix);
	std::string s = std::to_string(c.installed) + " installed on " + card;
	if (c.updates > 0) s += " · " + std::to_string(c.updates) + (c.updates == 1 ? " update" : " updates");
	return s;
}

std::string updateLineText(const MyAppsRow& r) {
	std::string s = (r.installed.empty() ? std::string("unknown") : r.installed) + " → " + r.available;
	if (!r.sizeText.empty()) s += " · " + r.sizeText;
	return s;
}

const char* sectionTitle(MyRowKind k) {
	switch (k) {
	case MyRowKind::Update: return "UPDATES";
	case MyRowKind::UpToDate: return "UP TO DATE";
	case MyRowKind::NotInCatalog: return "NOT IN THE OPEN SHOP CHANNEL CATALOG";
	}
	return "";
}

std::vector<size_t> pageStarts(const std::vector<MyAppsRow>& rows, float avail, bool sectionHeads) {
	std::vector<size_t> starts{0};
	float y = 0;
	bool haveSection = false;
	MyRowKind cur = MyRowKind::Update;
	for (size_t i = 0; i < rows.size(); i++) {
		const bool head = sectionHeads && (!haveSection || rows[i].kind != cur);
		const float need = (head ? (haveSection ? kSecGap : 0.0f) + headH() : 0.0f) + rowH();
		if (y + need > avail + 0.01f && y > 0) {
			starts.push_back(i);
			y = 0;
			haveSection = false;
			i--; // lay this row out again at the top of the new page
			continue;
		}
		y += need + kRowGap;
		cur = rows[i].kind;
		haveSection = true;
	}
	return starts;
}

std::vector<std::string> updateAllTargets(const std::vector<MyAppsRow>& updateRows, const JobSnapshot& snap) {
	std::vector<std::string> out;
	for (const MyAppsRow& r : updateRows) {
		if (r.kind != MyRowKind::Update || r.slug.empty()) continue;
		bool inLine = false;
		for (const JobView& v : snap.line)
			if (!v.internal && v.slug == r.slug && (v.kind == JobKind::Install || v.kind == JobKind::Update || v.kind == JobKind::Delete)) {
				inLine = true;
				break;
			}
		if (!inLine) out.push_back(r.slug);
	}
	return out;
}

bool rowDeleteInLine(const MyAppsRow& row, const JobSnapshot& snap) { return !row.dir.empty() && deleteInLine(snap, std::string(), row.dir); }

BatchPlan planUpdateAll(bool confirmed, bool deviceChanged, const std::vector<BatchEntry>& items, const std::function<BatchNow(const std::string&)>& now) {
	BatchPlan p;
	if (!confirmed) {
		p.outcome = BatchOutcome::Cancelled;
		return p;
	}
	if (deviceChanged) {
		p.outcome = BatchOutcome::DeviceChanged;
		return p;
	}
	std::vector<std::string> seen;
	for (const BatchEntry& it : items) {
		BatchStep s;
		s.slug = it.slug;
		const std::string key = foldKey(it.slug);
		if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
			s.verdict = BatchVerdict::Duplicate;
			p.steps.push_back(std::move(s));
			continue;
		}
		seen.push_back(key);
		const BatchNow n = now ? now(it.slug) : BatchNow();
		s.name = n.name.empty() ? it.slug : n.name;
		if (!n.inCatalog) s.verdict = BatchVerdict::Gone;
		else if (!n.updatable || n.leftover) s.verdict = BatchVerdict::NotUpdate;
		else if (n.inLine) s.verdict = BatchVerdict::InLine;
		else if (n.flags & ~it.shownFlags) s.verdict = BatchVerdict::FlagChanged;
		else s.verdict = BatchVerdict::Queue;
		p.steps.push_back(std::move(s));
	}
	return p;
}

std::string batchVerdictReason(BatchVerdict v) {
	switch (v) {
	case BatchVerdict::Gone: return "This app is no longer in the catalog.";
	case BatchVerdict::NotUpdate: return "It isn't an update any more.";
	case BatchVerdict::InLine: return "It is already in line.";
	case BatchVerdict::FlagChanged: return "Its details changed. Open the app to update it.";
	case BatchVerdict::Queue:
	case BatchVerdict::Duplicate: break;
	}
	return {};
}

std::string updateAllLabel(int n) { return "Update all (" + std::to_string(n) + ")"; }

namespace {
constexpr size_t kMaxListed = 5;

std::string nameOf(const std::string& n) {
	std::string s = shownName(n);
	if (s.size() > 28) {
		size_t cut = 25;
		while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;
		s = s.substr(0, cut) + "...";
	}
	return s;
}
} // namespace

ConfirmText updateAllConfirmText(int total, const std::vector<FlaggedApp>& flagged, Device device, Console console) {
	ConfirmText t;
	t.title = total == 1 ? "Update 1 app?" : "Update " + std::to_string(total) + " apps?";
	t.footnote = installsToLine(device);
	bool nand = false, dep = false, con = false;
	std::string list;
	const size_t n = std::min(flagged.size(), kMaxListed);
	for (size_t i = 0; i < flagged.size(); i++) {
		const FlaggedApp& f = flagged[i];
		nand = nand || (f.flags & kFlagNand);
		dep = dep || (f.flags & kFlagDeprecated);
		con = con || (f.flags & kFlagConsole);
		if (i >= n) continue;
		std::string tags;
		for (const auto& [bit, text] : {std::pair<uint32_t, const char*>{kFlagNand, "changes system memory"}, {kFlagDeprecated, "deprecated"}, {kFlagConsole, "not made for this console"}})
			if (f.flags & bit) tags += (tags.empty() ? "" : ", ") + std::string(text);
		list += (i ? "\n" : "") + nameOf(f.name) + " · " + tags;
	}
	if (flagged.size() > n) list += "\nand " + std::to_string(flagged.size() - n) + " more";
	// "Update anyway" is the batch's button when an app in it is not made for this console, like the single dialog's.
	t.confirmLabel = con ? "Update anyway" : "Update all";
	const bool one = flagged.size() == 1;
	// A one-app batch is "This app needs ...", not "One of them" (review 2026-12-05 L3); a batch where every app is flagged says "All N".
	std::string lead;
	if (total == 1 && one) lead = "This app needs";
	else if (one) lead = "One of them needs";
	else if ((int)flagged.size() == total) lead = "All " + std::to_string(total) + " need";
	else lead = std::to_string(flagged.size()) + " of them need";
	t.message = lead + " your OK first:\n" + list;
	if (nand)
		t.warning = one ? "This app can change your console's system memory. Using it incorrectly can make your Wii stop working."
		                : "These apps can change your console's system memory. Using them incorrectly can make your Wii stop working.";
	if (dep) t.message += std::string("\n\n") + (one ? "A deprecated app may be out of date or no longer work." : "Deprecated apps may be out of date or no longer work.");
	if (con)
		t.message += std::string("\n\n") + (one ? "This app isn't made for your " : "Apps that aren't made for your ") + consoleName(console) +
		             (one ? ". It may not start, or may not work properly." : " may not start, or may not work properly.");
	return t;
}

std::string updateAllFailureTitle(size_t n) { return n == 1 ? "Couldn't queue 1 update" : "Couldn't queue " + std::to_string(n) + " updates"; }

std::string updateAllFailureText(const std::vector<UpdateFailure>& failures) {
	if (failures.empty()) return {};
	bool same = true;
	for (const UpdateFailure& f : failures) same = same && f.reason == failures[0].reason;
	std::string s;
	const size_t n = std::min(failures.size(), kMaxListed);
	if (same) {
		s = failures[0].reason + "\n\n";
		if (failures.size() == 1) return s + nameOf(failures[0].name) + " wasn't queued.";
		for (size_t i = 0; i < n; i++) s += (i ? ", " : "") + nameOf(failures[i].name);
		if (failures.size() > n) s += " and " + std::to_string(failures.size() - n) + " more";
		return s + " weren't queued.";
	}
	for (size_t i = 0; i < n; i++) s += (i ? "\n" : "") + nameOf(failures[i].name) + ": " + failures[i].reason;
	if (failures.size() > n) s += "\nand " + std::to_string(failures.size() - n) + " more.";
	return s;
}

} // namespace install
