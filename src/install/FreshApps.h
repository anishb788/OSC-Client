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

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace install {

struct FreshApp {
	std::string slug, version;
	std::string archiveUrl, archiveMd5; // rebuilt and allowlisted by the catalog parser (and checked again by the job)
	uint64_t archiveSize = 0, uncompressedSize = 0;
};

class FreshBox {
public:
	FreshBox() : m_(SDL_CreateMutex()) {}
	~FreshBox() {
		if (m_) SDL_DestroyMutex(m_);
	}
	FreshBox(const FreshBox&) = delete;
	FreshBox& operator=(const FreshBox&) = delete;
	void put(FreshApp a) {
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
	std::vector<FreshApp> items_;
};

} // namespace install
