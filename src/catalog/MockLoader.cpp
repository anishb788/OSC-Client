#include <SDL.h>

#include <ctime>

#include "catalog/CatalogLoader.h"
#include "catalog/MockRefresh.h"
#include "core/Log.h"

namespace {
class MockLoader : public CatalogLoader {
public:
	MockLoader(bool fail, int delayMs, bool idle = false, const LoaderOptions* opts = nullptr)
	    : fail_(fail), idle_(idle), delayMs_(delayMs), start_(SDL_GetTicks()) {
		if (opts && opts->mode == LoaderOptions::Mode::Refresh) { // start-up loads are never touched
			drop_ = parseMockRefreshKnob(opts->mockDrop);
			bump_ = parseMockRefreshKnob(opts->mockBump);
			refreshNo_ = opts->refreshNo;
		}
	}

	LoadStatus poll() override {
		if ((int)(SDL_GetTicks() - start_) < delayMs_) return {LoadStatus::State::Pending, {}}; // keep the screen's default status line
		if (fail_) return {LoadStatus::State::Failed, "Simulated failure (the fail dev option is set)."};
		if (idle_) return {LoadStatus::State::Unchanged, {}};
		return {LoadStatus::State::Done, {}, /*fromNetwork=*/true}; // the mock stands in for a network fetch
	}

	Catalog take() override {
		Catalog c; // never called on an idle loader (it reports Unchanged)
		loadMockCatalog(c);
		c.fetchedAt = (int64_t)std::time(nullptr);
		if (applyMockRefresh(c, drop_, bump_, refreshNo_))
			LOG("Mock refresh %d:%s%s%s%s", refreshNo_, drop_.active(refreshNo_) ? " dropped " : "", drop_.active(refreshNo_) ? drop_.slug.c_str() : "",
			    bump_.active(refreshNo_) ? " bumped " : "", bump_.active(refreshNo_) ? bump_.slug.c_str() : "");
		return c;
	}

private:
	bool fail_, idle_;
	int delayMs_;
	Uint32 start_;
	MockRefreshKnob drop_, bump_;
	int refreshNo_ = 0;
};
} // namespace

std::unique_ptr<CatalogLoader> makeMockLoader(bool fail, int delayMs, const LoaderOptions* opts) {
	return std::make_unique<MockLoader>(fail, delayMs, false, opts);
}
std::unique_ptr<CatalogLoader> makeIdleLoader(int delayMs) {
	return std::make_unique<MockLoader>(false, delayMs, true);
}
