// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// install::FreshBox (M3 Increment 13, user decision 2026-12-03): what an install job learned about an app from the shop's CURRENT catalog when the
// download did not match the catalog it was queued from (a stale checksum or size). The job pushes the new download facts here (any thread); App
// takes them once per frame on the main thread and applies them to the entry it holds (App::applyFreshApps), so the UI and later installs use them
// until the next full catalog load replaces the catalog.
// Only the download facts are refreshed (url, md5, archive and uncompressed size, version); flags, subdirectories, packageType and text fields keep
// what the catalog held (the undeclared-folder check still runs at install time; the flag confirmation used the old flags).
// Plain values only (the Jobs rule: nothing here points into the catalog). Mutex-protected, SDL_mutex like the other mailboxes.
#include <SDL_mutex.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "catalog/Catalog.h"

namespace install {

struct FreshApp {
	std::string slug, version;
	std::string archiveUrl, archiveMd5; // rebuilt and allowlisted by the catalog parser (and checked again by the job)
	uint64_t archiveSize = 0, uncompressedSize = 0;
	// The catalog generation (App::catalogGeneration()) that was current when the job stored these facts (FreshBox::put stamps it).
	uint32_t generation = 0;
};

// Increment 13b: what App does with a fact it takes out of the box. Facts are applied BY SLUG to whatever catalog is current (never to a held entry), and
// only when that catalog is the one the job fetched them against. A Refresh that installed a newer catalog in between (a network fetch, at least as
// current as the answer the job got) wins: the stale fact is dropped, not applied over fresher data. A fact the catalog already agrees with is a no-op.
enum class FreshDecision { Apply, DropReplaced, DropMissing, AlreadyCurrent };
inline FreshDecision decideFresh(uint32_t factGeneration, uint32_t currentGeneration, bool slugInCatalog, bool sameFacts) {
	if (factGeneration != currentGeneration) return FreshDecision::DropReplaced;
	if (!slugInCatalog) return FreshDecision::DropMissing;
	return sameFacts ? FreshDecision::AlreadyCurrent : FreshDecision::Apply;
}

// What App::pollFreshApps does with ONE fact, as a pure function over the catalog that is current now (host-tested in refresh_test): find the entry BY SLUG
// (nothing is kept past this call, a Refresh replaces the vector), decide, and patch the download facts (and the version, which App must then re-match
// the index for: `versionChanged`). `before*` are the values the entry held, for the log line.
//
// One-frame stale-data windows that remain, all accepted: the facts and the Refresh meet on the main thread only, in this order within a frame (App::run polls
// the box right after the catalog install is handled), so there is no race, but a fact CAN still describe an older catalog than the entry it lands on:
//   A. a job stored its fact (generation N) in the frame a Refresh was accepted (generation N+1): it is dropped, and the new catalog's own (fresher) numbers stay;
//   B. a job that fetched just before the swap but stored just after it is stamped N+1 and applied: it is the shop's data as of that fetch, which can be a
//      moment older than what the new catalog says for that app (a later Refresh or the next install's own fetch corrects it);
//   C. a fact for an app the Refresh dropped is dropped (DropMissing), a fact equal to the entry is a no-op.
// A dropped or late fact costs at most one more stale-checksum round trip the next time that app is installed, and the install's own refresh heals it.
struct FreshApplied {
	FreshDecision decision = FreshDecision::DropMissing;
	bool versionChanged = false;
	std::string beforeMd5;
	uint64_t beforeSize = 0;
};
inline FreshApplied applyFreshApp(Catalog& cat, const FreshApp& f, uint32_t currentGeneration) {
	FreshApplied r;
	AppEntry* a = nullptr;
	for (AppEntry& e : cat.apps)
		if (e.slug == f.slug) {
			a = &e;
			break;
		}
	const bool same = a && a->archiveUrl == f.archiveUrl && a->archiveMd5 == f.archiveMd5 && a->archiveSize == f.archiveSize &&
	                  a->uncompressedSize == f.uncompressedSize && (f.version.empty() || a->version == f.version);
	r.decision = decideFresh(f.generation, currentGeneration, a != nullptr, same);
	if (r.decision != FreshDecision::Apply) return r;
	r.beforeMd5 = a->archiveMd5;
	r.beforeSize = a->archiveSize;
	r.versionChanged = !f.version.empty() && a->version != f.version;
	a->archiveUrl = f.archiveUrl;
	a->archiveMd5 = f.archiveMd5;
	a->archiveSize = f.archiveSize;
	a->uncompressedSize = f.uncompressedSize;
	if (r.versionChanged) a->version = f.version;
	return r;
}

class FreshBox {
public:
	FreshBox() : m_(SDL_CreateMutex()) {}
	~FreshBox() {
		if (m_) SDL_DestroyMutex(m_);
	}
	FreshBox(const FreshBox&) = delete;
	FreshBox& operator=(const FreshBox&) = delete;
	// App calls this (main thread) with the new generation each time a catalog install is accepted.
	void setGeneration(uint32_t g) { gen_.store(g, std::memory_order_release); }
	uint32_t generation() const { return gen_.load(std::memory_order_acquire); }
	void put(FreshApp a) {
		a.generation = gen_.load(std::memory_order_acquire);
		SDL_LockMutex(m_);
		for (FreshApp& o : items_)
			if (o.slug == a.slug) {
				o = std::move(a); // the newest answer for an app wins
				SDL_UnlockMutex(m_);
				return;
			}
		items_.push_back(std::move(a));
		SDL_UnlockMutex(m_);
	}
	// Moves everything out (empty when nothing arrived).
	std::vector<FreshApp> take() {
		SDL_LockMutex(m_);
		std::vector<FreshApp> v;
		v.swap(items_);
		SDL_UnlockMutex(m_);
		return v;
	}

private:
	SDL_mutex* m_;
	std::atomic<uint32_t> gen_{0};
	std::vector<FreshApp> items_;
};

} // namespace install
