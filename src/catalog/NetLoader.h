#pragma once
// The live catalog loader (Increment 9): one Catalog-class worker job that fetches /information, /contents and
// /featured-app, parses them and hands the finished Catalog to the main thread. Kept apart from CatalogLoader.cpp
// (which also pulls in the mock and DevOptions) so the host tests can link just this file with the worker.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "catalog/CatalogCache.h"
#include "catalog/CatalogLoader.h"
#include "core/FileUtil.h"

namespace net { class Worker; class Job; }

struct NetLoaderConfig {
	// Without a trailing slash: "<baseUrl>/information", "/contents" and "/featured-app" are requested.
	std::string baseUrl;
	// Per request, wall clock (a server that drips bytes defeats the idle timer).
	int totalTimeoutMs = 60000;

	// The SD cache (Increment 10). Empty cacheDir = no cache at all: always fetch, nothing is written. The job reads
	// and writes the cache on the worker thread (see CatalogCache.h); the flags feed catcache::decideSource.
	std::string cacheDir;
	bool refreshMode = false; // a user Refresh: always fetch, never fall back to the stale cache
	bool offline = false;     // cache only, no network at all
	bool ignoreTtl = false;   // startup with `--refresh`: fetch even when the cache is fresh (a stale fallback is allowed)
	int ttlSec = catcache::kTtlSec;
	std::string appVersion;   // "" = OPENSHOP_VERSION; a cache written by another version is stale, not fresh
	std::function<int64_t()> now; // unix seconds; null = the system clock. Injected by the host tests.
	FileOps fileOps;              // filesystem calls of the cache writes; tests inject failures
};

// Submits the job on construction. A null or not-running worker, or a submit that returns 0, gives a loader that
// reports Failed("Couldn't start the network worker.") on its first poll instead of waiting forever. The destructor
// cancels the job (it does not wait for it: the job only touches state it shares with the loader, so a late finish is
// harmless).
std::unique_ptr<CatalogLoader> makeNetworkLoader(net::Worker* worker, const NetLoaderConfig& cfg);

// Replaces the /contents body in the existing SD cache (cfg.cacheDir) by `contentsBody`, keeping the cache's fetch time, app version, /information
// and /featured-app bodies, so the cache does not look any fresher than it was (M3 Increment 13, user decision 2026-12-03: an install job found the
// shop's data for one app newer than the cache's). Does nothing (false) when there is no cache directory, no usable cache, or the write fails (the
// old cache stays). Blocking SD I/O of about the cache's size: call it ONLY on the net worker thread (inside a job step), which is where every cache
// read and write runs (CatalogCache.h); it finishes an unfinished slice-wise write first, like a loader does.
// The body is taken by value so a caller can move it in (it goes into the cache's bodies without another copy).
bool replaceCachedContents(const NetLoaderConfig& cfg, std::string contentsBody);

// A net-worker job that runs replaceCachedContents (one step, Done at once): how a thread other than the net worker's (the install worker) has the
// cache updated, without touching the cache itself. Submit it with net::Worker::submit; it is fire-and-forget (a worker that stops drops it unrun).
std::unique_ptr<net::Job> makeReplaceContentsJob(const NetLoaderConfig& cfg, std::string contentsBody);

// Reports Failed(text) on the first poll.
std::unique_ptr<CatalogLoader> makeFailedLoader(const std::string& text);
