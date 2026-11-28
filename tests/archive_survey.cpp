// SPDX-License-Identifier: GPL-3.0-or-later
// PC dev tool (M3 Increment 8a), built by `make test` but NOT run (it needs the network), like httpget.
//
// Downloads the live archives of a catalog through M2's client (net::Worker, PosixTransport, FileSink; plain http, one
// Background job at a time) into a scratch dir and runs install::ZipExtract::open on each one in VALIDATE-ONLY mode (open() never
// writes a byte; begin() is not called). Prints one line per app and a summary: root-level files, __MACOSX, undeclared folders,
// backslash names, bzip2 or other methods, case collisions, entry counts, declared totals against the catalog's uncompressed_size,
// and the apps that would be refused (and why).
//
//   archive_survey <contents.json> <scratchDir> [--max-bytes N] [--limit N] [--slug S]... [--keep] [--no-md5]
// contents.json should be a LIVE /contents body (curl http://hbb1.oscwii.org/api/contents > contents.json): the snapshot in
// tests/fixtures/contents.json has the shop's entries of the day it was taken, and its archive sizes and MD5s are stale (the shop
// has re-uploaded archives since), so with the snapshot pass --no-md5 or every changed archive is reported as a mismatch.
// <scratchDir> must not exist yet or be an EMPTY directory (the tool refuses anything else, so it can never delete a file it did not
// create): each archive is downloaded there and deleted again (unless --keep). Apps are surveyed smallest archive first;
// --max-bytes skips bigger archives, --limit stops after N archives. The catalog's MD5 is checked unless --no-md5 (a mismatch is
// reported and the archive is still surveyed: this tool measures the shop's data, it is not an install).
// The checksum detects corruption and truncation, not tampering (archives come over plain http).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

#include "catalog/OscApi.h"
#include "install/Md5Sink.h"
#include "install/Rules.h"
#include "install/ZipExtract.h"
#include "net/HttpPosix.h"
#include "net/Worker.h"
#include "third_party/md5/md5.h"

using namespace net;

static int64_t nowMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static bool slurpFile(const std::string& path, std::string& out) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return false;
	std::ostringstream ss;
	ss << f.rdbuf();
	out = ss.str();
	return true;
}

static std::string md5OfFile(const std::string& path) {
	std::FILE* f = std::fopen(path.c_str(), "rb");
	if (!f) return "";
	MD5_CTX c;
	MD5_Init(&c);
	char b[65536];
	size_t n;
	while ((n = std::fread(b, 1, sizeof b, f)) > 0) MD5_Update(&c, b, n);
	std::fclose(f);
	unsigned char d[16];
	MD5_Final(d, &c);
	return install::md5Hex(d);
}

struct Tally {
	size_t surveyed = 0, ok = 0, refused = 0, downloadFailed = 0, md5Mismatch = 0;
	size_t withRootFiles = 0, withMacosx = 0, withUndeclared = 0, withOtherFolders = 0, multiAppDir = 0;
	std::map<std::string, std::vector<std::string>> refusedBy; // "<ZipError>: <detail class>" -> slugs
	std::vector<std::string> undeclaredApps, rootFileApps, macosxApps, mismatchSize;
	uint64_t declaredSum = 0, catalogSum = 0;
	size_t maxEntries = 0;
	std::string maxEntriesSlug;
};

int main(int argc, char** argv) {
	if (argc < 3) {
		std::fprintf(stderr, "usage: archive_survey <contents.json> <scratchDir> [--max-bytes N] [--limit N] [--slug S]... [--keep] [--no-md5]\n");
		return 2;
	}
	const std::string contentsPath = argv[1], scratch = argv[2];
	uint64_t maxBytes = UINT64_MAX;
	size_t limit = SIZE_MAX;
	bool keep = false, checkMd5 = true;
	std::set<std::string> only;
	for (int i = 3; i < argc; i++) {
		if (!std::strcmp(argv[i], "--max-bytes") && i + 1 < argc) maxBytes = std::strtoull(argv[++i], nullptr, 10);
		else if (!std::strcmp(argv[i], "--limit") && i + 1 < argc) limit = std::strtoull(argv[++i], nullptr, 10);
		else if (!std::strcmp(argv[i], "--slug") && i + 1 < argc) only.insert(argv[++i]);
		else if (!std::strcmp(argv[i], "--keep")) keep = true;
		else if (!std::strcmp(argv[i], "--no-md5")) checkMd5 = false;
		else { std::fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
	}
	std::string json;
	if (!slurpFile(contentsPath, json)) { std::fprintf(stderr, "cannot read %s\n", contentsPath.c_str()); return 1; }
	Catalog cat;
	const oscapi::ApiError pe = oscapi::parseContents(json, cat);
	if (!pe.ok()) { std::fprintf(stderr, "contents: %s\n", pe.message.c_str()); return 1; }
	std::vector<const AppEntry*> apps;
	for (const AppEntry& a : cat.apps)
		if (a.installable() && a.archiveSize <= maxBytes && (only.empty() || only.count(a.slug))) apps.push_back(&a);
	std::sort(apps.begin(), apps.end(), [](const AppEntry* a, const AppEntry* b) { return a->archiveSize < b->archiveSize; });
	if (apps.size() > limit) apps.resize(limit);
	std::printf("%zu apps in the snapshot, %zu to survey\n", cat.apps.size(), apps.size());
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		if (fs::exists(scratch, ec)) {
			if (!fs::is_directory(scratch, ec) || !fs::is_empty(scratch, ec)) {
				std::fprintf(stderr, "%s exists and is not an empty directory; pass a new or empty scratch directory\n", scratch.c_str());
				return 2;
			}
		} else if (!fs::create_directories(scratch, ec) || ec) {
			std::fprintf(stderr, "cannot create %s: %s\n", scratch.c_str(), ec.message().c_str());
			return 1;
		}
	}

	Worker w([] { return makePosixTransport(); });
	if (!w.start()) return 1;
	Tally t;
	for (const AppEntry* a : apps) {
		const std::string zip = scratch + "/" + a->slug + ".zip";
		std::atomic<bool> finished{false};
		std::atomic<bool> ok{false};
		std::string why;
		const int64_t t0 = nowMs();
		HttpRequest req;
		req.url = a->archiveUrl;
		req.maxBody = 0;
		req.totalTimeoutMs = 0;
		req.idleTimeoutMs = 15000;
		req.maxRedirects = 0;
		const JobId jid = w.submit(JobClass::Background, "survey:" + a->slug,
		         std::make_unique<HttpGetJob>(req, std::make_unique<FileSink>(zip),
		                                      [&](HttpSink& sink, const HttpResult& r, JobContext&) {
			                                      const bool good = r.ok() && static_cast<FileSink&>(sink).commit();
			                                      if (!good) why = describe(r) + " (" + r.detail + ")";
			                                      ok = good;
			                                      finished = true;
		                                      }));
		if (jid == 0) { // the worker is not running: nothing was sent, so there is nothing to wait for
			t.downloadFailed++;
			std::printf("%-28s DOWNLOAD FAILED: the net worker refused the job\n", a->slug.c_str());
			continue;
		}
		while (!finished) {
			w.drainResults();
			usleep(5000);
		}
		w.drainResults();
		if (!ok) {
			t.downloadFailed++;
			std::printf("%-28s DOWNLOAD FAILED: %s\n", a->slug.c_str(), why.c_str());
			continue;
		}
		t.surveyed++;
		const bool md5ok = !checkMd5 || md5OfFile(zip) == a->archiveMd5;
		if (!md5ok) {
			t.md5Mismatch++;
			std::printf("%-28s MD5 MISMATCH with the catalog (surveyed anyway)\n", a->slug.c_str());
		}
		install::ZipOptions zo;
		zo.packageType = a->packageType;
		zo.subdirHint = install::filterSubdirHint(a->subdirectories);
		zo.uncompressedSize = a->uncompressedSize;
		install::ZipExtract zx(zo); // validate only: open() never writes, begin() is never called
		if (zx.open(zip)) {
			const install::ZipPlan& p = zx.plan();
			t.ok++;
			t.declaredSum += p.declaredTotal;
			t.catalogSum += a->uncompressedSize;
			if (p.skippedRootFiles) { t.withRootFiles++; t.rootFileApps.push_back(a->slug); }
			if (p.skippedMacosx) { t.withMacosx++; t.macosxApps.push_back(a->slug); }
			if (!p.otherFolders.empty()) t.withOtherFolders++;
			if (p.needsConfirmation()) { t.withUndeclared++; t.undeclaredApps.push_back(a->slug); }
			if (p.appDirs.size() > 1) t.multiAppDir++;
			if (p.declaredTotal != a->uncompressedSize) t.mismatchSize.push_back(a->slug);
			if (p.entryCount > t.maxEntries) { t.maxEntries = p.entryCount; t.maxEntriesSlug = a->slug; }
			std::string others;
			for (const install::ZipPlan::Folder& f : p.otherFolders) others += " " + f.name + (f.needsConfirmation ? "(UNDECLARED)" : "");
			std::string dirs;
			for (const install::ZipPlan::AppDir& d : p.appDirs) dirs += " " + d.name;
			std::printf("%-28s ok  zip %9llu  declared %9llu  catalog %9llu  entries %5zu  rootfiles %zu  macosx %zu  apps:%s  other:%s  (%lld ms)\n",
			            a->slug.c_str(), (unsigned long long)a->archiveSize, (unsigned long long)p.declaredTotal,
			            (unsigned long long)a->uncompressedSize, p.entryCount, p.skippedRootFiles, p.skippedMacosx, dirs.c_str(),
			            others.empty() ? " -" : others.c_str(), (long long)(nowMs() - t0));
		} else {
			t.refused++;
			const install::ZipFailure& f = zx.failure();
			std::string cls = install::describe(f.code);
			if (f.code == install::ZipError::BadName) cls += ": " + f.detail; // the NameReject reason (backslash, FAT-illegal, ...)
			t.refusedBy[cls].push_back(a->slug);
			std::printf("%-28s REFUSED %s: %s [%s]\n", a->slug.c_str(), install::describe(f.code), f.detail.c_str(), f.entry.c_str());
		}
		if (!keep) std::remove(zip.c_str());
	}
	w.stop();
	std::printf("\n==== summary ====\n");
	std::printf("surveyed %zu (download failed %zu, md5 mismatch %zu): %zu would install, %zu refused\n", t.surveyed, t.downloadFailed, t.md5Mismatch,
	            t.ok, t.refused);
	std::printf("root-level files (skipped): %zu apps\n", t.withRootFiles);
	std::printf("__MACOSX (skipped): %zu apps\n", t.withMacosx);
	std::printf("top-level folders besides apps/: %zu apps, of which UNDECLARED (not in the catalog's subdirectories): %zu\n", t.withOtherFolders,
	            t.withUndeclared);
	std::printf("more than one app folder: %zu apps\n", t.multiAppDir);
	std::printf("declared total differs from the catalog's uncompressed_size: %zu of %zu apps (sum of declared %llu, of catalog %llu)\n",
	            t.mismatchSize.size(), t.ok, (unsigned long long)t.declaredSum, (unsigned long long)t.catalogSum);
	std::printf("most entries: %zu (%s)\n", t.maxEntries, t.maxEntriesSlug.c_str());
	for (const auto& kv : t.refusedBy) {
		std::printf("refused, %s: %zu:", kv.first.c_str(), kv.second.size());
		for (const std::string& s : kv.second) std::printf(" %s", s.c_str());
		std::printf("\n");
	}
	auto list = [](const char* title, const std::vector<std::string>& v) {
		if (v.empty()) return;
		std::printf("%s (%zu):", title, v.size());
		for (const std::string& s : v) std::printf(" %s", s.c_str());
		std::printf("\n");
	};
	list("apps with undeclared folders", t.undeclaredApps);
	list("apps with root-level files", t.rootFileApps);
	list("apps with __MACOSX", t.macosxApps);
	return 0;
}
