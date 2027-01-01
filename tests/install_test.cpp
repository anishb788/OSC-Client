// SPDX-License-Identifier: GPL-3.0-or-later
// Host tests for the pure install modules. Build and run: make -f Makefile.pc test
// Increment 1: the vendored MD5 and the libzip link.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <zip.h>

#include "Check.h"
#include "core/DevOptions.h"
#include "core/FileUtil.h"
#include "catalog/Catalog.h"
#include "catalog/OscApi.h"
#include "install/VersionLabel.h"
#include "install/AppsDevice.h"
#include "install/JobQueue.h"
#include "install/InstalledIndex.h"
#include "install/Journal.h"
#include "install/Manifest.h"
#include "install/Md5Sink.h"
#include "install/ConfirmFlow.h"
#include "install/Messages.h"
#include "install/MyAppsRows.h"
#include "install/MetaXml.h"
#include "install/ProgressText.h"
#include "install/Preflight.h"
#include "net/NetState.h"
#include "install/RecordIo.h"
#include "install/Rules.h"
#include "install/Version.h"
#include "third_party/md5/md5.h"

static std::string hex(const unsigned char d[16]) {
	static const char* digits = "0123456789abcdef";
	std::string s;
	for (int i = 0; i < 16; i++) { s += digits[d[i] >> 4]; s += digits[d[i] & 15]; }
	return s;
}

static std::string md5Of(const void* data, unsigned long n) {
	MD5_CTX c;
	unsigned char d[16];
	MD5_Init(&c);
	MD5_Update(&c, data, n);
	MD5_Final(d, &c);
	return hex(d);
}

static std::string md5Of(const std::string& s) { return md5Of(s.data(), s.size()); }

static void testMd5Vectors() {
	// RFC 1321 appendix A.5.
	CHECK(md5Of("") == "d41d8cd98f00b204e9800998ecf8427e");
	CHECK(md5Of("a") == "0cc175b9c0f1b6a831c399e269772661");
	CHECK(md5Of("abc") == "900150983cd24fb0d6963f7d28e17f72");
	CHECK(md5Of("message digest") == "f96b697d7cb7938d525a2f31aaf161d0");
	CHECK(md5Of("abcdefghijklmnopqrstuvwxyz") == "c3fcd3d76192e4007dfb496cca67e13b");
	CHECK(md5Of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") == "d174ab98d277d9f5a5611c2c9f419d9f");
	CHECK(md5Of("12345678901234567890123456789012345678901234567890123456789012345678901234567890") ==
	      "57edf4a22be3c955ac49da2e2107b67a");
	// Padding edge cases: 55, 56, 63, 64 and 65 bytes straddle the length-field boundary.
	CHECK(md5Of(std::string(55, 'a')) == "ef1772b6dff9a122358552954ad0df65");
	CHECK(md5Of(std::string(56, 'a')) == "3b0c8ac703f828b04c6c197006d17218");
	CHECK(md5Of(std::string(63, 'a')) == "b06521f39153d618550606be297466d5");
	CHECK(md5Of(std::string(64, 'a')) == "014842d480b571495a4a0363793f7367");
	CHECK(md5Of(std::string(65, 'a')) == "c743a45e0d2e6a95cb859adae0248435");
	// One million 'a' (the classic long vector).
	CHECK(md5Of(std::string(1000000, 'a')) == "7707d6ae4e027c70eea2a935c2296f21");
}

static void testMd5Chunked() {
	std::vector<unsigned char> buf(1 << 20);
	unsigned x = 12345;
	for (auto& b : buf) { x = x * 1664525u + 1013904223u; b = static_cast<unsigned char>(x >> 24); }
	const std::string whole = md5Of(buf.data(), buf.size());

	MD5_CTX c;
	unsigned char d[16];
	MD5_Init(&c);
	for (size_t off = 0; off < buf.size(); off += 65536) MD5_Update(&c, buf.data() + off, 65536);
	MD5_Final(d, &c);
	CHECK(hex(d) == whole);

	// Odd chunk sizes (never block-aligned) must agree too.
	MD5_Init(&c);
	size_t off = 0, step = 1;
	while (off < buf.size()) {
		size_t n = step < buf.size() - off ? step : buf.size() - off;
		MD5_Update(&c, buf.data() + off, n);
		off += n;
		step = step * 3 % 4099 + 1;
	}
	MD5_Final(d, &c);
	CHECK(hex(d) == whole);
}

static void testLibzipLinked() {
	const char* v = zip_libzip_version();
	CHECK(v != nullptr && v[0] >= '1' && v[0] <= '9');
	std::printf("libzip %s\n", v ? v : "(null)");
}

// ---- Increment 2b: apps device ------------------------------------------------------------------------------------------
using install::Device;
using install::Fallback;

static std::string tmpDir() {
	char tmpl[] = "/tmp/openshop_appsdev_XXXXXX";
	if (!mkdtemp(tmpl)) {
		std::fprintf(stderr, "FATAL: mkdtemp failed\n");
		std::exit(1); // a hard failure: never fall back to a shared directory
	}
	return tmpl;
}

static std::string slurp(const std::string& p) {
	std::string s;
	readFileCapped(p, s, 4096);
	return s;
}

// A Settings loaded from the settings.ini at `ini` (kept alive for the whole run, so an AppsDeviceSetting can point at it).
static Settings& st(const std::string& ini, const FileOps& ops = {}) {
	static std::deque<Settings> pool;
	pool.push_back(Settings::load(ini.substr(0, ini.rfind('/')), ops));
	return pool.back();
}

static void testResolver() {
	auto r = [](Device saved, bool sd, bool usb) { return install::resolveAppsDevice(saved, sd, usb); };
	CHECK(r(Device::Sd, true, true).device == Device::Sd && r(Device::Sd, true, true).fallback == Fallback::None);
	CHECK(r(Device::Sd, true, false).device == Device::Sd && r(Device::Sd, true, false).fallback == Fallback::None);
	CHECK(r(Device::Usb, true, true).device == Device::Usb && r(Device::Usb, true, true).fallback == Fallback::None);
	CHECK(r(Device::Usb, false, true).device == Device::Usb && r(Device::Usb, false, true).fallback == Fallback::None);
	CHECK(r(Device::Usb, true, false).device == Device::Sd && r(Device::Usb, true, false).fallback == Fallback::UsbMissing);
	CHECK(r(Device::Sd, false, true).device == Device::Usb && r(Device::Sd, false, true).fallback == Fallback::NoSd);
	CHECK(r(Device::Sd, false, false).device == Device::None);
	CHECK(r(Device::Usb, false, false).device == Device::None);
	CHECK(std::string(install::deviceLabel(Device::Sd)) == "SD card" && std::string(install::deviceLabel(Device::Usb)) == "USB drive");
	CHECK(install::parseDeviceId(" USB\r") == Device::Usb && install::parseDeviceId("sd") == Device::Sd);
	CHECK(!install::parseDeviceId("floppy") && !install::parseDeviceId(""));
}

static void testAppsDeviceStorage() {
	using install::savedDeviceFrom;
	CHECK(savedDeviceFrom(std::nullopt) == Device::Sd);
	CHECK(savedDeviceFrom("usb") == Device::Usb && savedDeviceFrom(" USB ") == Device::Usb && savedDeviceFrom("sd") == Device::Sd);
	CHECK(savedDeviceFrom("floppy") == Device::Sd && savedDeviceFrom("") == Device::Sd);
	// Through a real settings.ini: a change is stored and kept next to the other keys, an unchanged value writes nothing.
	std::string dir = tmpDir(), ini = dir + "/settings.ini";
	install::AppsDeviceSetting::Mounts both{true, true, "./sdcard", "./usbdrive"};
	writeFileAtomic(ini, "# keep\nappsDevice=usb\nfoo=bar\n");
	install::AppsDeviceSetting a;
	a.init(st(ini), both);
	CHECK(a.saved() == Device::Usb && a.set(Device::Usb) == install::AppsDeviceSetting::SetResult::Switched);
	CHECK(slurp(ini) == "# keep\nappsDevice=usb\nfoo=bar\n");
	CHECK(a.set(Device::Sd) == install::AppsDeviceSetting::SetResult::Switched);
	CHECK(slurp(ini) == "version=1\n# keep\nappsDevice=sd\nfoo=bar\n");
	removeTree(ini, dir, {"/tmp"});
	removeDirIfEmpty(dir);
}

// M4 Increment 28: saveFailed(), noteSaved(), sdMounted() and usbMounted().
static void testAppsDeviceSaveFailed() {
	using S = install::AppsDeviceSetting;
	std::string dir = tmpDir(), ini = dir + "/settings.ini";
	S::Mounts both{true, true, "./sdcard", "./usbdrive"}, sdOnly{true, false, "./sdcard", ""}, usbOnly{false, true, "", "./usbdrive"};
	// The mount flags are the ones given to init.
	S m;
	m.init(st(ini), both);
	CHECK(m.sdMounted() && m.usbMounted());
	m.init(st(ini), sdOnly);
	CHECK(m.sdMounted() && !m.usbMounted());
	m.init(st(ini), usbOnly);
	CHECK(!m.sdMounted() && m.usbMounted());
	m.init(st(ini), S::Mounts{});
	CHECK(!m.sdMounted() && !m.usbMounted());
	// A missing or garbage key leaves the flag clear.
	std::remove(ini.c_str());
	S a;
	a.init(st(ini), both);
	CHECK(!a.saveFailed());
	writeFileAtomic(ini, "appsDevice=floppy\n");
	S b;
	b.init(st(ini), both);
	CHECK(!b.saveFailed());
	// A failed save sets it, a later successful set() clears it.
	writeFileAtomic(ini, "appsDevice=sd\n");
	static bool ok = false;
	S c;
	c.init(st(ini), both, std::nullopt, [] { return ok; });
	CHECK(c.set(Device::Usb) == S::SetResult::SwitchedNotSaved && c.saveFailed());
	ok = true;
	CHECK(c.set(Device::Usb) == S::SetResult::Switched && !c.saveFailed());
	// A later successful write of settings.ini (App::saveSettings reports it with noteSaved) clears it too; a failed one does not.
	ok = false;
	writeFileAtomic(ini, "appsDevice=usb\n");
	S d;
	d.init(st(ini), both, std::nullopt, [] { return ok; });
	CHECK(d.set(Device::Sd) == S::SetResult::SwitchedNotSaved && d.saveFailed());
	d.noteSaved(false);
	CHECK(d.saveFailed());
	d.noteSaved(true);
	CHECK(!d.saveFailed());
	// The UsbMissing fallback (saved usb, on the SD card), then set(Sd) with a failing save: the stored usb stays, so it stays true.
	writeFileAtomic(ini, "appsDevice=usb\n");
	S e;
	e.init(st(ini), sdOnly, std::nullopt, [] { return false; });
	CHECK(e.fallback() == Fallback::UsbMissing && !e.saveFailed());
	CHECK(e.set(Device::Sd) == S::SetResult::SwitchedNotSaved && e.saveFailed() && e.saved() == Device::Sd);
	removeTree(ini, dir, {"/tmp"});
	removeDirIfEmpty(dir);
}

// The start-up rule (user decision 2026-12-25): the saved choice wins; otherwise the SD card; otherwise the USB drive. Every stored value x mounts, and
// nothing is written at start-up.
static void testAppsDeviceMatrix() {
	using S = install::AppsDeviceSetting;
	std::string dir = tmpDir(), ini = dir + "/settings.ini";
	struct Cell { Device device; Fallback fallback; };
	const Cell sd{Device::Sd, Fallback::None}, usb{Device::Usb, Fallback::None}, noUsb{Device::Sd, Fallback::UsbMissing}, noSd{Device::Usb, Fallback::NoSd},
	    none{Device::None, Fallback::None};
	struct Row { const char* file; Device saved; Cell both, sdOnly, usbOnly, neither; };
	const Row rows[] = {
	    {nullptr, Device::Sd, sd, sd, noSd, none},
	    {"appsDevice=floppy\n", Device::Sd, sd, sd, noSd, none},
	    {"appsDevice=sd\n", Device::Sd, sd, sd, noSd, none},
	    {"appsDevice=usb\n", Device::Usb, usb, noUsb, usb, none},
	};
	for (const Row& row : rows) {
		const Cell* want[4] = {&row.both, &row.sdOnly, &row.usbOnly, &row.neither};
		for (int m = 0; m < 4; m++) {
			const bool hasSd = m == 0 || m == 1, hasUsb = m == 0 || m == 2;
			std::remove(ini.c_str());
			if (row.file) writeFileAtomic(ini, row.file);
			S a;
			a.init(st(ini), S::Mounts{hasSd, hasUsb, hasSd ? "./sdcard" : "", hasUsb ? "./usbdrive" : ""});
			CHECK(a.saved() == row.saved && a.resolved() == want[m]->device && a.fallback() == want[m]->fallback && !a.saveFailed());
			CHECK(row.file ? slurp(ini) == row.file : !std::filesystem::exists(ini));
			const install::Resolution got = install::resolveAppsDevice(row.saved, hasSd, hasUsb);
			CHECK(got.device == want[m]->device && got.fallback == want[m]->fallback);
		}
	}
	std::remove(ini.c_str());
	removeDirIfEmpty(dir);
}

static void testAppsDeviceSetting() {
	using S = install::AppsDeviceSetting;
	std::string dir = tmpDir(), ini = dir + "/settings.ini";
	S::Mounts both{true, true, "./sdcard", "./usbdrive"}, sdOnly{true, false, "./sdcard", ""}, usbOnly{false, true, "", "./usbdrive"};

	// Saved usb, no USB: SD this session, the saved value stays usb on disk.
	writeFileAtomic(ini, "appsDevice=usb\n");
	S a;
	a.init(st(ini), sdOnly);
	CHECK(a.resolved() == Device::Sd && a.saved() == Device::Usb && a.fallback() == Fallback::UsbMissing && a.root() == "./sdcard");
	CHECK(slurp(ini) == "appsDevice=usb\n");
	// No SD: the USB drive.
	S b;
	b.init(st(ini), usbOnly);
	CHECK(b.resolved() == Device::Usb && b.root() == "./usbdrive");
	S n;
	n.init(st(ini), S::Mounts{});
	CHECK(n.resolved() == Device::None && n.root().empty());
	std::string why;
	CHECK(n.set(Device::Sd, &why) == S::SetResult::Refused && why == "No SD card found");

	// Override: forces usb when mounted, never saved; ignored when not mounted.
	writeFileAtomic(ini, "appsDevice=sd\n");
	S o;
	o.init(st(ini), both, Device::Usb);
	CHECK(o.resolved() == Device::Usb && o.root() == "./usbdrive" && o.overridden() && o.saved() == Device::Sd);
	CHECK(slurp(ini) == "appsDevice=sd\n");
	S o2;
	o2.init(st(ini), sdOnly, Device::Usb);
	CHECK(o2.resolved() == Device::Sd && !o2.overridden() && slurp(ini) == "appsDevice=sd\n");

	// set(): refused while busy (injected predicate), refused for an unmounted device, saves otherwise.
	S c;
	bool busy = true;
	c.init(st(ini), both);
	c.setBusy([&] { return busy; });
	CHECK(c.set(Device::Usb, &why) == S::SetResult::Refused && why == "Finish or cancel downloads first");
	CHECK(c.resolved() == Device::Sd && slurp(ini) == "appsDevice=sd\n");
	busy = false;
	CHECK(c.set(Device::Usb, &why) == S::SetResult::Switched && c.resolved() == Device::Usb && c.saved() == Device::Usb && c.root() == "./usbdrive");
	CHECK(slurp(ini) == "version=1\nappsDevice=usb\n");
	CHECK(c.set(Device::Usb) == S::SetResult::Switched); // same device: no write
	S d;
	d.init(st(ini), sdOnly); // usb saved, SD fallback
	CHECK(d.set(Device::Usb, &why) == S::SetResult::Refused && why == "No USB drive found" && slurp(ini) == "version=1\nappsDevice=usb\n");
	CHECK(d.set(Device::Sd) == S::SetResult::Switched && d.fallback() == Fallback::None && slurp(ini) == "version=1\nappsDevice=sd\n");

	// The injected save function is what set() calls, and a failing one gives SwitchedNotSaved; the same call retries the save.
	static int saveCalls = 0;
	static bool saveOk = false;
	saveCalls = 0;
	S f;
	f.init(st(ini), both, std::nullopt, [] { ++saveCalls; return saveOk; });
	CHECK(f.saved() == Device::Sd);
	CHECK(f.set(Device::Usb) == S::SetResult::SwitchedNotSaved && saveCalls == 1);
	CHECK(f.resolved() == Device::Usb && f.saved() == Device::Usb && slurp(ini) == "version=1\nappsDevice=sd\n"); // switched for the session, disk untouched
	CHECK(f.set(Device::Usb) == S::SetResult::SwitchedNotSaved && saveCalls == 2); // not "nothing to do": it retries
	saveOk = true;
	CHECK(f.set(Device::Usb) == S::SetResult::Switched && saveCalls == 3);
	CHECK(f.set(Device::Usb) == S::SetResult::Switched && saveCalls == 3); // now persisted: no further call
	removeTree(ini, dir, {"/tmp"});
	removeDirIfEmpty(dir);
}

// Increment 13b: the Refresh dev knobs parse, show up in active() and describe(), and default to off.
static void testRefreshDevOptions() {
	DevOptions o;
	DevOptions::parseFile("mock=1\nautorefresh=500\nautorefreshany=1\nmockdrop=cavex:3:2\nmockbump=flapwii\n", o);
	CHECK(o.mockDrop == "cavex:3:2" && o.mockBump == "flapwii" && o.autoRefreshMs == 500 && o.autoRefreshAny);
	const std::string a = o.active();
	CHECK(a.find("mockdrop=cavex:3:2") != std::string::npos && a.find("mockbump=flapwii") != std::string::npos && a.find("autorefreshany=1") != std::string::npos);
	CHECK(o.describe().find("mockdrop=cavex:3:2") != std::string::npos && o.describe().find("autorefreshany=1") != std::string::npos);
	DevOptions p;
	CHECK(p.mockDrop.empty() && p.mockBump.empty() && !p.autoRefreshAny && p.active().find("mockdrop") == std::string::npos);
	DevOptions q; // autorefreshany alone (no autorefresh=) does nothing and is not reported
	DevOptions::parseFile("autorefreshany=1\n", q);
	CHECK(q.autoRefreshAny && q.active().find("autorefreshany") == std::string::npos);
}

static void testAppsDeviceDevOptions() {
	DevOptions o;
	DevOptions::parseFile("appsdevice=USB\nappsdeviceswap=1\n", o);
	CHECK(o.appsDevice == "USB" && install::parseDeviceId(o.appsDevice) == Device::Usb && o.appsDeviceSwap);
	CHECK(o.active().find("appsdevice=USB") != std::string::npos && o.active().find("appsdeviceswap=1") != std::string::npos);
	DevOptions p;
	CHECK(p.appsDevice.empty() && !p.appsDeviceSwap && p.active().empty());
	// The environment path of load() (an env value beats the devstart file).
	std::string dir = tmpDir();
	writeFileAtomic(dir + "/devstart", "appsdevice=sd\n");
	setenv("OPENSHOP_APPS_DEVICE", " Usb ", 1);
	setenv("OPENSHOP_APPS_DEVICE_SWAP", "1", 1);
	DevOptions e = DevOptions::load(dir);
	CHECK(e.appsDevice == "Usb" && install::parseDeviceId(e.appsDevice) == Device::Usb && e.appsDeviceSwap);
	unsetenv("OPENSHOP_APPS_DEVICE");
	unsetenv("OPENSHOP_APPS_DEVICE_SWAP");
	DevOptions f = DevOptions::load(dir);
	CHECK(f.appsDevice == "sd" && !f.appsDeviceSwap);
	removeTree(dir + "/devstart", dir, {"/tmp"});
	removeDirIfEmpty(dir);
}

static void testAppsDeviceMore() {
	using S = install::AppsDeviceSetting;
	std::string dir = tmpDir(), ini = dir + "/settings.ini", why;
	S::Mounts both{true, true, "./sdcard", "./usbdrive"}, sdOnly{true, false, "./sdcard", ""}, usbOnly{false, true, "", "./usbdrive"};

	// Override edge cases.
	writeFileAtomic(ini, "appsDevice=usb\n");
	S a;
	a.init(st(ini), both, Device::Sd);
	CHECK(a.resolved() == Device::Sd && a.fallback() == Fallback::None && a.overridden() && a.saved() == Device::Usb);
	S b;
	b.init(st(ini), usbOnly, Device::Sd); // override to an unmounted device (saved usb, only USB mounted: no fallback notice)
	CHECK(b.resolved() == Device::Usb && b.fallback() == Fallback::None && !b.overridden());
	S c;
	c.init(st(ini), both, std::optional<Device>(Device::None)); // invalid override
	CHECK(c.resolved() == Device::Usb && !c.overridden());
	S c2;
	c2.init(st(ini), both, std::optional<Device>(static_cast<Device>(77)));
	CHECK(c2.resolved() == Device::Usb && !c2.overridden());
	// Saved usb and only USB mounted: USB, and no fallback (NoSd is only for a saved sd).
	S d;
	d.init(st(ini), usbOnly);
	CHECK(d.resolved() == Device::Usb && d.fallback() == Fallback::None && d.saved() == Device::Usb);
	writeFileAtomic(ini, "appsDevice=sd\n");
	S d2;
	d2.init(st(ini), usbOnly);
	CHECK(d2.resolved() == Device::Usb && d2.fallback() == Fallback::NoSd && d2.saved() == Device::Sd);
	writeFileAtomic(ini, "appsDevice=usb\n");
	CHECK(slurp(ini) == "appsDevice=usb\n");

	// Garbage file, then set(Sd) (already the effective value) and set(Usb) (overwrites).
	writeFileAtomic(ini, "garbage\n");
	S g;
	g.init(st(ini), both);
	CHECK(g.saved() == Device::Sd && g.set(Device::Sd) == S::SetResult::Switched);
	CHECK(g.set(Device::Usb) == S::SetResult::Switched && slurp(ini) == "version=1\ngarbage\nappsDevice=usb\n");

	// set(Sd) in the UsbMissing fallback overwrites the saved usb.
	S f;
	f.init(st(ini), sdOnly);
	CHECK(f.fallback() == Fallback::UsbMissing && f.saved() == Device::Usb);
	CHECK(f.set(Device::Sd) == S::SetResult::Switched && f.saved() == Device::Sd && f.fallback() == Fallback::None);
	CHECK(slurp(ini) == "version=1\ngarbage\nappsDevice=sd\n");

	// root() is by value, hasAppsDevice and the epoch.
	S e;
	e.init(st(ini), S::Mounts{});
	CHECK(!e.hasAppsDevice() && e.root().empty());
	S h;
	h.init(st(ini), both);
	unsigned ep = h.epoch();
	CHECK(h.set(Device::Sd) == S::SetResult::Switched && h.epoch() == ep); // nothing changed
	CHECK(h.set(Device::Usb) == S::SetResult::Switched && h.epoch() == ep + 1);
	CHECK(h.set(Device::Usb) == S::SetResult::Switched && h.epoch() == ep + 1);
	CHECK(h.set(Device::Sd) == S::SetResult::Switched && h.epoch() == ep + 2 && h.hasAppsDevice());
	CHECK(h.set(Device::Usb, nullptr) == S::SetResult::Switched);
	ep = h.epoch();
	CHECK(h.set(Device::None) == S::SetResult::Refused && h.epoch() == ep);

	// A failing save: switched for the session, reported, and the next call retries the write.
	writeFileAtomic(ini, "appsDevice=sd\n");
	FileOps bad;
	bad.rename = [](const char*, const char*) { return -1; };
	S k;
	k.init(st(ini, bad), both);
	CHECK(k.set(Device::Usb, &why) == S::SetResult::SwitchedNotSaved);
	CHECK(k.resolved() == Device::Usb && k.saved() == Device::Usb && k.root() == "./usbdrive");
	CHECK(slurp(ini) == "appsDevice=sd\n");
	CHECK(k.set(Device::Usb) == S::SetResult::SwitchedNotSaved); // retried, still failing
	S k2;
	k2.init(st(ini), both); // the real file ops: simulate the retry succeeding
	CHECK(k2.set(Device::Usb) == S::SetResult::Switched && slurp(ini) == "version=1\nappsDevice=usb\n");
	// Same object: failure first, then working ops.
	writeFileAtomic(ini, "appsDevice=sd\n");
	static int fails = 100; // commitFile may retry the rename, so fail every call until told otherwise
	FileOps flaky;
	flaky.rename = [](const char* a2, const char* b2) { return fails-- > 0 ? -1 : ::rename(a2, b2); };
	S m;
	m.init(st(ini, flaky), both);
	CHECK(m.set(Device::Usb) == S::SetResult::SwitchedNotSaved && slurp(ini) == "appsDevice=sd\n");
	fails = 0;
	CHECK(m.set(Device::Usb) == S::SetResult::Switched && slurp(ini) == "version=1\nappsDevice=usb\n");
	CHECK(m.set(Device::Usb) == S::SetResult::Switched); // now really nothing to do

	// Ini parsing (core/Ini): BOM, CRLF, duplicate keys (the last wins), an unterminated last line.
	auto fromFile = [&](const char* text) { writeFileAtomic(ini, text); install::AppsDeviceSetting x; x.init(st(ini), both); return x.saved(); };
	CHECK(fromFile("\xEF\xBB\xBF" "appsDevice=usb\r\n") == Device::Usb);
	CHECK(fromFile("# c\r\nAppsDevice = USB \r\n") == Device::Usb);
	CHECK(fromFile("appsDevice=usb\nappsDevice=sd\n") == Device::Sd);
	CHECK(fromFile("appsDevice=sd\nappsDevice=usb\n") == Device::Usb);
	CHECK(fromFile("x=1\nappsDevice=usb") == Device::Usb); // no final newline
	removeTree(ini, dir, {"/tmp"});
	removeDirIfEmpty(dir);
}


// ---- Increment 3: pure install rules ----

static bool nameOk(const std::string& n) { return install::validateEntryName(n).ok; }

static void testEntryNames() {
	using install::NameReject;
	const char* bad[] = {"../x", "apps/../../x", "/apps/x", "\\apps\\x", "apps\\foo\\boot.dol", "sd:/apps/x", "usb:apps/x",
	                     "C:x", "apps/a:b", "apps/a*b", "apps/a\x01" "b", "apps/a\x7f" "b", "", "apps//x", "apps/x./y",
	                     "apps/x /y", "apps/x/CON.txt", "apps/x/lpt1", "apps/\xc0\xaf", "apps/./x", "apps/..", ".", "..",
	                     "/", "apps/a?b", "apps/a\"b", "apps/a<b", "apps/a>b", "apps/a|b", "apps/x/NUL", "apps/x/com9.dol",
	                     "apps/x/aux.", "apps/x/prn .txt", "a//", "apps/x\\", "apps/a/b\\c"};
	for (const char* b : bad) {
		std::string n(b);
		install::EntryName e = install::validateEntryName(n);
		if (e.ok) std::printf("accepted but should be rejected: '%s'\n", b);
		CHECK(!e.ok);
		CHECK(e.reason != NameReject::None && e.segments.empty() && e.relPath.empty());
	}
	// Specific reasons.
	CHECK(install::validateEntryName("a\\b").reason == NameReject::Backslash);
	CHECK(install::validateEntryName("/a").reason == NameReject::Absolute);
	CHECK(install::validateEntryName("sd:/a").reason == NameReject::DrivePrefix);
	CHECK(install::validateEntryName("usb:apps/x").reason == NameReject::DrivePrefix);
	CHECK(install::validateEntryName("apps/a:b").reason == NameReject::BadChar);
	CHECK(install::validateEntryName("a/../b").reason == NameReject::BadSegment);
	CHECK(install::validateEntryName("a/b./c").reason == NameReject::TrailingDotSpace);
	CHECK(install::validateEntryName("apps/\xc0\xaf").reason == NameReject::BadUtf8);

	// Invalid UTF-8: overlong, surrogate, above U+10FFFF, truncated, stray continuation, 0xF5+.
	CHECK(!nameOk("apps/\xe0\x80\xaf"));
	CHECK(!nameOk("apps/\xed\xa0\x80"));
	CHECK(!nameOk("apps/\xf4\x90\x80\x80"));
	CHECK(!nameOk("apps/\xf0\x80\x80\xaf"));
	CHECK(!nameOk("apps/\xe2\x82"));
	CHECK(!nameOk("apps/\x80"));
	CHECK(!nameOk("apps/\xf5\x80\x80\x80"));
	CHECK(nameOk("apps/caf\xc3\xa9/boot.dol"));          // U+00E9
	CHECK(nameOk("apps/\xe2\x82\xac/x"));                // U+20AC
	CHECK(!nameOk("apps/\xf0\x9f\x8e\xae/x"));           // U+1F3AE: above U+FFFF is refused (see testUnicodeHardening)

	// Length: 240 bytes is fine, 241 is not (the name as given, including a directory slash).
	std::string n240 = "apps/" + std::string(235, 'a');
	CHECK(n240.size() == 240 && nameOk(n240));
	CHECK(!nameOk(n240 + "a"));
	CHECK(install::validateEntryName(n240 + "a").reason == NameReject::TooLong);
	CHECK(!nameOk(n240 + "/"));
	// Segments: 16 fine, 17 not.
	std::string s16, s17;
	for (int i = 0; i < 16; i++) s16 += (i ? "/" : "") + std::string("d");
	s17 = s16 + "/d";
	CHECK(nameOk(s16) && !nameOk(s17));
	CHECK(install::validateEntryName(s17).reason == NameReject::TooDeep);
	CHECK(nameOk(s16 + "/") && !nameOk(s17 + "/"));

	// Reserved names: the part before the first dot, any case, trailing spaces dropped; near misses are fine.
	CHECK(!nameOk("CON") && !nameOk("Con.TXT") && !nameOk("a/NUL.tar.gz") && !nameOk("LPT9") && !nameOk("COM1.x"));
	CHECK(nameOk("COM0") && nameOk("LPT10") && nameOk("console.txt") && nameOk("a/nul0") && nameOk("CONX"));

	// Deliberate addition (consistency with FileUtil's guard, increment 2a): the FAT alias pattern "~<digit>".
	CHECK(!nameOk("apps/OPENSH~1/boot.dol") && !nameOk("apps/a~1") && !nameOk("apps/~9x/y") && !nameOk("x/b~0.dol"));
	CHECK(install::validateEntryName("apps/a~1").reason == NameReject::FatAlias);
	CHECK(nameOk("apps/a~b/x") && nameOk("apps/~/x") && nameOk("apps/a~") && nameOk("apps/~a"));

	// Accepted names and what they report.
	install::EntryName e = install::validateEntryName("apps/foo/boot.dol");
	CHECK(e.ok && !e.isDir && e.relPath == "apps/foo/boot.dol" && e.segments.size() == 3 && e.segments[1] == "foo");
	e = install::validateEntryName("apps/Foo Bar/meta.xml");
	CHECK(e.ok && e.segments[1] == "Foo Bar");
	CHECK(nameOk("config/foo/x.ini"));
	e = install::validateEntryName("apps/foo/");
	CHECK(e.ok && e.isDir && e.relPath == "apps/foo" && e.segments.size() == 2);
	CHECK(!nameOk(" lead/x") && nameOk("a.b/c.d") && nameOk(".hidden/x") && nameOk("a b/c"));
	CHECK(!nameOk("apps//") && !nameOk("//"));
}

static void testUnicodeHardening() {
	using install::NameReject;
	auto reason = [](const std::string& n) { return install::validateEntryName(n).reason; };
	// Above U+FFFF (4-byte UTF-8), including both ends of the range.
	CHECK(reason("apps/\xf0\x9f\x98\x80") == NameReject::BadUnicode);   // U+1F600
	CHECK(reason("apps/\xf0\x90\x80\x80") == NameReject::BadUnicode);   // U+10000
	CHECK(reason("apps/\xf4\x8f\xbf\xbf") == NameReject::BadUnicode);   // U+10FFFF
	CHECK(reason("apps/a\xf0\x90\x80\xaf" "b") == NameReject::BadUnicode); // U+1002F, low 16 bits are '/'
	CHECK(reason("apps/\xf0\x90\x81\xb0") == NameReject::BadUnicode);   // U+10070, low 16 bits are 'p'
	// Noncharacters.
	CHECK(reason("apps/\xef\xbf\xbe") == NameReject::BadUnicode);        // U+FFFE
	CHECK(reason("apps/\xef\xbf\xbf") == NameReject::BadUnicode);        // U+FFFF
	CHECK(nameOk("apps/\xef\xbf\xbd"));                                 // U+FFFD is an ordinary (replacement) character
	// C1 controls U+0080..U+009F.
	CHECK(reason("apps/a\xc2\x80" "b") == NameReject::BadUnicode);
	CHECK(reason("apps/a\xc2\x85" "b") == NameReject::BadUnicode);
	CHECK(reason("apps/a\xc2\x9f" "b") == NameReject::BadUnicode);
	CHECK(nameOk("apps/a\xc2\xa0" "b") && nameOk("apps/a\xc2\xa1")); // U+00A0, U+00A1 are outside the range
	// Invisible and bidi characters.
	for (unsigned cp : {0x200Bu, 0x200Cu, 0x200Du, 0x200Eu, 0x200Fu, 0x2028u, 0x2029u, 0x202Au, 0x202Bu, 0x202Cu, 0x202Du,
	                    0x202Eu, 0x2060u, 0x2061u, 0x2062u, 0x2063u, 0x2064u, 0xFEFFu}) {
		char b[4] = {static_cast<char>(0xE0 | (cp >> 12)), static_cast<char>(0x80 | ((cp >> 6) & 0x3F)),
		             static_cast<char>(0x80 | (cp & 0x3F)), 0};
		CHECK(reason(std::string("apps/a") + b + "b") == NameReject::BadUnicode);
		CHECK(reason(std::string(b) + "apps/x") == NameReject::BadUnicode);
	}
	CHECK(nameOk("apps/a\xe2\x80\xa4" "b") && nameOk("apps/a\xe2\x80\x8a") && nameOk("apps/a\xe2\x80\xaf")); // U+2024, U+200A, U+202F
	CHECK(nameOk("apps/a\xe2\x81\xa5") && nameOk("apps/a\xe2\x81\x9f")); // U+2065 and U+205F are outside the ranges
	// Case-fold look-alikes.
	CHECK(reason("apps/\xc4\xb0") == NameReject::BadUnicode);             // U+0130
	CHECK(reason("apps/\xc4\xb1") == NameReject::BadUnicode);             // U+0131
	CHECK(reason("apps/\xc5\xbf") == NameReject::BadUnicode);             // U+017F
	CHECK(reason("apps/\xe2\x84\xaa") == NameReject::BadUnicode);        // U+212A Kelvin
	CHECK(reason("apps/\xe2\x84\xab") == NameReject::BadUnicode);        // U+212B Angstrom
	CHECK(nameOk("apps/\xc3\x85") && nameOk("apps/\xc4\xb2") && nameOk("apps/\xc5\xbe")); // U+00C5, U+0132, U+017E
	// A segment that starts with a space (any segment, not just the first).
	CHECK(reason(" apps/x") == NameReject::LeadingSpace);
	CHECK(reason("apps/ x") == NameReject::LeadingSpace);
	CHECK(reason("apps/ x/y") == NameReject::LeadingSpace);
	CHECK(reason("a/ /b") == NameReject::TrailingDotSpace); // a lone space also ends in one
	CHECK(nameOk("apps/a b/c d") && nameOk("apps/x y"));
	// Ordinary accented Latin and CJK still pass.
	CHECK(nameOk("apps/caf\xc3\xa9/boot.dol") && nameOk("apps/\xc3\x9c" "ber/\xc3\xb1.dol"));
	CHECK(nameOk("apps/\xe3\x83\x9e\xe3\x83\xaa\xe3\x82\xaa/boot.dol"));          // katakana
	CHECK(nameOk("apps/\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e/x.dol"));            // CJK ideographs
	CHECK(nameOk("apps/\xed\x95\x9c\xea\xb8\x80/x") && nameOk("apps/\xe2\x82\xac/x")); // Hangul, euro sign
	CHECK(nameOk("apps/e\xcc\x81/x"));                                                // combining acute

	// Every NameReject value has its own non-empty description.
	std::set<std::string> seen;
	for (int i = 0; i <= static_cast<int>(NameReject::TooDeep); i++) {
		const char* d = install::describe(static_cast<NameReject>(i));
		CHECK(d && *d);
		CHECK(seen.insert(d ? d : "").second);
	}
	CHECK(seen.size() == static_cast<size_t>(NameReject::TooDeep) + 1);
}

struct NameRow { const char* label; std::string name; bool ok; };

// Inputs from the independent review of Increment 3 (name rules).
static void testReviewerNames() {
	std::string a240(240, 'a'), a241(241, 'a'), s17, s16, s16d;
	for (int i = 0; i < 16; i++) s17 += "a/";
	s17 += "b";
	for (int i = 0; i < 15; i++) s16 += "a/";
	s16d = s16 + "b/";
	s16 += "b";
	const std::vector<NameRow> rows = {
	    {"a/b", "apps/a/b", true},
	    {"embedded NUL", std::string("apps/a\0b", 8), false},
	    {"trailing NUL", std::string("apps/a\0", 7), false},
	    {"%2e%2e is just text", "apps/%2e%2e/x", true},
	    {"%2F is just text", "apps/a%2Fb", true},
	    {"overlong /", "apps/a\xC0\xAF" "b", false},
	    {"overlong E0 80 AF", "apps/\xE0\x80\xAF", false},
	    {"surrogate", "apps/\xED\xA0\x80", false},
	    {"U+FFFE", "apps/\xEF\xBF\xBE", false},
	    {"U+FFFF", "apps/\xEF\xBF\xBF", false},
	    {"nbsp trailing", "apps/a\xC2\xA0", true},
	    {"U+2024 one-dot leader", "apps/a\xE2\x80\xA4", true},
	    {"fullwidth solidus", "apps/a\xEF\xBC\x8F" "b", true},
	    {"fullwidth dot dot", "\xEF\xBC\x8E\xEF\xBC\x8E/x", true},
	    {"U+2215 division slash", "a\xE2\x88\x95" "b", true},
	    {"C1 U+0085", "apps/a\xC2\x85" "b", false},
	    {"LRO U+202E", "apps/a\xE2\x80\xAE" "b", false},
	    {"U+0000 as C0 80", "apps/\xC0\x80", false},
	    {"combining", "apps/e\xCC\x81", true},
	    {"BOM", "\xEF\xBB\xBF" "apps/x", false},
	    {"ZWSP trailing", "apps/a\xE2\x80\x8B", false},
	    {"4-byte emoji", "apps/\xF0\x9F\x98\x80", false},
	    {"U+10070 (low16 'p')", "apps/\xF0\x90\x81\xB0", false},
	    {"U+1002F (low16 '/')", "apps/a\xF0\x90\x80\xAF" "b", false},
	    {"leading space", " apps/x", false},
	    {"segment leading space", "apps/ x", false},
	    {"leading dot", ".hidden/x", true},
	    {"apps/./x", "apps/./x", false},
	    {"tilde1", "apps/PROGRA~1", false},
	    {"tilde at end", "apps/a~", true},
	    {"~a", "apps/~a", true},
	    {"a~~1", "apps/a~~1", false},
	    {"con.x.y", "apps/con.x.y", false},
	    {"CON  .txt", "apps/con  .txt", false},
	    {"conx", "apps/conx", true},
	    {"COM0", "apps/com0", true},
	    {"COM10", "apps/com10", true},
	    {"CLOCK$", "apps/CLOCK$", true},
	    {"CONIN$", "apps/CONIN$", true},
	    {"LPT superscript one", "apps/LPT\xC2\xB9", true},
	    {"dir slash", "apps/a/", true},
	    {"dir //", "apps/a//", false},
	    {"slash only", "/", false},
	    {"a/ /b", "a/ /b", false},
	    {"dir end space", "a /", false},
	    {"dir end dot", "a./", false},
	    {"ADS a:b", "a/b:c", false},
	    {"colon at end of dir", "a/b:", false},
	    {"tab", "a\tb", false},
	    {"DEL", "a\x7f", false},
	    {"brackets etc", "a/[b]=,;+", true},
	    {"!", "a/!x", true},
	    {"%41", "a/%41", true},
	    {"^", "a/^x", true},
	    {"{}", "a/{x}", true},
	    {"apostrophe", "a/it's", true},
	    {"Private", "Private/x", true},
	    {"private", "private/x", true},
	    {"empty", "", false},
	    {"240 bytes", a240, true},
	    {"241 bytes", a241, false},
	    {"17 segments", s17, false},
	    {"16 segments", s16, true},
	    {"16 segments, dir", s16d, true},
	    {"short ext .tmp", "apps/x/boot.dol.tmp", true},
	    {"OPENSHOP caseless", "apps/OPENSHOP/x", true},
	    {"apps", "apps", true},
	};
	for (const NameRow& r : rows) {
		bool got = install::validateEntryName(r.name).ok;
		if (got != r.ok) std::printf("name row '%s': expected %s\n", r.label, r.ok ? "accept" : "reject");
		CHECK(got == r.ok);
	}
}

static void testFoldAndRoots() {
	CHECK(install::isAppsRoot("apps") && install::isAppsRoot("APPS") && install::isAppsRoot("Apps") && install::isAppsRoot("aPPs"));
	CHECK(!install::isAppsRoot("app") && !install::isAppsRoot("apps2") && !install::isAppsRoot("") && !install::isAppsRoot("apps/") &&
	      !install::isAppsRoot("xapps"));

	CHECK(install::foldKey("apps/WiiMC/x") == install::foldKey("apps/wiimc/X"));
	CHECK(install::foldKey("apps/a") != install::foldKey("apps/b"));
	CHECK(install::foldKey("\xc3\x89") == "\xc3\x89"); // non-ASCII bytes are untouched
	CHECK(install::foldKey("") == "");

	const char* roots[] = {"private", "title", "shared2", "ticket", "sys", "import", "meta", "tmp"};
	for (const char* r : roots) {
		CHECK(install::isSystemRoot(r));
		std::string up = r;
		for (char& c : up) c = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
		CHECK(install::isSystemRoot(up));
	}
	CHECK(install::isSystemRoot("Private") && install::isSystemRoot("sYs"));
	CHECK(!install::isSystemRoot("apps") && !install::isSystemRoot("") && !install::isSystemRoot("privat") &&
	      !install::isSystemRoot("private2") && !install::isSystemRoot("MCBACKUP") && !install::isSystemRoot("priv/ate"));
	CHECK(install::isOwnRoot("apps/OpenShop") && install::isOwnRoot("apps/openshop/staging/1") && install::isOwnRoot("/APPS/OPENSHOP/") &&
	      install::isOwnRoot("/apps/OpenShop"));
	CHECK(!install::isOwnRoot("apps/OpenShop2") && !install::isOwnRoot("apps") && !install::isOwnRoot("OpenShop") &&
	      !install::isOwnRoot("apps/foo/OpenShop") && !install::isOwnRoot("") && !install::isOwnRoot("other/apps/OpenShop"));
	CHECK(install::isJunkRoot("__MACOSX") && install::isJunkRoot("__macosx") && !install::isJunkRoot("MACOSX") && !install::isJunkRoot(""));

	std::vector<std::string> in = {"/", "/apps", "/apps/OpenShop", "/apps/foo", "/private", "/Private/x", "/title", "/shared2",
	                               "/ticket", "/sys", "/import", "/meta", "/tmp", "/__MACOSX", "/MCBACKUP", "/apps/openshop/x",
	                               "/apps/OpenShop2", "/WiiFlow", "/privatex"};
	std::vector<std::string> out = install::filterSubdirHint(in);
	std::vector<std::string> want = {"/apps/foo", "/MCBACKUP", "/apps/OpenShop2", "/WiiFlow", "/privatex"};
	CHECK(out == want);
	CHECK(install::filterSubdirHint({}).empty());
	CHECK(install::filterSubdirHint({"/apps/OpenShop", "/APPS/openshop/x", "/"}).empty());
}

static std::string readAll(const char* path) {
	std::ifstream f(path, std::ios::binary);
	if (!f) { std::fprintf(stderr, "cannot read %s (run from the repo root)\n", path); std::exit(2); }
	std::stringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

static void testFixtureSweep() {
	std::string json = readAll("tests/fixtures/contents.json");
	Catalog cat;
	CHECK(oscapi::parseContents(json, cat).ok());
	CHECK(cat.apps.size() == 303);
	std::set<std::string> dropped, kept;
	size_t total = 0, droppedOcc = 0;
	for (const AppEntry& a : cat.apps) {
		std::vector<std::string> f = install::filterSubdirHint(a.subdirectories);
		total += a.subdirectories.size();
		std::set<std::string> fs(f.begin(), f.end());
		for (const std::string& s : a.subdirectories) (fs.count(s) ? kept : dropped).insert(s);
		droppedOcc += a.subdirectories.size() - f.size();
		CHECK(f.size() <= a.subdirectories.size());
	}
	std::printf("fixture sweep: %zu hints in %zu apps; dropped %zu (%zu distinct), kept %zu distinct\n", total, cat.apps.size(),
	            droppedOcc, dropped.size(), kept.size());
	for (const std::string& d : dropped) std::printf("  dropped: %s\n", d.c_str());
	for (const std::string& d : dropped) {
		std::string t = d.substr(1, d.find('/', 1) == std::string::npos ? std::string::npos : d.find('/', 1) - 1);
		CHECK(install::isJunkRoot(t) || install::isSystemRoot(t) || install::isOwnRoot(d) || d == "/" || d == "/apps");
	}
	CHECK(kept.count("/MCBACKUP") && kept.count("/WiiFlow") && kept.count("/Snes9xRX"));
	CHECK(!kept.count("/__MACOSX") && !kept.count("/private") && !kept.count("/apps/OpenShop"));
	// Every kept hint is a valid entry name once the leading slash is gone.
	for (const std::string& k : kept) {
		if (!nameOk(k.substr(1)) ) std::printf("  kept hint that validateEntryName refuses: %s\n", k.c_str());
	}
}

static void testSlugPaths() {
	const char* bad[] = {"../x", ".", "..", "a/b", "sd:x"};
	for (const char* s : bad) {
		CHECK(!isValidSlug(s));
		if (std::string(s).find('/') == std::string::npos || std::string(s) == "../x") CHECK(!nameOk(std::string("apps/") + s));
	}
	CHECK(isValidSlug("WiiMC") && nameOk("apps/WiiMC/boot.dol"));
}

static void testVersions() {
	using install::VersionRelation;
	using R = VersionRelation;
	auto cmp = [](const char* a, const char* b) { return install::compareVersions(a, b); };
	CHECK(cmp("1.2", "1.10") == R::CatalogNewer);
	CHECK(cmp("1.10", "1.2") == R::CatalogOlder);
	CHECK(cmp("v1.2", "1.2") == R::Same);
	CHECK(cmp("V1.2", "v1.2") == R::Same);
	CHECK(cmp("1.2.0", "1.2") == R::Same);
	CHECK(cmp("1.2", "1.2.0.0") == R::Same);
	CHECK(cmp("1.2", "1.2.1") == R::CatalogNewer);
	CHECK(cmp("1.2.1", "1.2") == R::CatalogOlder);
	CHECK(cmp(" 2.0 ", "2.0") == R::Same);
	CHECK(cmp("\t2.0\r\n", " v2.0") == R::Same);
	CHECK(cmp("4.0 r1283", "4.0 r1290") == R::Different);
	CHECK(cmp("4.0 r1283", "4.0 R1283") == R::Same);
	CHECK(cmp("", "") == R::Same);
	CHECK(cmp("  ", "") == R::Same);
	CHECK(cmp("", "1.0") == R::Different);
	CHECK(cmp("1.0", "") == R::Different);
	CHECK(cmp("Beta", "beta") == R::Same);
	CHECK(cmp("beta", "rc1") == R::Different);
	CHECK(cmp("1.0", "1.0b") == R::Different);
	CHECK(cmp("1.0", "1..0") == R::Different);
	CHECK(cmp("1.", "1") == R::Different);
	CHECK(cmp("01.2", "1.2") == R::Same);
	CHECK(cmp("99999999999999999999999.1", "99999999999999999999998.9") == R::CatalogOlder);
	CHECK(cmp("1", "2") == R::CatalogNewer && cmp("10", "9") == R::CatalogOlder);
	CHECK(cmp("v", "v") == R::Same && cmp("v", "1") == R::Different);
	CHECK(cmp("vista", "ista") == R::Different);
}

static void testMetaXml() {
	using install::parseMetaXml;
	install::MetaInfo m = parseMetaXml("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n<app version=\"1\">\r\n"
	                                   "  <name>Wii Donut</name>\r\n  <coder>x</coder>\r\n  <version>1.2.3</version>\r\n</app>\r\n");
	CHECK(m.hasName && m.name == "Wii Donut" && m.hasVersion && m.version == "1.2.3");
	// M5 H6b: neither the bytes nor an entity for a button's mark get through to a name or a version shown on screen.
	m = parseMetaXml("<app><name>A\xEF\xB7\x92&#xFDD1;B</name><version>&#64976;2</version></app>");
	CHECK(m.name == "AB" && m.version == "2");
	CHECK(install::shownName("x\xEF\xB7\x92y") == "xy" && install::shownName("\xEF\xB7\xE2\x80\x8B\x92y") == "y");
	CHECK(install::versionLabel("1\xEF\xB7\x92.0") == "v1.0");
	m = parseMetaXml("<app><name>A</name><version>2</version></app>"); // no declaration
	CHECK(m.name == "A" && m.version == "2");
	m = parseMetaXml("<app><name>Tom & Jerry &amp; Co &lt;3 &#65;&#x42; &bogus; &</name><version>1&2</version></app>");
	CHECK(m.name == "Tom & Jerry & Co <3 AB &bogus; &" && m.version == "1&2");
	m = parseMetaXml("<app><name>Only</name></app>"); // missing version
	CHECK(m.hasName && m.name == "Only" && !m.hasVersion && m.version.empty());
	m = parseMetaXml("<app><name>Trunc</name><version>1.0");
	CHECK(m.name == "Trunc" && m.hasVersion && m.version == "1.0");
	m = parseMetaXml("<app><name>Trunc</name><vers");
	CHECK(m.hasName && !m.hasVersion);
	m = parseMetaXml("<app><name>Unclosed<version>3</version>");
	CHECK(m.name == "Unclosed" && m.version == "3");
	m = parseMetaXml("<app><name><![CDATA[A <b> & c]]></name><version><![CDATA[1.0]]></version></app>");
	CHECK(m.name == "A <b> & c" && m.version == "1.0");
	m = parseMetaXml("<name><![CDATA[never closed");
	CHECK(m.name == "never closed");
	m = parseMetaXml("<app><!-- <version>9</version> --><NAME lang=\"en\">  Mixed Case \n</NAME><Version>4</Version></app>");
	CHECK(m.name == "Mixed Case" && m.version == "4");
	m = parseMetaXml("<app><namespace>x</namespace><name/><name>Real</name><version></version><version>5</version></app>");
	CHECK(m.name == "Real" && m.version == "5");
	m = parseMetaXml("<app><!-- never closed <name>x</name>");
	CHECK(!m.hasName && !m.hasVersion);
	CHECK(!parseMetaXml("").hasName && !parseMetaXml("<").hasName && !parseMetaXml("<name").hasName && !parseMetaXml("<name>").hasName);
	CHECK(!parseMetaXml(std::string_view("\0\0\0", 3)).hasName);
	CHECK(!parseMetaXml("<name>   </name>").hasName);
	// Control characters, invalid UTF-8, entities for controls.
	m = parseMetaXml(std::string("<name>a\x01" "b\xff" "c&#1;d\xc3\xa9</name>"));
	CHECK(m.name == "a b?c d\xc3\xa9");
	// Length cap on a UTF-8 boundary, and the input cap.
	m = parseMetaXml("<name>" + std::string(300, 'x') + "</name>");
	CHECK(m.name.size() == install::kMaxMetaFieldBytes);
	std::string eu;
	for (int i = 0; i < 200; i++) eu += "\xc3\xa9";
	m = parseMetaXml("<name>" + eu + "</name>");
	CHECK(m.name.size() == 256 && m.name.size() % 2 == 0 && m.name.substr(0, 2) == "\xc3\xa9");
	m = parseMetaXml("<name>a</name>" + std::string(install::kMaxMetaXmlBytes, ' ') + "<version>9</version>");
	CHECK(m.hasName && !m.hasVersion);
	// A big hostile blob of '<' and '&' finishes quickly and returns nothing.
	m = parseMetaXml(std::string(100000, '<') + std::string(100000, '&'));
	CHECK(!m.hasName && !m.hasVersion);
	m = parseMetaXml("<name>" + std::string(100000, '&'));
	CHECK(m.hasName);
}

// ---- Increment 5: manifests and journal ---------------------------------------------------------------------------------
namespace fs = std::filesystem;
using namespace install;

struct RecTemp {
	std::string path;
	RecTemp() { char t[] = "/tmp/openshop-records-XXXXXX"; path = mkdtemp(t); }
	~RecTemp() { std::error_code ec; fs::remove_all(path, ec); }
};

static void put(const std::string& p, const std::string& body) {
	fs::create_directories(fs::path(p).parent_path());
	std::ofstream(p, std::ios::binary) << body;
}
static bool has(const std::string& p) { std::error_code ec; return fs::exists(p, ec); }

static Manifest sampleManifest(const std::string& slug = "wiimc") {
	Manifest m;
	m.slug = slug;
	m.device = "sd";
	m.version = "1.2.3";
	m.installedAt = 1700000000;
	m.archiveMd5 = "0123456789abcdef0123456789abcdef";
	ManifestDir d;
	d.path = "apps/WiiMC";
	d.created = true;
	d.files = {{"apps/WiiMC/boot.dol"}, {"apps/WiiMC/skins/a.png"}};
	d.createdSubdirs = {{"apps/WiiMC/skins"}};
	m.dirs.push_back(d);
	m.files = {{"config/wiimc/x.ini", false}, {"config/shared.ini", true}};
	m.createdDirs = {{"config"}, {"config/wiimc"}};
	validateManifest(m);
	return m;
}

static Journal sampleJournal(JournalPhase ph) {
	Journal j;
	j.phase = ph;
	j.jobId = 7;
	j.kind = JournalKind::Update;
	j.slug = "wiimc";
	j.device = "usb";
	j.stagingDir = stagingRelPath(7);
	if (ph == JournalPhase::Commit) {
		j.ops = {
		    {OpType::ParkDir, "apps/WiiMC", "apps/OpenShop/staging/7/old/apps/WiiMC", false, false},
		    {OpType::RenameDir, "apps/WiiMC", "apps/OpenShop/staging/7/root/apps/WiiMC", false, false},
		    {OpType::RestoreFile, "apps/WiiMC/user.cfg", "apps/OpenShop/staging/7/old/apps/WiiMC/user.cfg", false, false},
		    {OpType::Mkdir, "config/wiimc", "", false, true},
		    {OpType::ParkFile, "config/wiimc/x.ini", "apps/OpenShop/staging/7/old/config/wiimc/x.ini", false, false},
		    {OpType::WriteFile, "config/wiimc/x.ini", "apps/OpenShop/staging/7/root/config/wiimc/x.ini", true, false},
		    {OpType::WriteManifest, "apps/OpenShop/installed/wiimc.json", "apps/OpenShop/staging/7/manifest.json", false, false},
		};
		j.step = 3;
	}
	return j;
}

static Journal sampleInstallJournal() {
	Journal j;
	j.phase = JournalPhase::Commit;
	j.jobId = 9;
	j.kind = JournalKind::Install;
	j.slug = "foo";
	j.device = "sd";
	j.stagingDir = stagingRelPath(9);
	j.ops = {
	    {OpType::RenameDir, "apps/foo", "apps/OpenShop/staging/9/root/apps/foo", false, false},
	    {OpType::Mkdir, "config", "", false, false},
	    {OpType::Mkdir, "config/foo", "", false, true},
	    {OpType::Mkdir, "apps/foo/sub", "", false, true},
	    {OpType::WriteFile, "config/foo/a.ini", "apps/OpenShop/staging/9/root/config/foo/a.ini", false, false},
	    {OpType::ParkFile, "config/shared.ini", "apps/OpenShop/staging/9/old/config/shared.ini", false, false},
	    {OpType::WriteFile, "config/shared.ini", "apps/OpenShop/staging/9/root/config/shared.ini", true, false},
	    {OpType::WriteManifest, "apps/OpenShop/installed/foo.json", "apps/OpenShop/staging/9/manifest.json", false, false},
	};
	j.step = 2;
	return j;
}

static void testManifestRoundTrip() {
	RecTemp t;
	Manifest m = sampleManifest();
	CHECK(saveManifest(t.path, m));
	CHECK(has(t.path + "/apps/OpenShop/installed/wiimc.json"));
	CHECK(!has(t.path + "/apps/OpenShop/installed/wiimc.json.tmp"));
	ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
	CHECK(l.status == LoadStatus::Ok);
	const Manifest& r = l.manifest;
	CHECK(r.slug == "wiimc" && r.device == "sd" && r.version == "1.2.3" && r.installedAt == 1700000000);
	CHECK(r.archiveMd5 == m.archiveMd5);
	CHECK(r.dirs.size() == 1 && r.dirs[0].path == "apps/WiiMC" && r.dirs[0].created && !r.dirs[0].adopted && r.dirs[0].valid);
	CHECK(r.dirs[0].files.size() == 2 && r.dirs[0].files[1].path == "apps/WiiMC/skins/a.png" && r.dirs[0].files[1].valid);
	CHECK(r.dirs[0].createdSubdirs.size() == 1 && r.dirs[0].createdSubdirs[0].path == "apps/WiiMC/skins");
	CHECK(r.files.size() == 2 && r.files[0].path == "config/wiimc/x.ini" && !r.files[0].preexisting && r.files[1].preexisting);
	CHECK(r.createdDirs.size() == 2 && r.createdDirs[1].path == "config/wiimc");
	// A save over an existing record replaces it and leaves no tmp or bak.
	m.version = "2.0";
	CHECK(saveManifest(t.path, m));
	CHECK(loadManifest(t.path, "wiimc", "sd").manifest.version == "2.0");
	CHECK(!has(t.path + "/apps/OpenShop/installed/wiimc.json.tmp") && !has(t.path + "/apps/OpenShop/installed/wiimc.json.bak"));
	// Case-insensitive lookup is not needed, but a slug that is not valid never touches the disk.
	CHECK(loadManifest(t.path, "../x", "sd").status == LoadStatus::Missing);
	CHECK(loadManifest(t.path, "nothere", "sd").status == LoadStatus::Missing);
	CHECK(removeManifest(t.path, "wiimc"));
	CHECK(loadManifest(t.path, "wiimc", "sd").status == LoadStatus::Missing);
	// Save refuses what could never load.
	Manifest bad = sampleManifest();
	bad.slug = "../x";
	CHECK(!saveManifest(t.path, bad));
	bad = sampleManifest();
	bad.device = "floppy";
	CHECK(!saveManifest(t.path, bad));
	bad = sampleManifest();
	bad.archiveMd5 = "zz";
	CHECK(!saveManifest(t.path, bad));
	CHECK(!has(t.path + "/apps/OpenShop/installed/x.json"));
}

static void testManifestCorrupt() {
	const std::string good = manifestToJson(sampleManifest());
	CHECK(parseManifest(good).ok);
	// Truncation at every length is rejected or (for a prefix that is a whole object) never crashes.
	int accepted = 0;
	for (size_t n = 0; n < good.size(); n++) if (parseManifest(good.substr(0, n)).ok) accepted++;
	CHECK(accepted == 0);
	auto bad = [](std::string_view text) { return !parseManifest(text).ok; };
	CHECK(bad(""));
	CHECK(bad("[]"));
	CHECK(bad("null"));
	CHECK(bad("{}"));
	CHECK(bad(R"({"formatVersion":1,"device":"sd"})"));                         // no slug
	CHECK(bad(R"({"formatVersion":2,"slug":"a","device":"sd"})"));              // unknown future version
	CHECK(bad(R"({"formatVersion":0,"slug":"a","device":"sd"})"));
	CHECK(bad(R"({"formatVersion":"1","slug":"a","device":"sd"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":7,"device":"sd"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"../x","device":"sd"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a/b","device":"sd"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"floppy"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":{}})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[1]})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":7}]})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a","files":[1]}]})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","files":["x"]})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","createdDirs":[[]]})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","version":5})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","installedAt":"now"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","installedAt":-1})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","archiveMd5":"xyz"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","slug":"b","device":"sd"})"));  // duplicate keys
	CHECK(bad(std::string(R"({"formatVersion":1,"slug":"a","device":"sd","version":")") + std::string(300, 'v') + "\"}"));
	CHECK(bad(std::string(R"({"formatVersion":1,"slug":"a","device":"sd","files":[{"path":")") + std::string(2000, 'p') + "\"}]}"));
	// Minimal and lenient forms are fine: an unknown field is ignored, optional fields default.
	ManifestParse p = parseManifest(R"({"formatVersion":1,"slug":"a","device":"usb","future":{"x":[1,2]},"dirs":[{"path":"apps/a"}],"archiveMd5":"0123456789ABCDEF0123456789ABCDEF"})");
	CHECK(p.ok && p.manifest.device == "usb" && p.manifest.dirs.size() == 1 && p.manifest.archiveMd5 == "0123456789abcdef0123456789abcdef");
	// At least one dirs[] entry is required (L4).
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd"})"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[]})"));
	// The flags are lenient and read as the safe value on a wrong type (L6): created/adopted false, preexisting true.
	p = parseManifest(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a","created":"yes","adopted":1}],"files":[{"path":"config/a/x","preexisting":1},{"path":"config/a/y","preexisting":false}]})");
	CHECK(p.ok && !p.manifest.dirs[0].created && !p.manifest.dirs[0].adopted && p.manifest.files[0].preexisting && !p.manifest.files[1].preexisting);
	// Two dirs entries for one folder, also across case and accents, are refused (the nice-to-have dedupe).
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a"},{"path":"apps/A"}]})"));
	CHECK(bad(std::string(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/\u00c9clair"},{"path":"apps/\u00e9clair"}]})")));
	// An unknown field inside a dir and a file entry is ignored too; adopted of the wrong type reads false; a missing
	// "preexisting" reads true (never remove what we cannot vouch for).
	p = parseManifest(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a","created":false,"adopted":"yes","extra":1,"files":["apps/a/boot.dol"]}],"files":[{"path":"config/a/x"}]})");
	CHECK(p.ok && !p.manifest.dirs[0].adopted && !p.manifest.dirs[0].created && p.manifest.dirs[0].createdSubdirs.empty());
	CHECK(p.ok && p.manifest.files[0].preexisting);
	p = parseManifest(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a","adopted":true}]})");
	CHECK(p.ok && p.manifest.dirs[0].adopted);
	// Hostile shapes: deep nesting is refused before jansson recurses, a huge array is capped, a NUL escape is refused.
	CHECK(bad(std::string(100000, '[')));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","x":)" + std::string(50, '[') + std::string(50, ']') + "}"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","version":"a\u0000b"})"));
	{
		std::string many = R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a"}],"createdDirs":[)";
		for (size_t i = 0; i <= kMaxManifestPaths; i++) many += i ? ",\"c\"" : "\"c\"";
		many += "]}";
		CHECK(bad(many));
		std::string ok = R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a"}],"createdDirs":[)";
		for (size_t i = 0; i < kMaxManifestPaths; i++) ok += i ? ",\"c\"" : "\"c\"";
		ok += "]}";
		CHECK(parseManifest(ok).ok);
	}
	CHECK(bad(std::string(kMaxManifestBytes + 1, ' ')));
	// Binary garbage.
	std::string junk;
	for (int i = 0; i < 4096; i++) junk += (char)((i * 131 + 7) & 0xff);
	CHECK(bad(junk));

	// On disk: oversize, garbage, wrong slug and a directory in place of the file all give Corrupt, never a crash.
	RecTemp t;
	const std::string dir = t.path + "/apps/OpenShop/installed/";
	put(dir + "big.json", std::string(kMaxManifestBytes + 1, ' '));
	CHECK(loadManifest(t.path, "big", "sd").status == LoadStatus::Corrupt);
	put(dir + "junk.json", junk);
	CHECK(loadManifest(t.path, "junk", "sd").status == LoadStatus::Corrupt);
	put(dir + "other.json", manifestToJson(sampleManifest("wiimc")));
	CHECK(loadManifest(t.path, "other", "sd").status == LoadStatus::Corrupt);
	fs::create_directories(dir + "dirrec.json");
	CHECK(loadManifest(t.path, "dirrec", "sd").status == LoadStatus::Corrupt);
}

static void testManifestPathFlags() {
	Manifest m = sampleManifest();
	m.dirs.push_back({"apps/OpenShop", true, false, {{"apps/OpenShop/x"}}, {}, true});
	m.dirs.push_back({"apps/../x", true, false, {{"apps/../x/y"}}, {}, true});
	m.dirs.push_back({"apps/ok", true, false, {{"apps/ok/boot.dol"}, {"apps/other/boot.dol"}, {"apps/ok/../../x"}, {"apps/OK2/x"}, {"apps/ok/CON.txt"}}, {{"apps/ok"}}, true});
	m.files.push_back({"private/x", false, true});
	m.files.push_back({"apps/foo/x", false, true});
	m.files.push_back({"a\\b", false, true});
	m.files.push_back({"sd:/x", false, true});
	m.files.push_back({"/etc/x", false, true});
	m.createdDirs.push_back({"title"});
	m.createdDirs.push_back({"config/"});
	m.files.push_back({"boot.elf", false, true});     // a file directly in the device root: two segments are required
	m.files.push_back({"autoexec.bin", false, true});
	m.dirs[0].files.push_back({"apps"});
	validateManifest(m);
	CHECK(m.dirs[0].valid);
	CHECK(!m.dirs[1].valid && !m.dirs[1].files[0].valid);   // own folder
	CHECK(!m.dirs[2].valid && !m.dirs[2].files[0].valid);   // traversal
	CHECK(m.dirs[3].valid && m.dirs[3].files[0].valid);
	CHECK(!m.dirs[3].files[1].valid && !m.dirs[3].files[2].valid && !m.dirs[3].files[3].valid && !m.dirs[3].files[4].valid);
	CHECK(!m.dirs[3].createdSubdirs[0].valid);              // not strictly below its own dir
	CHECK(m.files[0].valid && m.files[1].valid);
	for (size_t i = 2; i < m.files.size(); i++) CHECK(!m.files[i].valid);
	CHECK(m.files[m.files.size() - 1].path == "autoexec.bin" && !isOutsideFilePath("boot.elf") && isOutsideFilePath("config/x"));
	CHECK(isOutsidePath("config") && isOutsidePath("boot.elf") && !isTargetFilePath("boot.elf") && isTargetFilePath("apps/a/boot.dol"));
	CHECK(!m.dirs[0].files.back().valid);
	CHECK(m.createdDirs[0].valid && m.createdDirs[1].valid && !m.createdDirs[2].valid && !m.createdDirs[3].valid);
	// Kept as data: a round trip keeps the entries and they come back flagged.
	RecTemp t;
	CHECK(saveManifest(t.path, m));
	ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
	CHECK(l.status == LoadStatus::Ok);
	CHECK(l.manifest.files.size() == m.files.size() && l.manifest.files[4].path == "a\\b" && !l.manifest.files[4].valid);
	CHECK(l.manifest.dirs.size() == 4 && !l.manifest.dirs[1].valid && l.manifest.dirs[3].valid);
	// Invalid paths DO answer the ownership queries since Increment 12 (review M4): an entry that fails the path rules is still a statement of the record, and
	// ignoring it could only ever lose a file (Delete never ACTS on an invalid path; that is the planner's rule, tested in delete_test).
	std::vector<Manifest> all{l.manifest};
	CHECK(manifestsReferencing(all, "private/x").size() == 1);
	CHECK(manifestsReferencing(all, "apps/OpenShop/x").size() == 1);
	CHECK(dirOwners(all, "apps/OpenShop").size() == 1);
	CHECK(manifestsReferencing(all, "config/shared.ini").size() == 1);
}

static void testManifestQueries() {
	Manifest a = sampleManifest("wiimc");
	Manifest b = sampleManifest("other");
	b.dirs.clear();
	b.dirs.push_back({"apps/wiimc", false, false, {{"apps/wiimc/boot.dol"}}, {}, true});
	b.files = {{"config/shared.ini", true}};
	b.createdDirs.clear();
	Manifest c = sampleManifest("third");
	c.dirs.clear();
	c.files = {{"Config/Third/y.ini", false}};
	c.createdDirs = {{"config/third"}};
	validateManifest(b);
	validateManifest(c);
	std::vector<Manifest> all{a, b, c};
	std::vector<std::string> r = manifestsReferencing(all, "config/shared.ini");
	CHECK(r.size() == 2 && r[0] == "wiimc" && r[1] == "other");
	CHECK(manifestsReferencing(all, "CONFIG/Shared.INI", "wiimc") == std::vector<std::string>{"other"});
	CHECK(manifestsReferencing(all, "config/third/y.ini") == std::vector<std::string>{"third"});
	CHECK(manifestsReferencing(all, "config/nothing").empty());
	CHECK(manifestsReferencing(all, "apps/WiiMC/skins") == std::vector<std::string>{"wiimc"}); // a created subdir counts
	CHECK(manifestsReferencing(all, "config") == std::vector<std::string>{"wiimc"});           // a created dir counts
	r = dirOwners(all, "apps/WiiMC");
	CHECK(r.size() == 2 && r[0] == "wiimc" && r[1] == "other"); // "other" lists apps/wiimc
	CHECK(dirOwners(all, "apps/wiimc", "WIIMC") == std::vector<std::string>{"other"});
	CHECK(dirOwners(all, "apps/none").empty());
	CHECK(dirOwners(all, "apps/WiiMC/skins").empty()); // not a dir entry

	// listManifests over a device: good ones, a corrupt one, junk names, a lone .bak, a journal that is not a manifest.
	RecTemp t;
	CHECK(!listManifests(t.path, "sd").listed);
	CHECK(saveManifest(t.path, a) && saveManifest(t.path, b));
	const std::string dir = t.path + "/apps/OpenShop/installed/";
	put(dir + "broken.json", "{\"formatVersion\":");
	put(dir + "notes.txt", "hi");
	put(dir + "x.json.tmp", "half");
	put(dir + ".json", "{}");
	put(dir + "bad name.json", "{}");
	put(dir + ".journal", manifestToJson(a)); // not a manifest, not listed
	put(dir + "onlybak.json.bak", manifestToJson(sampleManifest("onlybak")));
	put(dir + "wiimc.json.bak", manifestToJson(sampleManifest("wiimc"))); // stale; the .json wins
	ManifestList ml = listManifests(t.path, "sd");
	CHECK(ml.listed && !ml.truncated);
	CHECK(ml.manifests.size() == 3);
	CHECK(ml.corrupt.size() == 1 && ml.corrupt[0] == "broken");
	std::set<std::string> slugs;
	for (const Manifest& m : ml.manifests) slugs.insert(m.slug);
	CHECK(slugs == std::set<std::string>({"wiimc", "other", "onlybak"}));
	// Many files: capped, not unbounded.
	RecTemp t2;
	for (size_t i = 0; i < kMaxManifestsPerDevice + 5; i++) put(t2.path + "/apps/OpenShop/installed/s" + std::to_string(i) + ".json", "x");
	ml = listManifests(t2.path, "sd");
	CHECK(ml.truncated && ml.manifests.size() + ml.corrupt.size() == kMaxManifestsPerDevice);
}

static void testMergeForUpdate() {
	Manifest old = sampleManifest("wiimc");
	old.dirs[0].files.push_back({"apps/WiiMC/dropped.bin"});
	old.dirs[0].createdSubdirs.push_back({"apps/WiiMC/olddir"});
	old.files.push_back({"config/wiimc/dropped.ini", false});
	old.createdDirs.push_back({"config/olddir"});
	old.dirs.push_back({"apps/WiiMC2", true, false, {{"apps/WiiMC2/boot.dol"}}, {}, true});
	validateManifest(old);

	Manifest neu;
	neu.slug = "wiimc";
	neu.device = "sd";
	neu.version = "2.0";
	neu.installedAt = 1800000000;
	neu.archiveMd5 = "ffffffffffffffffffffffffffffffff";
	// The update thinks it found the folder (created=false) and the file pre-existing; the old values win.
	neu.dirs.push_back({"apps/wiimc", false, false, {{"apps/wiimc/boot.dol"}, {"apps/wiimc/new.dat"}}, {{"apps/wiimc/skins"}}, true});
	neu.files = {{"config/wiimc/x.ini", true, true}, {"config/new.ini", false, true}};
	neu.createdDirs = {{"config/newdir"}};
	validateManifest(neu);

	Manifest m = mergeForUpdate(&old, neu);
	CHECK(m.version == "2.0" && m.installedAt == 1800000000 && m.archiveMd5 == neu.archiveMd5 && m.slug == "wiimc");
	CHECK(m.dirs.size() == 2); // apps/wiimc (merged with the old apps/WiiMC) and the old apps/WiiMC2 kept whole
	const ManifestDir& d = m.dirs[0];
	CHECK(d.path == "apps/wiimc" && d.created && !d.adopted);                  // old created kept
	std::vector<std::string> files;
	for (const ManifestPath& f : d.files) files.push_back(f.path);
	CHECK((files == std::vector<std::string>{"apps/wiimc/boot.dol", "apps/wiimc/new.dat", "apps/WiiMC/skins/a.png", "apps/WiiMC/dropped.bin"}));
	CHECK(d.createdSubdirs.size() == 2 && d.createdSubdirs[0].path == "apps/wiimc/skins" && d.createdSubdirs[1].path == "apps/WiiMC/olddir");
	CHECK(m.dirs[1].path == "apps/WiiMC2" && m.dirs[1].created);
	CHECK(m.files.size() == 4);
	bool sawX = false, sawDropped = false, sawNew = false;
	for (const ManifestFile& f : m.files) {
		if (f.path == "config/wiimc/x.ini") { sawX = true; CHECK(!f.preexisting); } // old false beats new true
		if (f.path == "config/wiimc/dropped.ini") sawDropped = true;
		if (f.path == "config/new.ini") { sawNew = true; CHECK(!f.preexisting); }
	}
	CHECK(sawX && sawDropped && sawNew);
	// "config/shared.ini" was only in old (preexisting) and is kept as listed, preexisting intact.
	bool shared = false;
	for (const ManifestFile& f : m.files) if (f.path == "config/shared.ini") shared = f.preexisting;
	CHECK(shared);
	std::vector<std::string> cd;
	for (const ManifestPath& p : m.createdDirs) cd.push_back(p.path);
	CHECK((cd == std::vector<std::string>{"config/newdir", "config", "config/wiimc", "config/olddir"}));
	// adopted and created are kept from old when old had adopted.
	old.dirs[0].created = false;
	old.dirs[0].adopted = true;
	m = mergeForUpdate(&old, neu);
	CHECK(!m.dirs[0].created && m.dirs[0].adopted);
	// Merging twice is stable (idempotent on the lists).
	Manifest m2 = mergeForUpdate(&m, neu);
	CHECK(m2.dirs[0].files.size() == m.dirs[0].files.size() && m2.files.size() == m.files.size() && m2.createdDirs.size() == m.createdDirs.size());

	// No old manifest (update over a folder OpenShop didn't install).
	Manifest n2;
	n2.slug = "wiimc";
	n2.device = "sd";
	n2.dirs.push_back({"apps/WiiMC", true, false, {{"apps/WiiMC/boot.dol"}}, {{"apps/WiiMC/newsub"}}, true});
	n2.dirs.push_back({"apps/OtherApp", true, true, {{"apps/OtherApp/boot.dol"}}, {}, true});
	n2.files = {{"config/wiimc/x.ini", true, true}};
	m = mergeForUpdate(nullptr, n2);
	CHECK(m.dirs.size() == 2);
	CHECK(!m.dirs[0].created && m.dirs[0].adopted);   // the app's own folder (name == slug, case-insensitive)
	CHECK(!m.dirs[1].created && !m.dirs[1].adopted);  // a replaced different-app folder
	CHECK(m.dirs[0].files.size() == 1 && m.dirs[0].createdSubdirs.size() == 1 && m.files.size() == 1 && m.files[0].preexisting);
	// The adopted flag survives a save, a load and a later merge with old.
	RecTemp t;
	CHECK(saveManifest(t.path, m));
	ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
	CHECK(l.status == LoadStatus::Ok && l.manifest.dirs[0].adopted && !l.manifest.dirs[0].created && !l.manifest.dirs[1].adopted);
	Manifest m3 = mergeForUpdate(&l.manifest, n2);
	CHECK(m3.dirs[0].adopted && !m3.dirs[0].created && !m3.dirs[1].adopted);
	// A hostile old manifest with the same file listed 40000 times merges quickly (no quadratic scan).
	Manifest big = old;
	for (int i = 0; i < 30000; i++) big.files.push_back({"config/big/f" + std::to_string(i), false, true});
	m = mergeForUpdate(&big, neu);
	CHECK(m.files.size() >= 30000);
}

// ---- crash-safe writes --------------------------------------------------------------------------------------------------
static int g_renameCalls = 0;
static int g_failAtRename = 0;
static int renameFailAt(const char* a, const char* b) {
	g_renameCalls++;
	if (g_failAtRename && g_renameCalls >= g_failAtRename) return -1; // from call N on: a dead medium
	return std::rename(a, b);
}
// libfat: cannot rename over an existing file.
static int renameLikeFat(const char* a, const char* b) {
	g_renameCalls++;
	if (g_failAtRename && g_renameCalls == g_failAtRename) return -1;
	if (has(b)) return -1;
	return std::rename(a, b);
}
static int renameExitAt(const char* a, const char* b) {
	if (++g_renameCalls == g_failAtRename) _Exit(0); // power cut right before this rename
	if (has(b)) return -1;
	return std::rename(a, b);
}
static size_t shortWrite(const void* d, size_t n, std::FILE* f) { return std::fwrite(d, 1, n / 2, f); }
static bool failingFsync(std::FILE*) { return false; }
static int g_fsyncCalls = 0;
static bool countingFsync(std::FILE* f) { g_fsyncCalls++; return fsyncFile(f); }

static bool runForked(void (*body)()) {
	pid_t pid = fork();
	if (pid == 0) { body(); _Exit(1); } // _Exit(0) inside means "the cut happened"
	int st = 0;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static std::string g_crashRoot;
static void crashSave() {
	FileOps ops;
	ops.rename = renameExitAt;
	Manifest m = sampleManifest();
	m.version = "NEW";
	saveManifest(g_crashRoot, m, ops);
}

static void testRecordWrites() {
	RecTemp t;
	const std::string rec = t.path + "/apps/OpenShop/installed/wiimc.json";
	Manifest m = sampleManifest();
	CHECK(saveManifest(t.path, m));
	// fsync happens before the rename.
	{
		FileOps ops;
		ops.fsync = countingFsync;
		g_fsyncCalls = 0;
		m.version = "fsynced";
		CHECK(saveManifest(t.path, m, ops) && g_fsyncCalls == 1);
		CHECK(loadManifest(t.path, "wiimc", "sd").manifest.version == "fsynced");
	}
	// A failed fsync, a short write and a failed rename each leave the previous record intact and no tmp behind.
	m.version = "NEW";
	{
		FileOps ops;
		ops.fsync = failingFsync;
		CHECK(!saveManifest(t.path, m, ops));
	}
	{
		FileOps ops;
		ops.write = shortWrite;
		CHECK(!saveManifest(t.path, m, ops));
	}
	{
		FileOps ops;
		ops.rename = renameFailAt;
		g_renameCalls = 0;
		g_failAtRename = 1;
		CHECK(!saveManifest(t.path, m, ops));
		g_failAtRename = 0;
	}
	CHECK(loadManifest(t.path, "wiimc", "sd").manifest.version == "fsynced");
	CHECK(!has(rec + ".tmp"));

	// libfat dance: the old record is parked as .bak, then the new one renamed in. Fail the second rename: the old one is back.
	{
		FileOps ops;
		ops.rename = renameLikeFat;
		g_renameCalls = 0;
		g_failAtRename = 3; // 1: tmp->rec fails (exists), 2: rec->bak, 3: tmp->rec
		CHECK(!saveManifest(t.path, m, ops));
		g_failAtRename = 0;
		CHECK(loadManifest(t.path, "wiimc", "sd").manifest.version == "fsynced");
		g_renameCalls = 0;
		CHECK(saveManifest(t.path, m, ops)); // and it works when nothing fails
		CHECK(loadManifest(t.path, "wiimc", "sd").manifest.version == "NEW");
		CHECK(!has(rec + ".bak") && !has(rec + ".tmp"));
	}

	// A real cut (forked child exits right before a rename). Cut 1: before the first rename, a complete tmp is left, and the
	// record is the old one. Cut 3 (the dance): record parked as .bak, nothing under the real name; the loader finds the .bak.
	g_crashRoot = t.path;
	for (int cut : {1, 2, 3}) {
		RecTemp t2;
		g_crashRoot = t2.path;
		Manifest old = sampleManifest();
		old.version = "OLD";
		CHECK(saveManifest(t2.path, old));
		g_renameCalls = 0;
		g_failAtRename = cut;
		CHECK(runForked(crashSave));
		g_failAtRename = 0;
		const std::string r2 = t2.path + "/apps/OpenShop/installed/wiimc.json";
		ManifestLoad l = loadManifest(t2.path, "wiimc", "sd");
		CHECK(l.status == LoadStatus::Ok);
		CHECK(l.manifest.version == "OLD");
		CHECK(l.fromBackup == (cut == 3));
		CHECK(has(r2 + ".tmp"));               // the half-done save is left over, never under the real name
		CHECK(!has(r2) == (cut == 3));
		ManifestList ml = listManifests(t2.path, "sd");
		CHECK(ml.manifests.size() == 1 && ml.corrupt.empty() && ml.manifests[0].version == "OLD");
		// The next save cleans up and wins.
		Manifest nx = old;
		nx.version = "AFTER";
		CHECK(saveManifest(t2.path, nx));
		CHECK(loadManifest(t2.path, "wiimc", "sd").manifest.version == "AFTER" && !has(r2 + ".bak") && !has(r2 + ".tmp"));
	}
	// A partial record under the real name (a medium that lied) is Corrupt, and a leftover half .tmp does not matter.
	put(rec, manifestToJson(sampleManifest()).substr(0, 60));
	CHECK(loadManifest(t.path, "wiimc", "sd").status == LoadStatus::Corrupt);
	CHECK(listManifests(t.path, "sd").corrupt.size() == 1);
	CHECK(removeManifest(t.path, "wiimc") && !has(rec));
}

static void testJournal() {
	for (JournalPhase ph : {JournalPhase::Start, JournalPhase::Commit}) {
		Journal j = sampleJournal(ph);
		CHECK(validateJournal(j).empty());
		RecTemp t;
		CHECK(loadJournal(t.path, "usb").status == LoadStatus::Missing);
		CHECK(saveJournal(t.path, j));
		CHECK(has(t.path + "/apps/OpenShop/installed/.journal"));
		JournalLoad l = loadJournal(t.path, "usb");
		CHECK(l.status == LoadStatus::Ok);
		const Journal& r = l.journal;
		CHECK(r.phase == ph && r.jobId == 7 && r.kind == JournalKind::Update && r.slug == "wiimc" && r.device == "usb");
		CHECK(r.stagingDir == "apps/OpenShop/staging/7");
		CHECK(r.ops.size() == j.ops.size() && r.step == j.step);
		for (size_t i = 0; i < j.ops.size(); i++) {
			CHECK(r.ops[i].type == j.ops[i].type && r.ops[i].path == j.ops[i].path && r.ops[i].other == j.ops[i].other);
			CHECK(r.ops[i].preexisting == j.ops[i].preexisting && r.ops[i].created == j.ops[i].created);
		}
		// Updating the step rewrites the file.
		if (ph == JournalPhase::Commit) {
			j.step = 5;
			CHECK(saveJournal(t.path, j));
			CHECK(loadJournal(t.path, "usb").journal.step == 5);
		}
		CHECK(removeJournal(t.path));
		CHECK(loadJournal(t.path, "usb").status == LoadStatus::Missing && !has(t.path + "/apps/OpenShop/installed/.journal.tmp"));
	}
	// Both kinds and a step of -1 (commit written, nothing done yet).
	Journal j = sampleJournal(JournalPhase::Commit);
	j.step = -1;
	CHECK(parseJournal(journalToJson(j)).ok);
	j.step = (int)j.ops.size() - 1;
	CHECK(parseJournal(journalToJson(j)).ok);
	j = sampleInstallJournal();
	CHECK(validateJournal(j).empty() && parseJournal(journalToJson(j)).ok);
	j.step = -1;
	CHECK(parseJournal(journalToJson(j)).ok);
}

static void testJournalCorrupt() {
	const Journal good = sampleJournal(JournalPhase::Commit);
	const std::string text = journalToJson(good);
	CHECK(parseJournal(text).ok);
	int accepted = 0;
	for (size_t n = 0; n < text.size(); n++) if (parseJournal(text.substr(0, n)).ok) accepted++;
	CHECK(accepted == 0);
	auto badJ = [&](Journal j) { return !validateJournal(j).empty(); };
	Journal j = good;
	j.jobId = -1;                     CHECK(badJ(j));
	j = good; j.slug = "../x";        CHECK(badJ(j));
	j = good; j.device = "nand";      CHECK(badJ(j));
	j = good; j.stagingDir = "apps/OpenShop/staging/8"; CHECK(badJ(j));
	j = good; j.stagingDir = "apps/OpenShop/staging/7/../x"; CHECK(badJ(j));
	j = good; j.stagingDir = "apps/foo";  CHECK(badJ(j));
	j = good; j.step = 7;             CHECK(badJ(j));
	j = good; j.step = -2;            CHECK(badJ(j));
	j = good; j.formatVersion = 2;    CHECK(badJ(j));
	j = sampleJournal(JournalPhase::Start); j.step = 0; CHECK(badJ(j));
	j = sampleJournal(JournalPhase::Start); j.ops.push_back(good.ops[0]); CHECK(badJ(j));
	// Op paths: escapes, system roots, another job's staging, wrong shapes.
	auto withOp = [&](JournalOp op) { Journal x = good; x.ops[0] = op; return validateJournal(x); };
	JournalOp op = good.ops[0];
	CHECK(withOp(op).empty());
	op = good.ops[0]; op.path = "../x";                        CHECK(!withOp(op).empty());
	op = good.ops[0]; op.path = "apps/OpenShop";               CHECK(!withOp(op).empty());
	op = good.ops[0]; op.path = "apps/foo/bar";                CHECK(!withOp(op).empty());   // a dir op needs apps/<dir>
	op = good.ops[0]; op.path = "private/x";                   CHECK(!withOp(op).empty());
	op = good.ops[0]; op.path = "/apps/foo";                   CHECK(!withOp(op).empty());
	op = good.ops[0]; op.path = "sd:/apps/foo";                CHECK(!withOp(op).empty());
	op = good.ops[0]; op.other = "apps/OpenShop/staging/8/old/x";   CHECK(!withOp(op).empty());
	op = good.ops[0]; op.other = "apps/OpenShop/staging/7";    CHECK(!withOp(op).empty());   // not strictly inside
	op = good.ops[0]; op.other = "apps/OpenShop/staging/7/../8/x"; CHECK(!withOp(op).empty());
	op = good.ops[0]; op.other = "apps/OpenShop/staging/7/a\\b";   CHECK(!withOp(op).empty());
	op = good.ops[0]; op.other = "";                           CHECK(!withOp(op).empty());
	op = good.ops[3]; op.other = "apps/OpenShop/staging/7/x";  CHECK(!withOp(op).empty());   // mkdir takes no other
	op = good.ops[3]; op.path = "title/x";                     CHECK(!withOp(op).empty());
	op = good.ops[6]; op.path = "apps/OpenShop/installed/other.json"; CHECK(!withOp(op).empty());
	op = good.ops[5]; op.path = "apps/OpenShop/installed/.journal"; CHECK(!withOp(op).empty());
	op = good.ops[5]; op.path = "apps/OpenShop/staging/7/x";   CHECK(!withOp(op).empty());
	// JSON level.
	auto badText = [](const std::string& s) { return !parseJournal(s).ok; };
	CHECK(badText("")); CHECK(badText("[]")); CHECK(badText("{}"));
	CHECK(badText(std::string(100000, '[')));
	CHECK(badText(std::string(kMaxJournalBytes + 1, ' ')));
	std::string t2 = text;
	auto swapIn = [&](const std::string& from, const std::string& to) {
		std::string s = t2;
		size_t p = s.find(from);
		if (p == std::string::npos) return std::string("?");
		return s.replace(p, from.size(), to);
	};
	CHECK(parseJournal(swapIn("\"formatVersion\":1", "\"formatVersion\":1,\"extra\":{\"a\":[1]}")).ok); // unknown field ignored
	CHECK(badText(swapIn("\"formatVersion\":1", "\"formatVersion\":2")));
	CHECK(badText(swapIn("\"phase\":\"commit\"", "\"phase\":\"done\"")));
	CHECK(badText(swapIn("\"kind\":\"update\"", "\"kind\":7")));
	CHECK(badText(swapIn("\"jobId\":7", "\"jobId\":\"7\"")));
	CHECK(badText(swapIn("\"op\":\"parkDir\"", "\"op\":\"format\"")));
	CHECK(badText(swapIn("\"step\":3", "\"step\":99")));
	CHECK(badText(swapIn("\"step\":3", "\"step\":\"3\"")));
	CHECK(badText(swapIn("\"ops\":[", "\"ops\":{},\"x\":[")));
	CHECK(badText(swapIn("\"preexisting\":true", "\"preexisting\":1")));
	CHECK(badText(swapIn("\"slug\":\"wiimc\"", "\"slug\":\"wiimc\",\"slug\":\"x\"")));
	{
		std::string many = R"({"formatVersion":1,"phase":"commit","jobId":7,"kind":"install","slug":"a","device":"sd","stagingDir":"apps/OpenShop/staging/7","step":-1,"ops":[)";
		for (size_t i = 0; i <= kMaxJournalOps; i++) many += i ? ",{\"op\":\"mkdir\",\"path\":\"c\"}" : "{\"op\":\"mkdir\",\"path\":\"c\"}";
		many += "]}";
		CHECK(badText(many));
	}
	// On disk: corrupt and oversized journals load as Corrupt (recovery must leave them), a lone .bak is found.
	RecTemp t;
	const std::string jp = t.path + "/apps/OpenShop/installed/.journal";
	put(jp, text.substr(0, text.size() / 2));
	CHECK(loadJournal(t.path, "usb").status == LoadStatus::Corrupt);
	put(jp, std::string(kMaxJournalBytes + 1, 'x'));
	CHECK(loadJournal(t.path, "usb").status == LoadStatus::Corrupt);
	std::remove(jp.c_str());
	put(jp + ".bak", text);
	JournalLoad l = loadJournal(t.path, "usb");
	CHECK(l.status == LoadStatus::Ok && l.fromBackup && l.journal.step == 3);
	CHECK(removeJournal(t.path) && !has(jp + ".bak"));
	// Save refuses an invalid journal and writes nothing.
	Journal bad = good;
	bad.ops[0].other = "elsewhere/x";
	CHECK(!saveJournal(t.path, bad) && !has(jp));
}

static std::string g_crashJRoot;
static void crashJournal() {
	FileOps ops;
	ops.rename = renameExitAt;
	Journal j = sampleJournal(JournalPhase::Commit);
	j.step = 6;
	saveJournal(g_crashJRoot, j, ops);
}

static void testJournalCrash() {
	for (int cut : {1, 2, 3}) {
		RecTemp t;
		g_crashJRoot = t.path;
		Journal start = sampleJournal(JournalPhase::Start);
		CHECK(saveJournal(t.path, start));
		g_renameCalls = 0;
		g_failAtRename = cut;
		CHECK(runForked(crashJournal));
		g_failAtRename = 0;
		// Whatever the cut, the journal is readable and is the old (start) or complete new (commit) one, never a hybrid.
		JournalLoad l = loadJournal(t.path, "usb");
		CHECK(l.status == LoadStatus::Ok);
		CHECK(l.journal.phase == JournalPhase::Start && l.journal.ops.empty());
		CHECK(l.fromBackup == (cut == 3));
	}
	// A short write or failed fsync on the commit-phase save keeps the start-phase journal.
	RecTemp t;
	CHECK(saveJournal(t.path, sampleJournal(JournalPhase::Start)));
	FileOps ops;
	ops.write = shortWrite;
	CHECK(!saveJournal(t.path, sampleJournal(JournalPhase::Commit), ops));
	ops = {};
	ops.fsync = failingFsync;
	CHECK(!saveJournal(t.path, sampleJournal(JournalPhase::Commit), ops));
	CHECK(loadJournal(t.path, "usb").journal.phase == JournalPhase::Start);
	CHECK(!has(t.path + "/apps/OpenShop/installed/.journal.tmp"));
}

// ---- review fixes: identity folding, shapes, caps, bindings, consistency, cuts ---------------------------------------------
static const std::string kEacute = "\xc3\xa9"; // e with acute
static const std::string kEcap = "\xc3\x89";   // E with acute

static std::string filesJson(const char* key, size_t n, const char* prefix) {
	std::string s;
	for (size_t i = 0; i < n; i++) s += std::string(i ? "," : "") + "\"" + prefix + std::to_string(i) + "\"";
	return std::string("\"") + key + "\":[" + s + "]";
}

static void testManifestUnicodeFold() {
	Manifest a = sampleManifest("wiimc");
	a.files.push_back({"config/Caf" + kEacute + "/x.ini", false, true});
	a.dirs.push_back({"apps/" + kEcap + "clair", true, false, {{"apps/" + kEacute + "clair/boot.dol"}}, {}, true});
	validateManifest(a);
	// The dir apps/Eclair(acute) lists a file whose dir segment is spelled in the other case: valid (FAT sees one folder).
	CHECK(a.dirs.back().valid && a.dirs.back().files[0].valid);
	CHECK(pathStrictlyUnder("apps/" + kEacute + "clair/boot.dol", "apps/" + kEcap + "clair"));
	CHECK(!pathStrictlyUnder("apps/" + kEacute + "clair", "apps/" + kEcap + "clair"));
	CHECK(!pathStrictlyUnder("apps/" + kEacute + "clairs/x", "apps/" + kEcap + "clair"));
	Manifest b = sampleManifest("other");
	b.dirs.clear();
	b.dirs.push_back({"apps/" + kEacute + "clair", false, false, {}, {}, true});
	b.files.clear();
	b.createdDirs.clear();
	validateManifest(b);
	std::vector<Manifest> all{a, b};
	CHECK(manifestsReferencing(all, "config/CAF" + kEcap + "/x.ini") == std::vector<std::string>{"wiimc"});
	CHECK(manifestsReferencing(all, "config/caf" + kEacute + "/X.INI") == std::vector<std::string>{"wiimc"});
	CHECK(manifestsReferencing(all, "config/caf/x.ini").empty());
	CHECK((dirOwners(all, "apps/" + kEacute + "CLAIR") == std::vector<std::string>{"wiimc", "other"}));
	CHECK(dirOwners(all, "apps/" + kEcap + "clair", "other") == std::vector<std::string>{"wiimc"});
	// Merge matches the dir and dedupes files by the Unicode fold.
	Manifest neu = sampleManifest("wiimc");
	neu.dirs.clear();
	neu.dirs.push_back({"apps/" + kEacute + "clair", false, false, {{"apps/" + kEacute + "clair/boot.dol"}, {"apps/" + kEacute + "clair/n.dat"}}, {}, true});
	neu.files = {{"config/CAF" + kEcap + "/x.ini", true, true}};
	neu.createdDirs.clear();
	validateManifest(neu);
	Manifest m = mergeForUpdate(&a, neu);
	CHECK(m.dirs.size() == 2); // apps/Eclair merged with the old one, plus the old apps/WiiMC
	CHECK(m.dirs[0].created && m.dirs[0].files.size() == 2);
	bool found = false;
	for (const ManifestFile& f : m.files) if (foldKeyUnicode(f.path) == foldKeyUnicode("config/caf" + kEacute + "/x.ini")) { found = true; CHECK(!f.preexisting); }
	CHECK(found);
	size_t cafes = 0;
	for (const ManifestFile& f : m.files) if (foldKeyUnicode(f.path).find("caf") != std::string::npos) cafes++;
	CHECK(cafes == 1);
	// Round trip through disk keeps the accented names.
	RecTemp t;
	CHECK(saveManifest(t.path, a));
	ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
	CHECK(l.status == LoadStatus::Ok && l.manifest.dirs.size() == 2 && l.manifest.dirs[1].valid && l.manifest.dirs[1].files[0].valid);
	// An own-name (name == slug) adoption check is ASCII only: no accented fold of the slug.
	Manifest un = sampleManifest("wiimc");
	un.dirs = {{"apps/WiiMC", true, false, {{"apps/WiiMC/boot.dol"}}, {}, true}};
	CHECK(mergeForUpdate(nullptr, un).dirs[0].adopted);
	// The index answers the same as the one-shot queries (L1).
	const ManifestIndex ix = buildManifestIndex(all);
	CHECK(manifestsReferencing(ix, "CONFIG/CAF" + kEcap + "/x.ini") == manifestsReferencing(all, "CONFIG/CAF" + kEcap + "/x.ini"));
	CHECK(dirOwners(ix, "apps/" + kEacute + "clair") == dirOwners(all, "apps/" + kEacute + "clair"));
	CHECK(dirOwners(ix, "apps/" + kEacute + "clair", "WIIMC") == std::vector<std::string>{"other"});
	CHECK(manifestsReferencing(ix, "nothing").empty() && dirOwners(ix, "apps/zzz").empty());
	// A file listed twice in one manifest names the slug once.
	Manifest dup = sampleManifest("wiimc");
	dup.files.push_back({"config/wiimc/x.ini", false, true});
	validateManifest(dup);
	CHECK(manifestsReferencing(std::vector<Manifest>{dup}, "config/wiimc/x.ini").size() == 1);
}

static void testManifestCapsAndShapes() {
	auto bad = [](const std::string& s) { return !parseManifest(s).ok; };
	const std::string head = R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a"}],)";
	// A junk array of many tiny values is refused before jansson allocates for it (the memory-shape check).
	{
		std::string junk = head + "\"x\":[";
		for (int i = 0; i < 600000; i++) junk += i ? ",0" : "0";
		junk += "]}";
		CHECK(junk.size() < kMaxManifestBytes);
		const ManifestParse p = parseManifest(junk);
		CHECK(!p.ok && p.error.find("too many values") != std::string::npos);
		CHECK(!rec::shapeOk(junk, 8, kMaxManifestValues));
		CHECK(rec::shapeOk(junk, 8, 1000000));
		CHECK(rec::shapeOk("[[[1,2],[3]],\"[[[[,,,\"]", 3, 8) && !rec::shapeOk("[[[[1]]]]", 3, 100) && !rec::shapeOk("[1,2,3]", 3, 2) && rec::shapeOk("[1,2,3]", 3, 3));
		std::string objs = head + "\"x\":[";
		for (int i = 0; i < 100000; i++) objs += i ? ",{}" : "{}";
		CHECK(bad(objs + "]}"));
	}
	// Total paths over all arrays together: 20000 + 20000 fit, 20000 + 20001 do not.
	CHECK(parseManifest(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a",)" + filesJson("files", 20000, "apps/a/f") + "," +
	                    filesJson("createdSubdirs", 20000, "apps/a/d") + "}]}").ok);
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a",)" + filesJson("files", 20000, "apps/a/f") + "," +
	          filesJson("createdSubdirs", 20001, "apps/a/d") + "}]}"));
	CHECK(bad(R"({"formatVersion":1,"slug":"a","device":"sd","dirs":[{"path":"apps/a",)" + filesJson("files", 20000, "apps/a/f") + "}]," +
	          filesJson("createdDirs", 20001, "c") + "}"));
	// More than 64 dirs: refused on parse and on save; exactly 64 are fine.
	{
		Manifest m = sampleManifest();
		m.dirs.clear();
		for (int i = 0; i < 64; i++) m.dirs.push_back({"apps/d" + std::to_string(i), true, false, {}, {}, true});
		RecTemp t;
		CHECK(saveManifest(t.path, m) && loadManifest(t.path, "wiimc", "sd").manifest.dirs.size() == 64);
		m.dirs.push_back({"apps/d64", true, false, {}, {}, true});
		CHECK(!saveManifest(t.path, m));
		std::string text = head.substr(0, head.find("\"dirs\"")) + "\"dirs\":[";
		for (int i = 0; i < 65; i++) text += std::string(i ? "," : "") + "{\"path\":\"apps/d" + std::to_string(i) + "\"}";
		CHECK(bad(text + "]}"));
	}
	// Memory at the cap: 40000 file entries (the most values per path) save and load; more paths or bytes are refused on save.
	{
		RecTemp t;
		Manifest m = sampleManifest();
		m.files.clear();
		m.createdDirs.clear();
		for (size_t i = 0; i < kMaxManifestPaths - 3; i++) m.files.push_back({"config/f/" + std::to_string(i), i % 2 == 0, true});
		CHECK(manifestPathCount(m) == kMaxManifestPaths);
		const std::string json = manifestToJson(m);
		CHECK(json.size() < kMaxManifestBytes && manifestSaveProblem(m).empty());
		CHECK(saveManifest(t.path, m));
		ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
		CHECK(l.status == LoadStatus::Ok && manifestPathCount(l.manifest) == kMaxManifestPaths && l.bytes == json.size());
		m.files.push_back({"config/f/over", false, true});
		CHECK(!manifestSaveProblem(m).empty() && !saveManifest(t.path, m));
		// Long paths: 40000 x ~110 bytes is over the byte cap, refused at plan time.
		Manifest fat = sampleManifest();
		fat.createdDirs.clear();
		for (size_t i = 0; i < kMaxManifestPaths - 6; i++) fat.createdDirs.push_back({"config/" + std::string(100, 'x') + std::to_string(i), true});
		const std::string why = manifestSaveProblem(fat);
		CHECK(why.find("bytes") != std::string::npos);
		CHECK(loadManifest(t.path, "wiimc", "sd").status == LoadStatus::Ok); // the earlier record is untouched
	}
	// listManifests is bounded in total: five manifests of 40000 paths fit the 200000 cap, the sixth is not kept.
	{
		RecTemp t;
		for (int i = 0; i < 6; i++) {
			Manifest m = sampleManifest("m" + std::to_string(i));
			m.files.clear();
			m.createdDirs.clear();
			for (int k = 0; k < 39997; k++) m.createdDirs.push_back({"config/d" + std::to_string(k), true});
			CHECK(manifestPathCount(m) == kMaxManifestPaths && saveManifest(t.path, m));
		}
		const ManifestList ml = listManifests(t.path, "sd");
		CHECK(ml.listed && ml.truncated && ml.manifests.size() == 5);
	}
}

static void testManifestSaveValidation() {
	RecTemp t;
	// M7: a dirs[].files path over the 1024-byte read cap would save fine and then never load. It is refused up front.
	Manifest m = sampleManifest();
	m.dirs[0].files.push_back({"apps/WiiMC/" + std::string(1089, 'a')});
	CHECK(!manifestSaveProblem(m).empty() && !saveManifest(t.path, m) && !has(t.path + "/apps/OpenShop/installed/wiimc.json"));
	CHECK(!parseManifest(manifestToJson(m)).ok);
	// Invalid UTF-8 is an error, not a silently dropped field.
	m = sampleManifest();
	m.files.push_back({"config/bad\xff" "name", false, true});
	CHECK(manifestToJson(m).empty() && !saveManifest(t.path, m));
	m = sampleManifest();
	m.version = "1.\xc3";
	CHECK(manifestToJson(m).empty() && !saveManifest(t.path, m));
	// An embedded NUL cannot round trip.
	m = sampleManifest();
	m.files.push_back({std::string("config/a\0b", 10), false, true});
	CHECK(!saveManifest(t.path, m));
	// No dirs: refused.
	m = sampleManifest();
	m.dirs.clear();
	CHECK(!saveManifest(t.path, m));
	// Duplicate dirs: refused.
	m = sampleManifest();
	m.dirs.push_back({"apps/wiimc", true, false, {}, {}, true});
	CHECK(!saveManifest(t.path, m));
	CHECK(!has(t.path + "/apps/OpenShop/installed/wiimc.json"));

	// M8: the plan-time dry run of the merge. 30000 old + 20000 new outside files are over the 40000 cap up front.
	Manifest old = sampleManifest("wiimc");
	old.files.clear();
	for (int i = 0; i < 30000; i++) old.files.push_back({"config/old/f" + std::to_string(i), false, true});
	Manifest neu = sampleManifest("wiimc");
	neu.files.clear();
	for (int i = 0; i < 20000; i++) neu.files.push_back({"config/new/f" + std::to_string(i), false, true});
	validateManifest(old);
	validateManifest(neu);
	CHECK(!dryRunMerge(&old, neu).empty());
	CHECK(dryRunMerge(nullptr, neu).empty());
	// With an exists predicate the old extras that are gone from the disk drop out, and it fits.
	size_t asked = 0;
	ExistsFn gone = [&](const std::string&) { asked++; return false; };
	CHECK(dryRunMerge(&old, neu, gone).empty() && asked >= 30000);
	Manifest merged = mergeForUpdate(&old, neu, gone);
	CHECK(merged.files.size() == 20000);
	ExistsFn onlyEven = [](const std::string& p) { return std::stoi(p.substr(p.rfind('f') + 1)) % 2 == 0 || p.find("old") == std::string::npos; };
	merged = mergeForUpdate(&old, neu, onlyEven);
	CHECK(merged.files.size() == 20000 + 15000);
	// The predicate never drops what the new manifest has, nor old entries it finds; sampleManifest's old lists are kept.
	Manifest o2 = sampleManifest("wiimc");
	Manifest n2 = sampleManifest("wiimc");
	n2.dirs[0].files = {{"apps/WiiMC/boot.dol"}};
	ExistsFn none = [](const std::string&) { return false; };
	merged = mergeForUpdate(&o2, n2, none);
	CHECK(merged.dirs[0].files.size() == 1 && merged.dirs[0].files[0].path == "apps/WiiMC/boot.dol");
	merged = mergeForUpdate(&o2, n2);
	CHECK(merged.dirs[0].files.size() == 2);
	// The merge of a duplicate-free pair that would fit is clean.
	CHECK(dryRunMerge(&o2, n2).empty());
}

static void testManifestDeviceAndFlags() {
	RecTemp t;
	Manifest m = sampleManifest("wiimc"); // device "sd"
	CHECK(saveManifest(t.path, m));
	CHECK(loadManifest(t.path, "wiimc", "sd").status == LoadStatus::Ok);
	ManifestLoad l = loadManifest(t.path, "wiimc", "usb");
	CHECK(l.status == LoadStatus::Corrupt && l.error.find("device") != std::string::npos);
	ManifestList ml = listManifests(t.path, "usb");
	CHECK(ml.manifests.empty() && ml.corrupt.size() == 1);
	ml = listManifests(t.path, "sd");
	CHECK(ml.manifests.size() == 1 && ml.corrupt.empty());
	// A journal for the other device is Corrupt too.
	Journal j = sampleJournal(JournalPhase::Commit); // device "usb"
	CHECK(saveJournal(t.path, j));
	CHECK(loadJournal(t.path, "usb").status == LoadStatus::Ok);
	JournalLoad jl = loadJournal(t.path, "sd");
	CHECK(jl.status == LoadStatus::Corrupt && jl.error.find("device") != std::string::npos);
	// Both the record and a stale .bak present: the record wins, and loading does not need the .bak.
	const std::string rec = t.path + "/apps/OpenShop/installed/wiimc.json";
	Manifest stale = sampleManifest("wiimc");
	stale.version = "STALE";
	put(rec + ".bak", manifestToJson(stale));
	l = loadManifest(t.path, "wiimc", "sd");
	CHECK(l.status == LoadStatus::Ok && !l.fromBackup && l.manifest.version == "1.2.3");
	ml = listManifests(t.path, "sd");
	CHECK(ml.manifests.size() == 1 && ml.manifests[0].version == "1.2.3");
	// Root-level files (a single segment) are never valid in files[], dirs[].files or journal file ops; createdDirs may be.
	m = sampleManifest();
	m.files = {{"boot.elf", false, true}, {"autoexec.bin", true, true}, {"config/ok.ini", false, true}};
	m.createdDirs = {{"config"}};
	validateManifest(m);
	CHECK(!m.files[0].valid && !m.files[1].valid && m.files[2].valid && m.createdDirs[0].valid);
	CHECK(manifestsReferencing(std::vector<Manifest>{m}, "boot.elf").size() == 1); // an invalid entry still claims (review M4)
}

static void testJournalBindings() {
	const Journal good = sampleJournal(JournalPhase::Commit);
	CHECK(validateJournal(good).empty());
	auto with = [&](size_t i, auto edit) { Journal j = good; edit(j.ops[i]); return validateJournal(j); };
	const std::string S = "apps/OpenShop/staging/7";
	// M3: `other` is bound to the job and the path.
	CHECK(!with(1, [&](JournalOp& o) { o.other = S + "/root/apps/Other"; }).empty());          // renameDir: another path's staging
	CHECK(!with(1, [&](JournalOp& o) { o.other = S + "/old/apps/WiiMC"; }).empty());           // renameDir out of old/
	CHECK(!with(1, [&](JournalOp& o) { o.other = "apps/OpenShop/staging/8/root/apps/WiiMC"; }).empty());
	CHECK(!with(0, [&](JournalOp& o) { o.other = S + "/old/WiiMC"; }).empty());                // the old layout
	CHECK(!with(0, [&](JournalOp& o) { o.other = S + "/root/apps/WiiMC"; }).empty());          // parkDir from root/
	CHECK(!with(2, [&](JournalOp& o) { o.other = S + "/old/apps/WiiMC/other.cfg"; }).empty()); // restoreFile of another file
	CHECK(!with(4, [&](JournalOp& o) { o.other = S + "/old/config/wiimc/y.ini"; }).empty());   // parkFile
	CHECK(!with(5, [&](JournalOp& o) { o.other = S + "/root/config/wiimc/y.ini"; }).empty());  // writeFile
	CHECK(!with(5, [&](JournalOp& o) { o.other = S + "/old/config/wiimc/x.ini"; }).empty());   // writeFile out of old/
	CHECK(!with(6, [&](JournalOp& o) { o.other = S + "/root/manifest.json"; }).empty());       // writeManifest
	CHECK(!with(6, [&](JournalOp& o) { o.other = ""; }).empty());
	CHECK(!with(6, [&](JournalOp& o) { o.other = "apps/OpenShop/staging/8/manifest.json"; }).empty());
	CHECK(with(6, [&](JournalOp& o) { o.path = "apps/OpenShop/installed/WIIMC.json"; }).empty());
	CHECK(stagedRootPath(S, "apps/a") == S + "/root/apps/a" && stagedOldPath(S, "x/y") == S + "/old/x/y" && stagedManifestPath(S) == S + "/manifest.json");
	// M2: file ops need two or more segments; mkdir may be one.
	CHECK(!with(5, [&](JournalOp& o) { o.path = "boot.elf"; o.other = S + "/root/boot.elf"; }).empty());
	CHECK(!with(5, [&](JournalOp& o) { o.path = "autoexec.bin"; o.other = S + "/root/autoexec.bin"; }).empty());
	CHECK(!with(4, [&](JournalOp& o) { o.path = "boot.elf"; o.other = S + "/old/boot.elf"; }).empty());
	CHECK(!with(2, [&](JournalOp& o) { o.path = "boot.elf"; o.other = S + "/old/boot.elf"; }).empty());
	CHECK(with(3, [&](JournalOp& o) { o.path = "config"; }).empty());
	CHECK(with(3, [&](JournalOp& o) { o.path = "apps/WiiMC/sub/deeper"; }).empty()); // a folder below the new app dir
	// writeFile is for paths outside apps/ only.
	CHECK(!with(5, [&](JournalOp& o) { o.path = "apps/WiiMC/x.bin"; o.other = S + "/root/apps/WiiMC/x.bin"; }).empty());
	// Carry-over: a whole subfolder is one plain restoreFile (path is a folder), as is parkFile of a folder.
	{
		Journal j = good;
		j.ops.insert(j.ops.begin() + 3, {OpType::RestoreFile, "apps/WiiMC/saves", S + "/old/apps/WiiMC/saves", false, false});
		j.ops.insert(j.ops.begin() + 4, {OpType::Mkdir, "apps/WiiMC/skins", "", false, true});
		CHECK(validateJournal(j).empty() && parseJournal(journalToJson(j)).ok);
	}
	// A restoreFile may keep an old entry under "<name>.old" / ".old<N>" (user decision 2026-11-27), and nothing else.
	{
		auto kept = [&](const std::string& path, const std::string& other) {
			Journal j = good;
			j.ops.insert(j.ops.begin() + 3, {OpType::RestoreFile, path, S + "/old/" + other, false, false});
			return validateJournal(j);
		};
		CHECK(kept("apps/WiiMC/data.old", "apps/WiiMC/data").empty());
		CHECK(kept("apps/WiiMC/data.old2", "apps/WiiMC/data").empty() && kept("apps/WiiMC/s/d.old17", "apps/WiiMC/s/d").empty());
		CHECK(!kept("apps/WiiMC/data.old1", "apps/WiiMC/data").empty() && !kept("apps/WiiMC/data.old02", "apps/WiiMC/data").empty());
		CHECK(!kept("apps/WiiMC/data.old2x", "apps/WiiMC/data").empty() && !kept("apps/WiiMC/data.bak", "apps/WiiMC/data").empty());
		CHECK(!kept("apps/WiiMC/data.old", "apps/WiiMC/other").empty());                    // another entry
		CHECK(!kept("apps/WiiMC/s/data.old", "apps/WiiMC/data").empty());                   // another folder
		CHECK(!kept("apps/WiiMC/data.old", "apps/Other/data").empty());                     // another app dir
		CHECK(!kept("apps/WiiMC/data.old", "../x").empty());
	}
	// M4: writeFile needs the preexisting key; JournalOp defaults to the safe value.
	CHECK(JournalOp{}.preexisting && !JournalOp{}.created);
	std::string text = journalToJson(good);
	const size_t at = text.find(",\"preexisting\":true");
	CHECK(at != std::string::npos);
	if (at != std::string::npos) {
		std::string without = text;
		without.erase(at, std::string(",\"preexisting\":true").size());
		CHECK(parseJournal(text).ok && !parseJournal(without).ok);
		std::string wrong = text;
		wrong.replace(at, std::string(",\"preexisting\":true").size(), ",\"preexisting\":\"yes\"");
		CHECK(!parseJournal(wrong).ok);
	}
	// A parsed non-writeFile op reports the plain defaults.
	const Journal back = parseJournal(text).journal;
	CHECK(back.ops[0].preexisting == false && back.ops[5].preexisting == true);
}

static void testJournalConsistency() {
	const std::string S = "apps/OpenShop/staging/7";
	const Journal good = sampleJournal(JournalPhase::Commit);
	// L2: kind and order.
	Journal j = good;
	j.kind = JournalKind::Install;
	CHECK(!validateJournal(j).empty());                                  // parkDir and restoreFile in an install
	CHECK(validateJournal(sampleInstallJournal()).empty());
	j = sampleInstallJournal();
	j.ops.insert(j.ops.begin(), {OpType::ParkDir, "apps/foo", stagedOldPath(j.stagingDir, "apps/foo"), false, false});
	CHECK(!validateJournal(j).empty());
	j = sampleInstallJournal();
	j.ops.erase(j.ops.begin() + 5);                                      // the writeFile{preexisting:true} lost its parkFile
	CHECK(!validateJournal(j).empty());
	j = sampleInstallJournal();
	j.ops[5].path = "config/other.ini";
	j.ops[5].other = stagedOldPath(j.stagingDir, "config/other.ini");   // parked a different file
	CHECK(!validateJournal(j).empty());
	j = sampleInstallJournal();
	std::swap(j.ops[5], j.ops[6]);                                       // the park comes after the write
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.erase(j.ops.begin() + 1);                                      // parkDir without a renameDir
	j.step = -1;
	CHECK(!validateJournal(j).empty());
	j = good;
	std::swap(j.ops[1], j.ops[2]);                                       // restoreFile before the renameDir
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.erase(j.ops.begin());                                          // restoreFile without a parked dir
	j.step = -1;
	CHECK(!validateJournal(j).empty());
	j = good;
	std::swap(j.ops[0], j.ops[1]);                                       // renameDir before its parkDir
	CHECK(!validateJournal(j).empty());
	// writeManifest: exactly one, last.
	j = good;
	std::swap(j.ops[5], j.ops[6]);
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.push_back(j.ops.back());
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.pop_back();
	j.step = 2;
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.clear();
	j.step = -1;
	CHECK(!validateJournal(j).empty());
	// A restoreFile of a path outside every parked app dir.
	j = good;
	j.ops[2].path = "apps/Other/user.cfg";
	j.ops[2].other = stagedOldPath(S, "apps/Other/user.cfg");
	CHECK(!validateJournal(j).empty());
	// Updates may rename a new dir with no park (the update adds another dir).
	j = good;
	j.ops.insert(j.ops.begin() + 2, {OpType::RenameDir, "apps/Second", stagedRootPath(S, "apps/Second"), false, false});
	CHECK(validateJournal(j).empty());
}

static void testJournalSizeAndFlush() {
	// The periodic flush is gone (review M4): the commit phase is written once, so there is no flush policy to test.
	// Plan-time fit: ops over the cap, and bytes over the cap.
	auto manyOps = [](size_t n, size_t pad) {
		Journal j = sampleInstallJournal();
		const JournalOp last = j.ops.back();
		j.ops.clear();
		for (size_t i = 0; i < n; i++) j.ops.push_back({OpType::Mkdir, "config/" + std::string(pad, 'a') + std::to_string(i), "", false, true});
		j.ops.push_back(last);
		j.step = -1;
		return j;
	};
	CHECK(journalSaveProblem(manyOps(100, 10)).empty());
	CHECK(journalSaveProblem(manyOps(kMaxJournalOps, 5)).find("too many") != std::string::npos);
	CHECK(journalSaveProblem(manyOps(kMaxJournalOps - 1, 5)).empty() || journalSaveProblem(manyOps(kMaxJournalOps - 1, 5)).find("bytes") != std::string::npos);
	const std::string why = journalSaveProblem(manyOps(kMaxJournalOps - 1, 190));
	CHECK(why.find("bytes") != std::string::npos);
	RecTemp t;
	CHECK(!saveJournal(t.path, manyOps(kMaxJournalOps - 1, 190)) && !has(t.path + "/apps/OpenShop/installed/.journal"));
	// A journal at a legal size round trips (memory at the cap: the biggest legal one still loads).
	{
		Journal big = manyOps(kMaxJournalOps - 1, 5);
		if (journalSaveProblem(big).empty()) {
			CHECK(saveJournal(t.path, big));
			JournalLoad l = loadJournal(t.path, "sd");
			CHECK(l.status == LoadStatus::Ok && l.journal.ops.size() == kMaxJournalOps);
		}
	}
	// Junk array in a journal is refused by the value pre-scan.
	std::string junk = R"({"formatVersion":1,"phase":"start","jobId":7,"kind":"install","slug":"a","device":"sd","stagingDir":"apps/OpenShop/staging/7","x":[)";
	for (int i = 0; i < 400000; i++) junk += i ? ",0" : "0";
	junk += "]}";
	CHECK(junk.size() < kMaxJournalBytes && !parseJournal(junk).ok);
	// Invalid UTF-8 in a field is a failed serialisation, never a dropped field.
	Journal u = sampleInstallJournal();
	u.slug = "a\xff";
	CHECK(!journalSaveProblem(u).empty() && !saveJournal(t.path, u));
}

static std::string g_cutRoot;
static int g_removeCalls = 0, g_failAtRemove = 0;
static int removeExitAt(const char* p) {
	if (++g_removeCalls == g_failAtRemove) _Exit(0); // power cut right before this remove
	return std::remove(p);
}
static size_t writeThenExit(const void* d, size_t n, std::FILE* f) {
	std::fwrite(d, 1, n / 2, f);
	std::fflush(f);
	_Exit(0); // power cut half way through the data
}
static void crashRemoveManifest() {
	FileOps ops;
	ops.remove = removeExitAt;
	removeManifest(g_cutRoot, "wiimc", ops);
}
static void crashRemoveJournal() {
	FileOps ops;
	ops.remove = removeExitAt;
	removeJournal(g_cutRoot, ops);
}
static void crashSaveDuringWrite() {
	FileOps ops;
	ops.write = writeThenExit;
	Manifest m = sampleManifest();
	m.version = "NEW";
	saveManifest(g_cutRoot, m, ops);
}
static void crashSaveAtRemove() {
	FileOps ops;
	ops.remove = removeExitAt;
	Manifest m = sampleManifest();
	m.version = "NEW";
	saveManifest(g_cutRoot, m, ops);
}

static void testRecordCuts() {
	// M6: removing a record deletes .bak, .tmp, then the record. A cut anywhere leaves the real record readable, never only
	// a stale .bak that would be loaded in its place.
	for (int cut : {1, 2, 3}) {
		RecTemp t;
		g_cutRoot = t.path;
		Manifest cur = sampleManifest();
		cur.version = "CUR";
		const std::string rec = t.path + "/apps/OpenShop/installed/wiimc.json";
		CHECK(saveManifest(t.path, cur));
		Manifest stale = sampleManifest();
		stale.version = "STALE";
		put(rec + ".bak", manifestToJson(stale));
		put(rec + ".tmp", "half");
		g_removeCalls = 0;
		g_failAtRemove = cut;
		CHECK(runForked(crashRemoveManifest));
		g_failAtRemove = 0;
		ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
		CHECK(l.status == LoadStatus::Ok && !l.fromBackup && l.manifest.version == "CUR");
		CHECK(has(rec + ".bak") == (cut < 2) && has(rec + ".tmp") == (cut < 3));
		CHECK(removeManifest(t.path, "wiimc") && loadManifest(t.path, "wiimc", "sd").status == LoadStatus::Missing);
	}
	// The same for the journal.
	for (int cut : {1, 2, 3}) {
		RecTemp t;
		g_cutRoot = t.path;
		Journal cur = sampleJournal(JournalPhase::Commit);
		cur.step = 4;
		CHECK(saveJournal(t.path, cur));
		const std::string jp = t.path + "/apps/OpenShop/installed/.journal";
		Journal stale = sampleJournal(JournalPhase::Start);
		put(jp + ".bak", journalToJson(stale));
		put(jp + ".tmp", "half");
		g_removeCalls = 0;
		g_failAtRemove = cut;
		CHECK(runForked(crashRemoveJournal));
		g_failAtRemove = 0;
		JournalLoad l = loadJournal(t.path, "usb");
		CHECK(l.status == LoadStatus::Ok && !l.fromBackup && l.journal.phase == JournalPhase::Commit && l.journal.step == 4);
	}
	// A cut half way through the data write: the old record stays, the half tmp is never read, the next save wins.
	{
		RecTemp t;
		g_cutRoot = t.path;
		Manifest old = sampleManifest();
		old.version = "OLD";
		CHECK(saveManifest(t.path, old));
		CHECK(runForked(crashSaveDuringWrite));
		const std::string rec = t.path + "/apps/OpenShop/installed/wiimc.json";
		CHECK(has(rec + ".tmp"));
		ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
		CHECK(l.status == LoadStatus::Ok && l.manifest.version == "OLD" && !l.fromBackup);
		ManifestList ml = listManifests(t.path, "sd");
		CHECK(ml.manifests.size() == 1 && ml.corrupt.empty());
		old.version = "AFTER";
		CHECK(saveManifest(t.path, old) && loadManifest(t.path, "wiimc", "sd").manifest.version == "AFTER" && !has(rec + ".tmp"));
	}
	// A cut in the save's own cleanup (the remove of a stale .bak after the rename): the NEW record is in place, and it wins.
	{
		RecTemp t;
		g_cutRoot = t.path;
		Manifest old = sampleManifest();
		old.version = "OLD";
		CHECK(saveManifest(t.path, old));
		const std::string rec = t.path + "/apps/OpenShop/installed/wiimc.json";
		put(rec + ".bak", manifestToJson(old));
		g_removeCalls = 0;
		g_failAtRemove = 1;
		CHECK(runForked(crashSaveAtRemove));
		g_failAtRemove = 0;
		ManifestLoad l = loadManifest(t.path, "wiimc", "sd");
		CHECK(l.status == LoadStatus::Ok && !l.fromBackup && l.manifest.version == "NEW" && has(rec + ".bak"));
		CHECK(saveManifest(t.path, old) && !has(rec + ".bak"));
	}
	// A cut during the journal write keeps the previous journal.
	{
		RecTemp t;
		CHECK(saveJournal(t.path, sampleJournal(JournalPhase::Start)));
		g_cutRoot = t.path;
		struct L { static void body() {
			FileOps ops;
			ops.write = writeThenExit;
			saveJournal(g_cutRoot, sampleJournal(JournalPhase::Commit), ops);
		} };
		CHECK(runForked(&L::body));
		JournalLoad l = loadJournal(t.path, "usb");
		CHECK(l.status == LoadStatus::Ok && l.journal.phase == JournalPhase::Start);
	}
}

// ---- Increment 7: the pure job queue ---------------------------------------------------------------------------------------------
static JobSpec specOf(const std::string& slug) {
	JobSpec s;
	s.slug = slug;
	s.name = slug;
	return s;
}
// Runs the head to completion the way Jobs does.
static JobId startHead(JobQueue& q) {
	const JobEntry* n = q.nextToStart();
	if (!n) return 0;
	const JobId id = n->id;
	CHECK(q.markStarted(id));
	return id;
}

static void testJobQueue() {
	JobQueue q;
	CHECK(!q.busy() && q.activeCount() == 0 && q.nextToStart() == nullptr && q.nextQueued() == 0);
	// FIFO, one at a time
	const JobId a = q.add(JobKind::Install, specOf("a")), b = q.add(JobKind::Install, specOf("b")), c = q.add(JobKind::Update, specOf("c"));
	const JobId d = q.add(JobKind::Delete, specOf("d")); // a Delete queued behind the installs
	CHECK(a && b && c && d && a < b && b < c && c < d);
	CHECK(q.activeCount() == 4 && q.userActiveCount() == 4 && q.busy());
	CHECK(q.position(a) == 0 && q.position(b) == 1 && q.position(c) == 2 && q.position(d) == 3 && q.position(999) == -1);
	CHECK(q.nextQueued() == a && q.nextToStart() && q.nextToStart()->id == a);
	CHECK(!q.markStarted(b)); // only the head can start
	CHECK(startHead(q) == a);
	CHECK(q.running() && q.running()->id == a && q.nextToStart() == nullptr); // one at a time
	CHECK(q.nextQueued() == b && q.position(a) == 0 && q.position(b) == 1);
	CHECK(q.find(a)->state == JobState::Installing);
	q.find(a)->cell->setStage(Stage::Downloading);
	q.syncRunning();
	CHECK(q.find(a)->state == JobState::Downloading);
	q.find(a)->cell->setStage(Stage::Verifying);
	q.syncRunning();
	CHECK(q.find(a)->state == JobState::Verifying);
	CHECK(q.finish(a, JobState::Done, ""));
	CHECK(q.history().size() == 1 && q.history()[0].id == a && q.history()[0].state == JobState::Done);
	CHECK(q.activeCount() == 3 && q.nextToStart() && q.nextToStart()->id == b);
	// cancelling a queued job removes it: no history, no running entry
	CHECK(q.cancel(c));
	CHECK(q.find(c) == nullptr && q.activeCount() == 2 && q.history().size() == 1);
	CHECK(!q.cancel(c)); // gone
	// cancelling the running job: Cancelled at once, the entry stays until the worker is done, no history entry
	CHECK(startHead(q) == b);
	CHECK(q.cancel(b));
	CHECK(q.find(b)->state == JobState::Cancelled && q.find(b)->cell->cancelled());
	CHECK(q.nextToStart() == nullptr); // d waits for the worker to let go of b
	CHECK(!q.cancel(b) && !q.remove(b)); // already cancelled; a running entry cannot be removed
	q.syncRunning();
	CHECK(q.find(b)->state == JobState::Cancelled); // the stage cannot revive it
	CHECK(q.finish(b, JobState::Done, "")); // the worker raced to Done: still Cancelled
	CHECK(q.find(b) == nullptr && q.history().size() == 1);
	CHECK(q.nextToStart() && q.nextToStart()->id == d && q.busy());
	// a job in commit cannot be cancelled
	CHECK(startHead(q) == d);
	CHECK(q.find(d)->cell->enterCommit() && q.find(d)->cell->inCommit());
	CHECK(!q.cancel(d) && q.find(d)->state != JobState::Cancelled && !q.find(d)->cell->cancelled());
	CHECK(q.finish(d, JobState::Failed, "boom"));
	CHECK(q.history().size() == 2 && q.history()[0].id == d && q.history()[0].state == JobState::Failed && q.history()[0].error == "boom");
	CHECK(!q.busy() && q.activeCount() == 0);
	// and a cancelled job cannot begin to commit
	{
		const JobId e = q.add(JobKind::Install, specOf("e"));
		CHECK(startHead(q) == e && q.cancel(e));
		CHECK(!q.find(e)->cell->enterCommit());
		CHECK(q.finish(e, JobState::Cancelled, ""));
	}
	// remove: a history entry, a queued job; not a running one
	const JobId f = q.add(JobKind::Install, specOf("f")), g = q.add(JobKind::Install, specOf("g"));
	CHECK(q.remove(g) && q.find(g) == nullptr);
	CHECK(startHead(q) == f && !q.remove(f));
	CHECK(q.finish(f, JobState::Done, ""));
	CHECK(q.remove(f) && q.history().size() == 2); // out of the history
	CHECK(!q.remove(f));
	// retry: only a Failed history entry, with the re-resolved spec, same kind; the old entry goes
	const JobId failedId = q.history()[0].id;
	CHECK(q.history()[0].state == JobState::Failed && q.history()[0].kind == JobKind::Delete);
	CHECK(q.retry(a, specOf("a2")) == 0); // a is Done
	const JobId r = q.retry(failedId, specOf("d2"));
	CHECK(r != 0 && r != failedId && q.find(failedId) == nullptr && q.find(r)->kind == JobKind::Delete && q.find(r)->spec.slug == "d2");
	CHECK(q.find(r)->state == JobState::Queued && q.position(r) == 0 && q.history().size() == 1);
	CHECK(q.retry(r, specOf("x")) == 0 && q.retry(12345, specOf("x")) == 0);
	// clearFinished
	CHECK(q.history().size() == 1);
	q.clearFinished();
	CHECK(q.history().empty() && q.activeCount() == 1);
	CHECK(q.cancel(r) && !q.busy());
}

static void testJobQueueHistoryAndCounts() {
	JobQueue q;
	// history capped at 20, newest kept
	std::vector<JobId> ids;
	for (int i = 0; i < 25; i++) {
		const JobId id = q.add(JobKind::Install, specOf("app" + std::to_string(i)));
		ids.push_back(id);
		CHECK(startHead(q) == id);
		CHECK(q.finish(id, i % 3 == 0 ? JobState::Failed : JobState::Done, "e"));
	}
	CHECK(q.history().size() == kHistoryMax && kHistoryMax == 20);
	CHECK(q.history().front().id == ids[24] && q.history().back().id == ids[5]); // ids 0..4 fell off
	CHECK(q.find(ids[4]) == nullptr && q.find(ids[5]) != nullptr);
	// internal jobs: counted in the line, never in the history, and Cleanup does not make the queue busy
	JobQueue p;
	const JobId cl = p.add(JobKind::Cleanup, specOf(""));
	CHECK(p.activeCount() == 1 && p.userActiveCount() == 0 && !p.busy());
	const JobId sc = p.add(JobKind::Scan, specOf(""));
	CHECK(p.activeCount() == 2 && p.userActiveCount() == 0 && !p.busy()); // Increment 11: a Scan does not block switching the device (stale results are dropped by epoch)
	CHECK(startHead(p) == cl && p.finish(cl, JobState::Done, ""));
	CHECK(startHead(p) == sc && p.finish(sc, JobState::Failed, "x"));
	CHECK(p.history().empty() && p.activeCount() == 0);
	// a mix: counts, position, next in the queue
	const JobId s1 = p.add(JobKind::Sleep, specOf("s1")), s2 = p.add(JobKind::Sleep, specOf("s2")), s3 = p.add(JobKind::Sleep, specOf("s3"));
	CHECK(p.nextQueued() == s1);
	CHECK(startHead(p) == s1);
	CHECK(p.nextQueued() == s2 && p.position(s3) == 2 && p.activeCount() == 3);
	// shutdown: queued jobs go, the running one is cancelled, the answer says whether one could not be
	CHECK(!p.cancelAll());
	CHECK(p.activeCount() == 1 && p.find(s1)->state == JobState::Cancelled && p.find(s2) == nullptr);
	CHECK(p.finish(s1, JobState::Cancelled, "") && p.activeCount() == 0);
	const JobId s4 = p.add(JobKind::Sleep, specOf("s4"));
	CHECK(startHead(p) == s4 && p.find(s4)->cell->enterCommit());
	CHECK(p.cancelAll()); // committing: stuck
	CHECK(p.find(s4)->state != JobState::Cancelled);
	// positions and "next" count USER jobs only (review M1): Cleanup ahead of a user job does not push it back
	JobQueue u;
	const JobId uc = u.add(JobKind::Cleanup, specOf("")), u1 = u.add(JobKind::Install, specOf("u1")), us = u.add(JobKind::Scan, specOf("")),
	            u2 = u.add(JobKind::Install, specOf("u2"));
	CHECK(u.activeCount() == 4 && u.userActiveCount() == 2);
	CHECK(u.position(uc) == -1 && u.position(us) == -1 && u.position(u1) == 0 && u.position(u2) == 1 && u.position(12345) == -1);
	CHECK(u.nextQueued() == u1);
	CHECK(startHead(u) == uc); // Cleanup is running; the first user job is still "next", not one behind
	CHECK(u.nextQueued() == u1 && u.position(u1) == 0 && u.position(uc) == -1);
	CHECK(u.finish(uc, JobState::Done, "") && startHead(u) == u1);
	CHECK(u.nextQueued() == u2 && u.position(u1) == 0 && u.position(u2) == 1 && u.position(us) == -1);
	// a cell whose runner has returned cannot be cancelled any more (review M6); cancelled and committing cells keep their phase
	ProgressCell fin;
	fin.markFinished();
	CHECK(fin.finished() && !fin.requestCancel() && !fin.cancelled() && !fin.inCommit());
	ProgressCell fc, fm;
	CHECK(fc.requestCancel());
	fc.markFinished();
	CHECK(fc.cancelled() && !fc.finished());
	CHECK(fm.enterCommit());
	fm.markFinished();
	CHECK(fm.inCommit() && !fm.finished() && !fm.requestCancel());
	// ids keep growing; the cell saturates its 32-bit counters
	const JobId s5 = p.add(JobKind::Sleep, specOf("s5"));
	CHECK(s5 > s4);
	ProgressCell cell;
	cell.setProgress(6ull << 30, 5ull << 32);
	CHECK(cell.done() == 0xFFFFFFFFu && cell.total() == 0xFFFFFFFFu);
	CHECK(std::string(stageLabel(Stage::Cleaning)) == "Cleaning up" && stateForStage(Stage::Sleeping) == JobState::Installing &&
	      stateForStage(Stage::Downloading) == JobState::Downloading);
}

static void testDevJobOptions() {
	DevOptions o;
	DevOptions::parseFile("devjobs=3\ndevjobms=200\ndevjobfail=1\ndevjobcommit=1\n", o);
	CHECK(o.devJobs == 3 && o.devJobMs == 200 && o.devJobFail && o.devJobCommit);
	CHECK(o.describe().find("devjobs=3") != std::string::npos && o.active().find("devjobfail=1") != std::string::npos);
	{ // devjobfailfirst (Increment 13): the first dev job fails so Downloads shows a failure while others still run
		DevOptions ff;
		DevOptions::parseFile("devjobs=3\ndevjobfailfirst=1\n", ff);
		CHECK(ff.devJobFailFirst && !ff.devJobFail && ff.active().find("devjobfailfirst=1") != std::string::npos);
		CHECK(!DevOptions().devJobFailFirst);
	}
	DevOptions p;
	DevOptions::parseFile("devjobs=abc\ndevjobs=-4\n", p);
	CHECK(p.devJobs == 0 && p.active().find("devjobs") == std::string::npos);
	CHECK(DevOptions().active().find("devjob") == std::string::npos);
	// capped at 100 (review L9): in the devstart file and in the environment
	DevOptions c;
	DevOptions::parseFile("devjobs=100\n", c);
	CHECK(c.devJobs == 100);
	DevOptions::parseFile("devjobs=101\n", c);
	CHECK(c.devJobs == 100);
	DevOptions::parseFile("devjobs=999999\n", c);
	CHECK(c.devJobs == 100 && DevOptions::kMaxDevJobs == 100);
	setenv("OPENSHOP_DEVJOBS", "5000", 1);
	CHECK(DevOptions::load("/nonexistent-openshop-dir").devJobs == 100);
	setenv("OPENSHOP_DEVJOBS", "7", 1);
	CHECK(DevOptions::load("/nonexistent-openshop-dir").devJobs == 7);
	unsetenv("OPENSHOP_DEVJOBS");
}

// ---- Increment 8: Preflight, Md5Sink, Messages, NetState, the install= dev option ----

static JobSpec mameSpec() {
	JobSpec s;
	s.slug = "mame4wii";
	s.name = "MAME4Wii";
	s.url = "http://hbb1.oscwii.org/api/contents/mame4wii/mame4wii.zip";
	s.md5 = "e996304d3eb08046ff9aeb76996fa93a";
	s.archiveSize = 78687769;
	s.uncompressedSize = 1798841;
	s.packageType = static_cast<uint8_t>(PackageType::Dol);
	s.dirs = {"/mame", "/mame/roms", "/apps/mame4wii"};
	s.targetRoot = "sd:";
	s.device = "sd";
	return s;
}

static void testPreflight() {
	constexpr uint64_t kMb = 1024 * 1024;
	// The formula, with mame4wii's real sizes: archive + max(unc, archive) = 2 x 78687769, plus 10% of that sum, plus 1 MB.
	const uint64_t sum = 78687769ull * 2;
	CHECK(spaceNeeded(78687769, 1798841) == sum + sum / 10 + kMb);
	CHECK(spaceNeeded(78687769, 1798841) == 157375538ull + 15737553ull + 1048576ull);
	// An archive smaller than its extracted size: archive + unc.
	CHECK(spaceNeeded(1000, 5000) == 6000 + 600 + kMb);
	CHECK(spaceNeeded(0, 0) == kMb);
	CHECK(spaceNeeded(UINT64_MAX, UINT64_MAX) == UINT64_MAX && spaceNeeded(UINT64_MAX / 2 + 1, 0) == UINT64_MAX); // saturates, never wraps

	const JobSpec s = mameSpec();
	CHECK(refusalOf(s) == InstallRefusal::None);
	const uint64_t need = spaceNeeded(s.archiveSize, s.uncompressedSize);
	PreflightEnv env;
	env.freeSpace = [&](const std::string& root) -> std::optional<uint64_t> { return root == "sd:" ? std::optional<uint64_t>(need) : std::nullopt; };
	PreflightResult r = preflight(s, Device::Sd, env);
	CHECK(r.ok() && r.needed == need && r.message.empty());
	// One byte short -> NoSpace, with the amount in the text.
	env.freeSpace = [&](const std::string&) -> std::optional<uint64_t> { return need - 1; };
	r = preflight(s, Device::Sd, env);
	CHECK(r.fail == PreflightFail::NoSpace && r.needed == need && r.have == need - 1);
	CHECK(r.message == installErrorText(InstallError::NoSpace, Device::Sd, need, need - 1));
	CHECK(r.message.find(megabytes(need)) != std::string::npos && r.message.find("SD card") != std::string::npos);
	CHECK(megabytes(need) == "167 MB" && megabytes(1) == "1 MB" && megabytes(0) == "1 MB" && megabytes(kMb) == "1 MB" && megabytes(kMb + 1) == "2 MB");
	// Needed rounds UP, free rounds DOWN (the text never promises more room than there is), under 1 MB is "less than 1 MB".
	CHECK(installErrorText(InstallError::NoSpace, Device::Sd, 5 * kMb + kMb / 5, 5 * kMb + kMb / 10) ==
	      "Not enough space on the SD card: about 6 MB is needed, 5 MB is free.");
	CHECK(installErrorText(InstallError::NoSpace, Device::Sd, 5 * kMb, 0) ==
	      "Not enough space on the SD card: about 5 MB is needed, less than 1 MB is free.");
	CHECK(freeMegabytes(0) == "less than 1 MB" && freeMegabytes(kMb - 1) == "less than 1 MB" && freeMegabytes(kMb) == "1 MB" &&
	      freeMegabytes(2 * kMb - 1) == "1 MB" && freeMegabytes(2 * kMb) == "2 MB");
	r = preflight(s, Device::Usb, env);
	CHECK(r.message.find("USB drive") != std::string::npos);
	// Unknown passes at queue time, Down fails.
	env.freeSpace = [&](const std::string&) -> std::optional<uint64_t> { return need + 5; };
	env.net = net::NetState::Unknown;
	CHECK(preflight(s, Device::Sd, env).ok());
	env.net = net::NetState::Up;
	CHECK(preflight(s, Device::Sd, env).ok());
	env.net = net::NetState::Down;
	r = preflight(s, Device::Sd, env);
	CHECK(r.fail == PreflightFail::NetworkDown && r.message == installErrorText(InstallError::NetworkDown));
	env.net = net::NetState::Unknown;
	// A URL that is not an allowlisted OSC archive URL fails (the real allowlist), whatever else is fine.
	JobSpec bad = s;
	bad.url = "http://example.org/api/contents/mame4wii/mame4wii.zip";
	r = preflight(bad, Device::Sd, env);
	CHECK(!r.ok() && (r.fail == PreflightFail::Refused || r.fail == PreflightFail::UrlNotAllowed));
	bad.url = "https://hbb1.oscwii.org/api/contents/mame4wii/mame4wii.zip"; // the https form is never allowed
	CHECK(!preflight(bad, Device::Sd, env).ok());
	// decide() on its own: a refusal that installRefusal() would not give but the URL rule still catches.
	PreflightInput in;
	in.refusal = InstallRefusal::None;
	in.urlAllowed = false;
	in.hasAppsDevice = true;
	in.freeBytes = UINT64_MAX;
	CHECK(decide(in).fail == PreflightFail::UrlNotAllowed);
	in.urlAllowed = true;
	CHECK(decide(in).ok());
	// An apps device of None fails with exactly the plain text.
	in.hasAppsDevice = false;
	r = decide(in);
	CHECK(r.fail == PreflightFail::NoAppsDevice && r.message == "No SD card or USB drive found.");
	JobSpec none = s;
	none.targetRoot.clear();
	none.device = "none";
	r = preflight(none, Device::None, env);
	CHECK(r.fail == PreflightFail::NoAppsDevice && r.message == "No SD card or USB drive found.");
	// Free space that cannot be read is a refusal, not "plenty".
	in.hasAppsDevice = true;
	in.freeBytes.reset();
	CHECK(decide(in).fail == PreflightFail::DiskUnreadable);
	// A refusal beats everything after it.
	in.freeBytes = 0;
	in.refusal = InstallRefusal::BadMd5;
	r = decide(in);
	CHECK(r.fail == PreflightFail::Refused && r.message == refusalText(InstallRefusal::BadMd5));
	// A spec the catalog would refuse (no MD5) is refused from the copy too: "empty means refuse".
	JobSpec nomd5 = s;
	nomd5.md5.clear();
	CHECK(refusalOf(nomd5) == InstallRefusal::BadMd5);
	// Real fixture entries pass the spec round trip: every installable fixture app keeps passing refusalOf.
	// NetState: Down expires by itself, Unknown and Up never do.
	const uint32_t t0 = 1000;
	CHECK(net::effectiveNetState(net::NetState::Down, t0, t0 + net::kDownTtlMs - 1) == net::NetState::Down);
	CHECK(net::effectiveNetState(net::NetState::Down, t0, t0 + net::kDownTtlMs) == net::NetState::Unknown);
	CHECK(net::effectiveNetState(net::NetState::Up, t0, t0 + 10 * net::kDownTtlMs) == net::NetState::Up);
	CHECK(net::effectiveNetState(net::NetState::Down, 0xFFFFFFF0u, 0x00000010u) == net::NetState::Down); // across the clock wrap
	net::setNetState(net::NetState::Down, 5000);
	CHECK(net::netState(5000 + 100) == net::NetState::Down && net::netState(5000 + net::kDownTtlMs + 1) == net::NetState::Unknown);
	net::setNetState(net::NetState::Unknown, 0);
}

// An inner sink that remembers what it got and can refuse after a number of bytes.
struct CaptureSink : HttpSink {
	std::string got;
	bool started = false, finished = false, finishedOk = false;
	size_t failAfter = SIZE_MAX; // refuses data once this many bytes are stored
	bool refuseStart = false;
	bool onStart(int, int64_t) override { started = true; return !refuseStart; }
	bool onData(const uint8_t* d, size_t n) override {
		if (got.size() + n > failAfter) return false;
		got.append(reinterpret_cast<const char*>(d), n);
		return true;
	}
	void onFinish(bool ok) override { finished = true; finishedOk = ok; }
};

static void testMd5Sink() {
	std::string body(200003, 0);
	for (size_t i = 0; i < body.size(); i++) body[i] = static_cast<char>(i * 167 + (i >> 8) * 13 + 5);
	const std::string want = md5Of(body.data(), body.size());
	// The chunked digest equals the one-shot digest, whatever the slicing.
	for (size_t chunk : {size_t(1), size_t(63), size_t(64), size_t(4096), size_t(65536), body.size()}) {
		auto cap = std::make_unique<CaptureSink>();
		CaptureSink* c = cap.get();
		Md5Sink m(std::move(cap), body.size());
		CHECK(m.onStart(200, static_cast<int64_t>(body.size())));
		bool ok = true;
		for (size_t i = 0; i < body.size(); i += chunk) ok = ok && m.onData(reinterpret_cast<const uint8_t*>(body.data()) + i, std::min(chunk, body.size() - i));
		CHECK(ok);
		m.onFinish(true);
		CHECK(m.digestHex() == want && m.bytes() == body.size() && m.finished());
		CHECK(c->got == body && c->finished && c->finishedOk);
	}
	CHECK(md5Hex(reinterpret_cast<const unsigned char*>("0123456789abcdef")).size() == 32);
	CHECK(sameHex("ABCDEF0123456789abcdef0123456789", "abcdef0123456789ABCDEF0123456789") && !sameHex("ab", "abc") && !sameHex("ab", "ac"));
	{
		// Content-Length that is not the catalog's size -> TooLarge, before anything is written; both directions.
		for (int64_t cl : {int64_t(99), int64_t(101), int64_t(0)}) {
			auto cap = std::make_unique<CaptureSink>();
			CaptureSink* c = cap.get();
			Md5Sink m(std::move(cap), 100);
			CHECK(!m.onStart(200, cl) && m.failure() == HttpError::TooLarge && !c->started);
		}
		// An unknown length (chunked) passes the header rule.
		Md5Sink m(std::make_unique<CaptureSink>(), 100);
		CHECK(m.onStart(200, -1));
	}
	{
		// Exactly the size is fine; one byte more is TooLarge and that byte is not written or hashed.
		auto cap = std::make_unique<CaptureSink>();
		CaptureSink* c = cap.get();
		Md5Sink m(std::move(cap), 10);
		const uint8_t d[11] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
		CHECK(m.onStart(200, 10) && m.onData(d, 10) && m.bytes() == 10);
		CHECK(!m.onData(d + 10, 1) && m.failure() == HttpError::TooLarge && m.bytes() == 10 && c->got.size() == 10);
		// Straddling the limit in one slice: refused whole.
		Md5Sink m2(std::make_unique<CaptureSink>(), 10);
		CHECK(m2.onStart(200, -1) && m2.onData(d, 6) && !m2.onData(d, 5) && m2.failure() == HttpError::TooLarge && m2.bytes() == 6);
		m2.onFinish(false);
		CHECK(m2.digestHex().empty()); // no digest for a failed transfer
	}
	{
		// The inner sink failing (a write error, ENOSPC) -> Io; a refused start too.
		auto cap = std::make_unique<CaptureSink>();
		cap->failAfter = 5;
		Md5Sink m(std::move(cap), 100);
		const uint8_t d[8] = {0};
		CHECK(m.onStart(200, 100) && m.onData(d, 5) && !m.onData(d, 3) && m.failure() == HttpError::Io && m.bytes() == 5);
		auto cap2 = std::make_unique<CaptureSink>();
		cap2->refuseStart = true;
		Md5Sink m2(std::move(cap2), 100);
		CHECK(!m2.onStart(200, 100) && m2.failure() == HttpError::Io);
	}
	{
		// A short body is not refused by the sink: verify compares bytes() with the catalog's size.
		Md5Sink m(std::make_unique<CaptureSink>(), 100);
		const uint8_t d[4] = {1, 2, 3, 4};
		CHECK(m.onStart(200, -1) && m.onData(d, 4));
		m.onFinish(true);
		CHECK(m.bytes() == 4 && m.digestHex() == md5Of(d, 4));
	}
	// The real FileSink underneath, into a temp dir: the .tmp becomes the file only on commit(), and nothing is left on failure.
	{
		const std::string dir = "/tmp/openshop-md5sink-test";
		std::filesystem::remove_all(dir);
		std::filesystem::create_directories(dir);
		auto fsink = std::make_unique<FileSink>(dir + "/download.zip");
		FileSink* f = fsink.get();
		Md5Sink m(std::move(fsink), 11);
		CHECK(m.onStart(200, 11) && m.onData(reinterpret_cast<const uint8_t*>("hello world"), 11));
		m.onFinish(true);
		CHECK(std::filesystem::exists(dir + "/download.zip.tmp") && !std::filesystem::exists(dir + "/download.zip"));
		CHECK(f->commit() && std::filesystem::exists(dir + "/download.zip") && !std::filesystem::exists(dir + "/download.zip.tmp"));
		CHECK(m.digestHex() == "5eb63bbbe01eeed093cb22bb8f5acdc3");
		{
			Md5Sink m3(std::make_unique<FileSink>(dir + "/other.zip"), 3);
			CHECK(m3.onStart(200, -1) && !m3.onData(reinterpret_cast<const uint8_t*>("abcd"), 4));
			m3.onFinish(false);
		}
		CHECK(!std::filesystem::exists(dir + "/other.zip") && !std::filesystem::exists(dir + "/other.zip.tmp")); // the tmp is removed
		std::filesystem::remove_all(dir);
	}
}

static std::string lower(std::string s) {
	for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}
static bool cleanWording(const std::string& t) {
	const std::string l = lower(t);
	for (const char* w : {"secure", "verif", "tamper", "safe", "md5", "checksum", "hash", "https", "encrypt", "unencrypted", "tls"})
		if (l.find(w) != std::string::npos) return false;
	return true;
}

// True when `s` is well-formed UTF-8 (no stray continuation byte, no truncated sequence).
static bool utf8Valid(const std::string& s) {
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
		if (n == 0 || i + n > s.size()) return false;
		for (size_t k = 1; k < n; k++)
			if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
		i += n;
	}
	return true;
}

static void testMessages() {
	// Every HttpError maps to a non-empty text (None to ""), none with security wording.
	for (int i = 0; i <= static_cast<int>(HttpError::Redirects); i++) {
		const HttpError e = static_cast<HttpError>(i);
		const std::string t = downloadErrorText(e, 503);
		CHECK(e == HttpError::None ? t.empty() : !t.empty());
		CHECK(cleanWording(t));
	}
	CHECK(downloadErrorText(HttpError::Redirects) == "The shop's server sent an unexpected answer.");
	CHECK(downloadErrorText(HttpError::TlsRequired) == downloadErrorText(HttpError::Redirects)); // can't occur for http, maps to "unexpected"
	CHECK(downloadErrorText(HttpError::HttpStatus, 404).find("404") != std::string::npos);
	CHECK(!downloadErrorText(HttpError::HttpStatus, 0).empty());
	for (int i = 0; i <= static_cast<int>(InstallError::Interrupted); i++) {
		const std::string t = installErrorText(static_cast<InstallError>(i), Device::Usb, 5 * 1024 * 1024, 1024, "Some\x01Folder");
		CHECK(!t.empty() && cleanWording(t));
		CHECK(!installErrorText(static_cast<InstallError>(i)).empty()); // and with no device and no amounts
	}
	CHECK(installErrorText(InstallError::Damaged) == "The download was damaged. Please try again.");
	CHECK(installErrorText(InstallError::ListingMismatch) == "The shop's file doesn't match its listing right now. Try again later.");
	CHECK(installErrorText(InstallError::NoAppsDevice) == "No SD card or USB drive found.");
	CHECK(installErrorText(InstallError::NoSpace, Device::Sd, 5 * 1024 * 1024, 1024).find("5 MB is needed, less than 1 MB is free") != std::string::npos);
	CHECK(installErrorText(InstallError::FolderExists, Device::Sd, 0, 0, "Foo").find("A folder Foo already exists") == 0);
	CHECK(installErrorText(InstallError::FolderExists, Device::Sd, 0, 0, std::string(200, 'x')).size() < 140); // an archive name is cut
	CHECK(installErrorText(InstallError::FolderExists, Device::Sd, 0, 0, "a\x01" "b").find('\x01') == std::string::npos);
	CHECK(installErrorText(InstallError::UndeclaredFolders, Device::Sd, 0, 0, "wiimc").find("(wiimc)") != std::string::npos);
	// One folder reads "a folder ... (x)", several (the installer joins them with ", ") read "folders ... (a, b)".
	CHECK(installErrorText(InstallError::UndeclaredFolders, Device::Sd, 0, 0, "wiimc").find("add a folder the shop didn't list (wiimc)") != std::string::npos);
	CHECK(installErrorText(InstallError::UndeclaredFolders, Device::Sd, 0, 0, "a, b").find("add folders the shop didn't list (a, b)") != std::string::npos);
	// Cutting a long name never ends inside a UTF-8 sequence, whatever the sequence length and the cut position; C1 controls go too.
	for (const char* unit : {"\xC3\xA7", "\xE2\x82\xAC", "\xF0\x9F\x8E\xAE"}) { // c-cedilla, euro sign, a 4-byte emoji
		for (size_t pad = 0; pad < 5; pad++) {
			std::string n(pad, 'x');
			for (int i = 0; i < 60; i++) n += unit;
			const std::string t = installErrorText(InstallError::FolderExists, Device::Sd, 0, 0, n);
			CHECK(utf8Valid(t));
			CHECK(t.find("...") != std::string::npos);
		}
	}
	CHECK(utf8Valid(installErrorText(InstallError::UndeclaredFolders, Device::Sd, 0, 0, std::string(56, 'a') + "\xE2\x82\xAC, \xE2\x82\xAC\xE2\x82\xAC")));
	{
		const std::string t = installErrorText(InstallError::FolderExists, Device::Sd, 0, 0, "a\xC2\x85" "b\xC2\x9F" "c\xC2\xA0" "d"); // U+0085, U+009F, U+00A0 (not a control)
		CHECK(t.find("a?b?c\xC2\xA0" "d") != std::string::npos && t.find('\xC2' + std::string("\x85")) == std::string::npos);
	}
	CHECK(std::string(deviceName(Device::Sd)) == "SD card" && std::string(deviceName(Device::Usb)) == "USB drive");
	// Every refusal reason has a text (None has none) and clean wording; each says why in plain words.
	for (int i = 0; i <= static_cast<int>(InstallRefusal::NoAppDir); i++) {
		const InstallRefusal r = static_cast<InstallRefusal>(i);
		const std::string t = refusalText(r);
		CHECK(r == InstallRefusal::None ? t.empty() : (!t.empty() && cleanWording(t)));
	}
}

// ---- Increment 9: ProgressText (what Detail's primary area says) ----
static std::string captionOf(const PrimaryView& v) {
	std::string s;
	for (const CaptionLine& l : v.caption) s += (s.empty() ? "" : " | ") + l.text;
	return s;
}

// A JobView as Detail's snapshot holds it.
static JobView jv(JobId id, const char* slug, JobState st, JobKind kind = JobKind::Install) {
	JobView v;
	v.id = id;
	v.slug = slug;
	v.name = std::string("Name of ") + slug;
	v.state = st;
	v.kind = kind;
	return v;
}

// pickFromSnapshot: what Detail derives from the snapshot (Increment 9 review: moved out of the screen so it can be tested).
static void testPickFromSnapshot() {
	{ // the app's own user job wins; another app's and an internal one are not it
		JobSnapshot s;
		JobView other = jv(1, "Other", JobState::Downloading);
		other.position = 0;
		JobView clean = jv(2, "Mine", JobState::Installing, JobKind::Cleanup);
		clean.internal = true;
		JobView mine = jv(4, "Mine", JobState::Queued);
		mine.position = 1;
		s.line = {other, clean, mine};
		s.history = {jv(9, "Mine", JobState::Failed)};
		const SnapshotPick p = pickFromSnapshot(s, "Mine");
		CHECK(p.in.hasActive && p.activeId == 4 && p.failedId == 0 && p.in.active.state == JobState::Queued);
		CHECK(p.in.active.position == 1 && p.in.active.aheadName == "Name of Other"); // "Starts after <the job ahead>"
		CHECK(primaryView(p.in).kind == PrimaryKind::Queued && primaryView(p.in).label == "Queued · 2nd in line");
		CHECK(!pickFromSnapshot(s, "Nobody").in.hasActive);
	}
	{ // a Delete job of the app is its active job (Increment 12): "Deleting…" with no percentage for a one-step delete, "Queued" behind another job
		JobSnapshot s;
		JobView del = jv(3, "Mine", JobState::Installing, JobKind::Delete);
		del.stageId = Stage::Deleting;
		del.position = 0;
		del.done = 0;
		del.total = 2;
		s.line = {del};
		SnapshotPick p = pickFromSnapshot(s, "Mine");
		CHECK(p.in.hasActive && p.activeId == 3 && p.in.active.isDelete);
		PrimaryView v = primaryView(p.in);
		CHECK(v.kind == PrimaryKind::Working && v.label == "Deleting…" && v.fraction < 0 && v.chip.empty());
		CHECK(v.caption.size() == 1 && v.caption[0].text.find("don't turn off") != std::string::npos);
		s.line[0].total = 12;
		s.line[0].done = 6;
		v = primaryView(pickFromSnapshot(s, "Mine").in);
		CHECK(v.fraction > 0.49f && v.fraction < 0.51f && v.chip == "50%");
		JobView other = jv(1, "Other", JobState::Downloading);
		other.position = 0;
		del.state = JobState::Queued;
		del.stageId = Stage::Waiting;
		del.position = 1;
		s.line = {other, del};
		v = primaryView(pickFromSnapshot(s, "Mine").in);
		CHECK(v.kind == PrimaryKind::Queued && v.label == "Queued · 2nd in line" && v.caption[0].text == "Deletes after Name of Other");
		// A Failed Delete in the history leaves the app as it was, with the reason for the Delete pill; a Done one (the app is gone) leaves nothing.
		JobSnapshot h;
		JobView fd = jv(7, "Mine", JobState::Failed, JobKind::Delete);
		fd.error = "Some files or folders couldn't be deleted. Try again.";
		h.history = {fd, jv(5, "Mine", JobState::Done)};
		const SnapshotPick hp = pickFromSnapshot(h, "Mine");
		CHECK(!hp.in.hasActive && hp.in.last == PrimaryInput::Last::None && hp.in.deleteFailure == fd.error && hp.failedId == 0);
		h.history = {jv(8, "Mine", JobState::Done, JobKind::Delete), jv(5, "Mine", JobState::Failed)};
		CHECK(pickFromSnapshot(h, "Mine").in.deleteFailure.empty() && pickFromSnapshot(h, "Mine").in.last == PrimaryInput::Last::None);
	}
	{ // a running job: the stage and the numbers come over
		JobSnapshot s;
		JobView v = jv(5, "Mine", JobState::Downloading);
		v.stageId = Stage::Downloading;
		v.done = 3;
		v.total = 9;
		v.position = 0;
		s.line = {v};
		const SnapshotPick p = pickFromSnapshot(s, "Mine");
		CHECK(p.in.active.stage == Stage::Downloading && p.in.active.done == 3 && p.in.active.total == 9 && p.in.active.etaSeconds < 0);
	}
	{ // history is newest first: the app's NEWEST Install/Update entry decides; Try again replaces exactly that Failed entry
		JobSnapshot s;
		JobView f7 = jv(7, "A", JobState::Failed);
		f7.error = "The download was damaged. Please try again.";
		JobView f3 = jv(3, "A", JobState::Failed);
		f3.error = "older";
		s.history = {f7, jv(6, "B", JobState::Done), f3};
		SnapshotPick p = pickFromSnapshot(s, "A");
		CHECK(!p.in.hasActive && p.in.last == PrimaryInput::Last::Failed && p.failedId == 7 && p.in.lastError == f7.error && !p.in.lastCardMaybeChanged);
		CHECK(pickFromSnapshot(s, "B").in.last == PrimaryInput::Last::Done && pickFromSnapshot(s, "B").failedId == 0);
		// B has no failure: no failed id even though A has two
		// a later success hides the older failure: no Try again for it
		s.history = {jv(9, "A", JobState::Done), f7, f3};
		p = pickFromSnapshot(s, "A");
		CHECK(p.in.last == PrimaryInput::Last::Done && p.failedId == 0);
		// a failure after a success: that one is the one retried (id 11, not 7)
		JobView f11 = jv(11, "A", JobState::Failed);
		f11.cardMaybeChanged = true;
		f11.error = kJournalRestartText;
		s.history = {f11, jv(9, "A", JobState::Done), f7};
		p = pickFromSnapshot(s, "A");
		CHECK(p.failedId == 11 && p.in.lastError == kJournalRestartText && p.in.lastCardMaybeChanged);
		// a Delete entry ends the search: the app was deleted since, so nothing is said about the install before it
		s.history = {jv(12, "A", JobState::Done, JobKind::Delete), f11};
		p = pickFromSnapshot(s, "A");
		CHECK(p.in.last == PrimaryInput::Last::None && p.failedId == 0);
		// cancelled entries (never in history, but be safe) say nothing
		s.history = {jv(13, "A", JobState::Cancelled), f11};
		CHECK(pickFromSnapshot(s, "A").in.last == PrimaryInput::Last::None);
	}
}

static void testProgressText() {
	// fractions
	CHECK(fraction(0, 0) == -1.0f && fraction(5, 0) == -1.0f);
	CHECK(fraction(0, 100) == 0.0f && fraction(50, 100) == 0.5f && fraction(100, 100) == 1.0f && fraction(500, 100) == 1.0f);
	CHECK(fraction(UINT64_C(1) << 40, UINT64_C(1) << 41) == 0.5f);
	// the chip: 1% steps, never 100% before the end, nothing while unknown
	CHECK(percentChip(-1) == "" && percentChip(0) == "0%" && percentChip(0.42f) == "42%" && percentChip(0.999f) == "99%");
	CHECK(percentChip(0.9999999f) == "99%" && percentChip(1.0f) == "100%" && percentChip(2.0f) == "100%");
	// MB formatting: floored to 0.1 MB, total rounded, done never above total
	const uint64_t MB = 1024 * 1024;
	CHECK(transferredText(0, 11 * MB) == "0.0 of 11.0 MB");
	CHECK(transferredText(4 * MB + MB * 6 / 10 + 100, 11 * MB) == "4.6 of 11.0 MB");
	CHECK(transferredText(4 * MB + MB * 6 / 10 - 100, 11 * MB) == "4.5 of 11.0 MB");
	CHECK(transferredText(11 * MB, 11 * MB) == "11.0 of 11.0 MB");
	CHECK(transferredText(11 * MB + MB * 95 / 100, 11 * MB + MB * 96 / 100) == "11.9 of 12.0 MB"); // the total rounds up, done floors
	CHECK(transferredText(12 * MB, 11 * MB) == "11.0 of 11.0 MB");                       // over the total: capped
	CHECK(transferredText(100 * MB, 1000 * MB) == "100.0 of 1000.0 MB");
	CHECK(transferredText(340 * 1024, 800 * 1024) == "336 of 800 KB");                   // under 1 MB: KB in 16 KB steps
	CHECK(transferredText(0, 22277) == "0 of 22 KB");
	CHECK(transferredText(4 * MB + MB * 6 / 10 + 100, 0) == "4.6 MB so far");                  // unknown total
	// quantisation: over a whole 11 MB download in 1 KB steps the text changes at most once per 0.1 MB, the chip once per 1%
	{
		std::set<std::string> texts, chips;
		std::string prev;
		int changes = 0;
		for (uint64_t d = 0; d <= 11 * MB; d += 1024) {
			const std::string t = transferredText(d, 11 * MB);
			if (t != prev) { changes++; prev = t; }
			texts.insert(t);
			chips.insert(percentChip(fraction(d, 11 * MB)));
		}
		CHECK(texts.size() <= 111 && changes == (int)texts.size()); // 0.0 .. 11.0 MB, each string once, in order
		CHECK(chips.size() == 101);
	}
	// ordinals
	CHECK(ordinal(1) == "1st" && ordinal(2) == "2nd" && ordinal(3) == "3rd" && ordinal(4) == "4th" && ordinal(10) == "10th");
	CHECK(ordinal(11) == "11th" && ordinal(12) == "12th" && ordinal(13) == "13th" && ordinal(14) == "14th");
	CHECK(ordinal(21) == "21st" && ordinal(22) == "22nd" && ordinal(23) == "23rd" && ordinal(101) == "101st" && ordinal(111) == "111th" &&
	      ordinal(112) == "112th" && ordinal(113) == "113th");
	// time left
	CHECK(etaText(-1) == "" && etaText(0) == "a few seconds left" && etaText(9.9) == "a few seconds left");
	CHECK(etaText(10) == "about 10 s left" && etaText(37) == "about 40 s left" && etaText(40) == "about 40 s left" && etaText(54.9) == "about 55 s left");
	CHECK(etaText(55) == "about 1 min left" && etaText(59.9) == "about 1 min left" && etaText(60) == "about 1 min left" && etaText(61) == "about 2 min left" && etaText(125) == "about 3 min left" && etaText(3599) == "about 60 min left");
	CHECK(etaText(3600) == "over an hour left" && etaText(1e9) == "over an hour left");
	// the rate estimator: nothing for the first three samples (1.5 s), then bytes / seconds, a retry from zero starts over
	{
		RateEstimator r;
		CHECK(r.etaSeconds(0, 1000) == -1);
		r.sample(0, 1000);            // the first call only anchors
		r.sample(100000, 1200);       // < 500 ms later: ignored
		CHECK(r.etaSeconds(100000, 1000000) == -1);
		for (int i = 1; i <= 3; i++) {
			r.sample((uint64_t)i * 500000, 1000 + 1000u * i); // 500 KB per second
			if (i < 3) CHECK(r.etaSeconds(i * 500000, 5000000) == -1);
		}
		CHECK(std::abs(r.bytesPerSecond() - 500000) < 1);
		CHECK(std::abs(r.etaSeconds(1500000, 5000000) - 7.0) < 0.01);
		CHECK(r.etaSeconds(5000000, 5000000) == -1 && r.etaSeconds(100, 0) == -1);
		r.sample(0, 9000); // bytes went backwards (a retry from zero): start over
		CHECK(r.etaSeconds(0, 5000000) == -1 && r.bytesPerSecond() == 0);
		RateEstimator stalled;
		stalled.sample(0, 0);
		for (int i = 1; i <= 5; i++) stalled.sample(0, 1000u * i); // nothing arrives: no estimate (rate under 1 byte/s)
		CHECK(stalled.etaSeconds(0, 1000) == -1);
	}

	// ---- the primary view ----
	PrimaryInput in;
	in.archiveSize = 11 * MB;
	in.uncompressedSize = 34 * MB;
	in.device = Device::Sd;
	{
		PrimaryView v = primaryView(in);
		CHECK(v.kind == PrimaryKind::Download && v.label == "Download" && v.enabled);
		CHECK(captionOf(v) == "11.0 MB download · 34.0 MB on SD card");
		in.device = Device::Usb;
		CHECK(captionOf(primaryView(in)) == "11.0 MB download · 34.0 MB on USB drive");
		in.device = Device::None;
		CHECK(captionOf(primaryView(in)) == "11.0 MB download");
		in.device = Device::Sd;
	}
	{ // can't be installed: the reason in the caption, disabled, for every refusal; BadArchiveSize splits on the size
		PrimaryInput c = in;
		c.refusal = InstallRefusal::BadMd5;
		PrimaryView v = primaryView(c);
		CHECK(v.kind == PrimaryKind::CantInstall && v.label == "Can't be installed" && !v.enabled && captionOf(v) == refusalText(InstallRefusal::BadMd5));
		c.refusal = InstallRefusal::BadArchiveSize;
		c.archiveSize = UINT64_C(4) << 30;
		CHECK(captionOf(primaryView(c)) == "This app's download is too large.");
		c.archiveSize = (UINT64_C(4) << 30) + 12345;
		CHECK(captionOf(primaryView(c)) == "This app's download is too large.");
		c.archiveSize = 0;
		CHECK(captionOf(primaryView(c)) == "This app's download information is incomplete.");
		CHECK(refusalText(InstallRefusal::BadArchiveSize, UINT64_C(5) << 30) == refusalText(InstallRefusal::ArchiveTooLarge));
		// the refusal wins over a leftover Failed row, but a live job wins over the refusal (it can't have been queued, but the job is the truth)
		c.last = PrimaryInput::Last::Failed;
		CHECK(primaryView(c).kind == PrimaryKind::CantInstall);
	}
	{ // queued
		PrimaryInput q = in;
		q.hasActive = true;
		q.active.state = JobState::Queued;
		q.active.position = 1;
		q.active.aheadName = "Eject DVD";
		PrimaryView v = primaryView(q);
		CHECK(v.kind == PrimaryKind::Queued && v.label == "Queued · 2nd in line" && v.enabled && captionOf(v) == "Starts after Eject DVD");
		q.active.position = 2;
		CHECK(primaryView(q).label == "Queued · 3rd in line");
		q.active.position = 0;
		q.active.aheadName.clear();
		v = primaryView(q);
		CHECK(v.label == "Queued · 1st in line" && captionOf(v) == "Starts soon");
		q.active.position = 10;
		CHECK(primaryView(q).label == "Queued · 11th in line");
		q.active.position = -1;
		CHECK(primaryView(q).label == "Queued");
	}
	{ // downloading
		PrimaryInput d = in;
		d.hasActive = true;
		d.active.state = JobState::Downloading;
		d.active.stage = Stage::Downloading;
		d.active.done = 4 * MB + MB * 6 / 10 + 5;
		d.active.total = 11 * MB;
		PrimaryView v = primaryView(d);
		CHECK(v.kind == PrimaryKind::Working && v.label == "Downloading…" && v.chip == "41%" && std::abs(v.fraction - 0.4182f) < 0.001f);
		CHECK(captionOf(v) == "4.6 of 11.0 MB | Keep browsing, it carries on");
		d.active.etaSeconds = 37;
		CHECK(captionOf(primaryView(d)) == "4.6 of 11.0 MB · about 40 s left | Keep browsing, it carries on");
		d.active.total = 0; // no Content-Length yet: indeterminate, no chip
		v = primaryView(d);
		CHECK(v.fraction < 0 && v.chip.empty() && v.label == "Downloading…");
		d.active.cancelling = true;
		CHECK(primaryView(d).label == "Cancelling…" && primaryView(d).fraction < 0 && captionOf(primaryView(d)) == "Stopping the download");
		d.active.state = JobState::Verifying;
		d.active.stage = Stage::Verifying;
		CHECK(captionOf(primaryView(d)) == "Stopping the download");
		d.active.state = JobState::Installing; // the unpacking cannot "stop a download": say what is true
		d.active.stage = Stage::Extracting;
		CHECK(primaryView(d).label == "Cancelling…" && captionOf(primaryView(d)) == "Stopping…");
		d.active.state = JobState::Finalizing;
		d.active.stage = Stage::Finalizing;
		CHECK(captionOf(primaryView(d)) == "Stopping…");
	}
	{ // checking, installing, finishing
		PrimaryInput w = in;
		w.hasActive = true;
		w.active.state = JobState::Verifying;
		w.active.stage = Stage::Verifying;
		w.active.done = 5; w.active.total = 10;
		PrimaryView v = primaryView(w);
		CHECK(v.kind == PrimaryKind::Working && v.label == "Checking…" && v.fraction < 0 && v.chip.empty());
		w.active.state = JobState::Installing;
		w.active.stage = Stage::Extracting;
		w.active.done = 5 * MB; w.active.total = 20 * MB;
		v = primaryView(w);
		CHECK(v.label == "Installing…" && v.chip == "25%" && std::abs(v.fraction - 0.25f) < 1e-6f);
		CHECK(captionOf(v) == "Please don't turn off your console or remove the SD card");
		w.device = Device::Usb;
		CHECK(captionOf(primaryView(w)) == "Please don't turn off your console or remove the USB drive");
		w.device = Device::Sd;
		w.active.stage = Stage::Committing;
		v = primaryView(w);
		CHECK(v.label == "Installing…" && v.fraction < 0 && v.chip.empty()); // the commit has no measure
		w.active.state = JobState::Finalizing;
		w.active.stage = Stage::Finalizing;
		v = primaryView(w);
		CHECK(v.label == "Finishing…" && v.fraction < 0 && captionOf(v) == "Please don't turn off your console or remove the SD card");
		w.active.state = JobState::Installing;
		w.active.stage = Stage::Checking; // the journal check at job start
		CHECK(primaryView(w).label == "Starting…" && primaryView(w).fraction < 0);
		w.active.state = JobState::AwaitingConfirmation;
		CHECK(primaryView(w).kind == PrimaryKind::Working);
	}
	{ // failed: the reason, and "Nothing was changed" only when that is true (a field, never a comparison of texts)
		PrimaryInput f = in;
		f.last = PrimaryInput::Last::Failed;
		f.lastError = installErrorText(InstallError::Damaged);
		PrimaryView v = primaryView(f);
		CHECK(v.kind == PrimaryKind::Failed && v.label == "Try again" && v.enabled && v.caption.size() == 2);
		CHECK(v.caption[0].warn && v.caption[0].text == "The download was damaged. Please try again." && !v.caption[0].optional);
		CHECK(!v.caption[1].warn && v.caption[1].optional);
		// the reassurance breaks after "changed", so no line is left with a lone "card."
		CHECK(v.caption[1].text == "Nothing was changed\non your SD card.");
		f.device = Device::Usb;
		CHECK(primaryView(f).caption[1].text == "Nothing was changed\non your USB drive.");
		f.device = Device::Sd;
		// the card may not be settled (an interrupted install, a journal blocker): the reason stays, the reassurance does not,
		// whatever the words of the reason are
		f.lastCardMaybeChanged = true;
		for (const std::string& why : {installErrorText(InstallError::Interrupted), std::string(kJournalRestartText), std::string(kJournalUnreadableText),
		                               std::string("Something else")}) {
			f.lastError = why;
			v = primaryView(f);
			CHECK(v.caption.size() == 1 && v.caption[0].text == why && captionOf(v).find("Nothing was changed") == std::string::npos);
		}
		f.lastCardMaybeChanged = false;
		// a rolled-back commit: the reason does not repeat "Nothing was changed"; the one line says it, once
		f.lastError = installErrorText(InstallError::CommitFailed, Device::Sd);
		v = primaryView(f);
		CHECK(v.caption.size() == 2 && v.caption[0].text.find("Nothing was changed") == std::string::npos);
		// the app left the catalog: Try again is disabled and says why
		f.lastError = installErrorText(InstallError::Damaged);
		f.inCatalog = false;
		v = primaryView(f);
		CHECK(v.kind == PrimaryKind::Failed && !v.enabled && v.caption.size() == 2 && v.caption[1].text == "No longer in the catalog");
		f.inCatalog = true;
		f.lastError.clear();
		CHECK(primaryView(f).caption[0].text == "Something went wrong.");
	}
	{ // (Increment 10) a flagged app is a normal Download: the question comes from App's confirm dialog, not from this capsule
		PrimaryInput f = in;
		PrimaryView v = primaryView(f);
		CHECK(v.kind == PrimaryKind::Download && v.enabled && v.label == "Download");
		f.refusal = InstallRefusal::NoArchiveUrl; // the catalog's own refusal still wins
		CHECK(primaryView(f).kind == PrimaryKind::CantInstall && captionOf(primaryView(f)) == refusalText(InstallRefusal::NoArchiveUrl));
		f.refusal = InstallRefusal::None;
		f.hasActive = true; // a job waiting for the user's OK
		f.active.state = JobState::AwaitingConfirmation;
		f.active.stage = Stage::Confirming;
		v = primaryView(f);
		CHECK(v.kind == PrimaryKind::Working && v.label == "Waiting for your OK" && v.fraction == 0 && v.chip.empty()); // still, no percentage
		CHECK(captionOf(v) == "Nothing has been added yet");
		CHECK(std::string(stageLabel(Stage::Confirming)) == "Waiting for your OK" && stateForStage(Stage::Confirming) == JobState::AwaitingConfirmation);
		f.active.cancelling = true; // cancelled while waiting: the usual "Cancelling" wording wins
		CHECK(primaryView(f).label == "Cancelling…");
		f.active.cancelling = false;
		f.active.state = JobState::Queued;
		CHECK(primaryView(f).kind == PrimaryKind::Queued);
	}
	{ // installed
		PrimaryInput d = in;
		d.last = PrimaryInput::Last::Done;
		PrimaryView v = primaryView(d);
		CHECK(v.kind == PrimaryKind::Installed && v.label == "Installed" && !v.enabled && captionOf(v) == "On your SD card");
	}
	// the interrupted/blocked texts really are the ones the runners produce
	CHECK(cardLabel(Device::Sd) == "SD card" && cardLabel(Device::Usb) == "USB drive" && cardLabel(Device::None) == "SD card or USB drive");
	// wording: nothing the primary area can say is a security claim
	for (JobState st : {JobState::Queued, JobState::Downloading, JobState::Verifying, JobState::Installing, JobState::Finalizing, JobState::AwaitingConfirmation}) {
		for (Stage sg : {Stage::Waiting, Stage::Checking, Stage::Downloading, Stage::Verifying, Stage::Extracting, Stage::Committing, Stage::Finalizing}) {
			PrimaryInput w = in;
			w.hasActive = true;
			w.active.state = st;
			w.active.stage = sg;
			w.active.etaSeconds = 30;
			w.active.total = 100;
			w.active.aheadName = "Some App";
			const PrimaryView v = primaryView(w);
			CHECK(cleanWording(v.label + " " + captionOf(v) + " " + v.chip));
		}
	}
	for (PrimaryInput::Last l : {PrimaryInput::Last::None, PrimaryInput::Last::Done, PrimaryInput::Last::Failed}) {
		PrimaryInput w = in;
		w.last = l;
		w.lastError = "x";
		const PrimaryView v = primaryView(w);
		CHECK(cleanWording(v.label + " " + captionOf(v)));
	}
	// the dev option that lets Detail show a whole dev job
	{
		DevOptions o;
		DevOptions::parseFile("devjobs=3\ndevjobslug=Eject_DVD\nscreen=detail:Eject_DVD\n", o);
		CHECK(o.devJobSlug == "Eject_DVD" && o.screen == "detail:Eject_DVD");
		CHECK(o.active().find("devjobslug=Eject_DVD") != std::string::npos && o.describe().find("devjobslug=Eject_DVD") != std::string::npos);
		CHECK(DevOptions().active().find("devjobslug") == std::string::npos);
		setenv("OPENSHOP_DEVJOBSLUG", " gxgeo ", 1);
		CHECK(DevOptions::load("/nonexistent-openshop-dir").devJobSlug == "gxgeo");
		unsetenv("OPENSHOP_DEVJOBSLUG");
		{
			DevOptions o;
			DevOptions::parseFile("devtoast=installed,deleted:Some_Name,notice\n", o);
			CHECK(o.devToast == "installed,deleted:Some_Name,notice");
			CHECK(o.active().find("devtoast=installed,deleted:Some_Name,notice") != std::string::npos);
			CHECK(DevOptions().active().find("devtoast") == std::string::npos);
			setenv("OPENSHOP_DEVTOAST", " failed ", 1);
			CHECK(DevOptions::load("/nonexistent-openshop-dir").devToast == "failed");
			unsetenv("OPENSHOP_DEVTOAST");
		}
		// the failure kind for the long reasons, and badmd5 reported on its own (it also applies to Detail's Download)
		DevOptions k;
		DevOptions::parseFile("devjobs=1\ndevjobfail=1\ndevjobfailkind=restart\nbadmd5=1\n", k);
		CHECK(k.devJobFailKind == "restart" && k.active().find("devjobfailkind=restart") != std::string::npos);
		CHECK(k.active().find("badmd5=1") != std::string::npos && k.describe().find("badmd5=1") != std::string::npos);
		CHECK(k.active().find("install=") == std::string::npos);
		CHECK(DevOptions().active().find("badmd5") == std::string::npos && DevOptions().describe().find("badmd5") == std::string::npos);
	}
}

// App::pollConfirmation's decision and the dialog's arming delay (Increment 10 review).
static void testConfirmFlow() {
	auto view = [](JobId id, bool pending, bool internal = false) {
		JobView v;
		v.id = id;
		v.confirmPending = pending;
		v.internal = internal;
		return v;
	};
	JobSnapshot snap;
	// nothing waiting: nothing happens, whatever is open
	CHECK(decideConfirmation(snap, false, 0, false).action == ConfirmAction::None);
	snap.line = {view(1, false), view(2, false)};
	CHECK(decideConfirmation(snap, false, 0, false).action == ConfirmAction::None);
	// a question appears: raised (the first waiting job in line order), but not mid-transition and not over another dialog
	snap.line = {view(1, false), view(2, true), view(3, true)};
	ConfirmDecision d = decideConfirmation(snap, false, 0, false);
	CHECK(d.action == ConfirmAction::Raise && d.id == 2);
	CHECK(decideConfirmation(snap, false, 0, true).action == ConfirmAction::None);  // fading
	CHECK(decideConfirmation(snap, true, 0, false).action == ConfirmAction::None);  // a user dialog is open (never touched, never closed)
	CHECK(decideConfirmation(snap, true, 0, true).action == ConfirmAction::None);
	// an internal job never raises
	snap.line = {view(4, true, /*internal=*/true)};
	CHECK(decideConfirmation(snap, false, 0, false).action == ConfirmAction::None);
	// keep: the dialog owned by a job whose question is still open
	snap.line = {view(5, true), view(6, true)};
	CHECK(decideConfirmation(snap, true, 5, false).action == ConfirmAction::None);
	CHECK(decideConfirmation(snap, true, 5, true).action == ConfirmAction::None);
	// close: its job answered / was cancelled / left the line; only that dialog is closed, a user's is not
	snap.line = {view(5, false), view(6, true)};
	d = decideConfirmation(snap, true, 5, false);
	CHECK(d.action == ConfirmAction::Close && d.id == 5);
	CHECK(decideConfirmation(snap, true, 0, false).action == ConfirmAction::None);
	CHECK(decideConfirmation(snap, true, 6, false).action == ConfirmAction::None);  // job 6's own dialog stays when job 5's is gone
	snap.line.clear();
	CHECK(decideConfirmation(snap, true, 5, true).action == ConfirmAction::Close);  // closes even mid-transition
	// re-raise: a dialog dropped by resetTo / a Refresh while the job still waits comes back, once nothing runs
	snap.line = {view(5, true)};
	CHECK(decideConfirmation(snap, false, 0, true).action == ConfirmAction::None);
	d = decideConfirmation(snap, false, 0, false);
	CHECK(d.action == ConfirmAction::Raise && d.id == 5);

	// arming: 0 = armed at once; otherwise armed from armAtMs on (wrap-safe)
	CHECK(confirmArmed(0, 0) && confirmArmed(123456, 0));
	CHECK(!confirmArmed(1000, 1250) && !confirmArmed(1249, 1250) && confirmArmed(1250, 1250) && confirmArmed(5000, 1250));
	CHECK(!confirmArmed(0xFFFFFF00u, 0x00000050u) && confirmArmed(0x00000060u, 0x00000050u)); // across the 32-bit wrap
}

// The confirm dialogs' wording and the question channel on a ProgressCell (Increment 10).
static void testConfirmTexts() {
	AppEntry a;
	CHECK(confirmFlags(a) == 0);
	a.flags = {"AI_ASSISTED"};
	CHECK(confirmFlags(a) == 0); // an information chip only, never a dialog
	a.flags = {"WRITES_TO_NAND"};
	CHECK(confirmFlags(a) == kFlagNand);
	a.flags = {"DEPRECATED", "AI_ASSISTED"};
	CHECK(confirmFlags(a) == kFlagDeprecated);
	a.flags = {"WRITES_TO_NAND", "DEPRECATED", "AI_ASSISTED"};
	CHECK(confirmFlags(a) == (kFlagNand | kFlagDeprecated));

	const char* kNandWarning = "This app can change your console's system memory. Using it incorrectly can make your Wii stop working.";
	ConfirmText t = flagConfirmText(kFlagNand, "PairMyDS3", Device::Sd);
	CHECK(t.title == "Install PairMyDS3?" && t.warning == kNandWarning && t.message.empty());
	CHECK(t.footnote == "Installs to: SD card" && t.confirmLabel == "Install");
	t = flagConfirmText(kFlagDeprecated, "TBCT", Device::Usb);
	CHECK(t.warning.empty() && t.message == "This app is marked as deprecated. It may be out of date or no longer work." && t.footnote == "Installs to: USB drive");
	t = flagConfirmText(kFlagNand | kFlagDeprecated, "WiiModLite", Device::Sd); // ONE dialog with both
	CHECK(t.warning == kNandWarning && !t.message.empty() && t.title == "Install WiiModLite?");
	CHECK(installsToLine(Device::None) == "Installs to: SD card or USB drive");
	// a long name is cut in the title, never trusted for the layout; control bytes can't get in
	t = flagConfirmText(kFlagNand, std::string(100, 'x'), Device::Sd);
	CHECK(t.title.size() <= 34 && t.title.find("...") != std::string::npos); // "Install " + 24 + "?"
	t = flagConfirmText(kFlagNand, "A\nB\x01", Device::Sd);
	CHECK(t.title.find('\n') == std::string::npos && t.title.find('\x01') == std::string::npos);

	// the post-validation question
	ConfirmRequest r;
	r.replaceDirs = {"wiimc"};
	t = folderConfirmText(r, "WiiMC-SS", Device::Sd, "sd");
	CHECK(t.title == "Replace the existing wiimc folder?");
	CHECK(t.message == "sd:/apps/wiimc is already on your SD card and doesn't look like part of WiiMC-SS. Files that WiiMC-SS also has will be replaced. Other files in the folder are kept.");
	CHECK(t.confirmLabel == "Replace" && t.footnote == "Installs to: SD card" && t.warning.empty());
	t = folderConfirmText(r, "WiiMC-SS", Device::Usb, "usb");
	CHECK(t.message.find("usb:/apps/wiimc is already on your USB drive") == 0 && t.footnote == "Installs to: USB drive");
	r.replaceDirs = {"wiimc", "Other"};
	t = folderConfirmText(r, "X", Device::Sd, "sd");
	CHECK(t.title == "Replace existing folders?" && t.message.find("sd:/apps/wiimc, sd:/apps/Other") != std::string::npos);
	r.replaceDirs.clear();
	r.undeclared = {"config"};
	t = folderConfirmText(r, "Foo", Device::Sd, "sd");
	CHECK(t.title == "Add a new folder?" && t.confirmLabel == "Continue");
	CHECK(t.message == "Foo wants to add a folder the shop didn't list: /config. Files already there with the same names will be replaced.");
	r.undeclared = {"config", "foo"};
	t = folderConfirmText(r, "Foo", Device::Sd, "sd");
	CHECK(t.title == "Add new folders?" && t.message.find("folders the shop didn't list: /config, /foo.") != std::string::npos);
	r.replaceDirs = {"wiimc"};
	t = folderConfirmText(r, "Foo", Device::Sd, "sd"); // both questions in one dialog
	CHECK(t.title == "Replace the existing wiimc folder?" && t.confirmLabel == "Replace" && t.message.find("\n\n") != std::string::npos &&
	      t.message.find("sd:/apps/wiimc") != std::string::npos && t.message.find("/config") != std::string::npos);
	// name == slug but another app's record was unreadable: the "can't tell" wording (never claims another app owns it)
	{
		ConfirmRequest u;
		u.unsureDirs = {"fullapp"};
		ConfirmText ut = folderConfirmText(u, "Full App", Device::Sd, "sd");
		CHECK(ut.title == "Use the existing fullapp folder?" && ut.confirmLabel == "Continue" && ut.footnote == "Installs to: SD card");
		CHECK(ut.message == "OpenShop can't tell whether sd:/apps/fullapp belongs to another app, because some app records couldn't be read. "
		                    "Files that Full App also has will be replaced. Other files in the folder are kept.");
		CHECK(ut.message.find("doesn't look like") == std::string::npos);
		u.undeclared = {"cfg"};
		ut = folderConfirmText(u, "Full App", Device::Usb, "usb"); // plus an undeclared folder: two paragraphs, same title
		CHECK(ut.title == "Use the existing fullapp folder?" && ut.message.find("\n\nFull App wants to add a folder") != std::string::npos);
		u.replaceDirs = {"other"}; // a foreign folder as well: the plural title, the foreign one decides the label
		ut = folderConfirmText(u, "Full App", Device::Sd, "sd");
		CHECK(ut.title == "Replace existing folders?" && ut.confirmLabel == "Replace" && ut.message.find("sd:/apps/other is already") == 0);
		for (const ConfirmText* c : {&ut}) CHECK(cleanWording(c->title + " " + c->message + " " + c->footnote + " " + c->confirmLabel));
		CHECK(ConfirmRequest{}.empty() && !u.empty());
		ConfirmRequest only;
		only.unsureDirs = {"x"};
		CHECK(!only.empty());
	}
	// Long lists are capped: three names, then "and N more", every name cut; each paragraph stays short enough to show whole at 640x480
	// (the dialog wraps 416 px of 17 pt text, about 50 characters a line, and App::drawDialog shows paragraphs separately).
	{
		ConfirmRequest big;
		for (int i = 0; i < 40; i++) big.replaceDirs.push_back(std::string(80, 'a' + i % 26));
		for (int i = 0; i < 40; i++) big.undeclared.push_back(std::string(70, 'A' + i % 26));
		big.unsureDirs = {std::string(90, 'u')};
		const ConfirmText bt = folderConfirmText(big, std::string(100, 'N'), Device::Usb, "usb");
		CHECK(bt.message.find("and 37 more") != std::string::npos && bt.message.find("aaaaaaaaaaaaaaaaaaaaaaaaa") == std::string::npos);
		size_t paras = 0, at = 0, longest = 0;
		for (;;) {
			const size_t br = bt.message.find("\n\n", at);
			const size_t len = (br == std::string::npos ? bt.message.size() : br) - at;
			longest = std::max(longest, len);
			paras++;
			if (br == std::string::npos) break;
			at = br + 2;
		}
		CHECK(paras == 3 && longest <= 360);
		CHECK(bt.title == "Replace existing folders?");
		// a long folder name would overflow the title line: the title drops the name, the body keeps it
		ConfirmRequest longDir;
		longDir.replaceDirs = {"priibootergui"};
		CHECK(folderConfirmText(longDir, "postLoader", Device::Sd, "sd").title == "Replace the existing folder?");
		CHECK(folderConfirmText(longDir, "postLoader", Device::Sd, "sd").message.find("sd:/apps/priibootergui is already") == 0);
		longDir.replaceDirs = {"wiimc"};
		CHECK(folderConfirmText(longDir, "X", Device::Sd, "sd").title == "Replace the existing wiimc folder?");
		longDir.replaceDirs.clear();
		longDir.unsureDirs = {"averyveryveryverylongname"};
		CHECK(folderConfirmText(longDir, "X", Device::Sd, "sd").title == "Use the existing folder?");
		ConfirmRequest few;
		few.undeclared = {"a", "b", "c"};
		CHECK(folderConfirmText(few, "X", Device::Sd, "sd").message.find("/a, /b, /c.") != std::string::npos); // three: all shown, no "more"
		few.undeclared.push_back("d");
		CHECK(folderConfirmText(few, "X", Device::Sd, "sd").message.find("/a, /b, /c and 1 more.") != std::string::npos);
	}
	for (const ConfirmText& c : {flagConfirmText(kFlagNand | kFlagDeprecated, "N", Device::Sd), t, folderConfirmText(r, "Foo", Device::Usb, "usb")})
		CHECK(cleanWording(c.title + " " + c.message + " " + c.warning + " " + c.footnote + " " + c.confirmLabel));

	// the question channel: published once, answered once, never re-read after the answer
	ProgressCell cell;
	CHECK(cell.confirmation() == nullptr && cell.confirmAnswer() == ProgressCell::Answer::None && !cell.answerConfirmation(true));
	ConfirmRequest q;
	q.undeclared = {"gxgeo"};
	cell.requestConfirmation(q);
	CHECK(cell.confirmation() && cell.confirmation()->undeclared.size() == 1 && cell.confirmation()->undeclared[0] == "gxgeo");
	CHECK(cell.confirmAnswer() == ProgressCell::Answer::None);
	CHECK(cell.answerConfirmation(false) && cell.confirmAnswer() == ProgressCell::Answer::No);
	CHECK(cell.confirmation() == nullptr && !cell.answerConfirmation(true) && cell.confirmAnswer() == ProgressCell::Answer::No); // the first answer stands
	// the queue follows the stage
	JobQueue jq;
	const JobId id = jq.add(JobKind::Install, specOf("a"));
	CHECK(startHead(jq) == id);
	jq.find(id)->cell->setStage(Stage::Confirming);
	jq.syncRunning();
	CHECK(jq.find(id)->state == JobState::AwaitingConfirmation && jq.busy() && jq.running()->id == id);
	jq.find(id)->cell->setStage(Stage::Extracting); // the worker moved on after a yes
	jq.syncRunning();
	CHECK(jq.find(id)->state == JobState::Installing);
	jq.find(id)->cell->setStage(Stage::Confirming);
	jq.syncRunning();
	CHECK(jq.cancel(id) && jq.find(id)->state == JobState::Cancelled && jq.find(id)->cell->cancelled()); // a cancel while waiting works
	jq.syncRunning();
	CHECK(jq.find(id)->state == JobState::Cancelled);
}

static void testInstallDevOption() {
	DevOptions o;
	DevOptions::parseFile("install=TinyLoad\nbadmd5=1\n", o);
	CHECK(o.installSlug == "TinyLoad" && o.testBadMd5);
	CHECK(o.describe().find("install=TinyLoad") != std::string::npos && o.active().find("install=TinyLoad") != std::string::npos);
	CHECK(o.active().find("badmd5=1") != std::string::npos);
	{ // undeclared=<folder> (Increment 10, DEBUGTOOLS builds act on it): parsed, reported, off by default
		DevOptions u;
		DevOptions::parseFile("install=gxgeo\nundeclared=gxgeo\n", u);
		CHECK(u.undeclared == "gxgeo" && u.active().find("undeclared=gxgeo") != std::string::npos && u.describe().find("undeclared=gxgeo") != std::string::npos);
		CHECK(DevOptions().undeclared.empty() && DevOptions().active().find("undeclared") == std::string::npos);
	}
	{ // stalemd5=<slug> (Increment 13, DEBUGTOOLS builds act on it): parsed, reported, off by default, also from the environment
		DevOptions u;
		DevOptions::parseFile("install=cavex\nstalemd5=cavex\n", u);
		CHECK(u.staleMd5 == "cavex" && u.active().find("stalemd5=cavex") != std::string::npos && u.describe().find("stalemd5=cavex") != std::string::npos);
		CHECK(DevOptions().staleMd5.empty() && DevOptions().active().find("stalemd5") == std::string::npos);
		setenv("OPENSHOP_STALEMD5", " TinyLoad ", 1);
		CHECK(DevOptions::load("/nonexistent-openshop-dir").staleMd5 == "TinyLoad");
		unsetenv("OPENSHOP_STALEMD5");
	}
	CHECK(DevOptions().active().find("install") == std::string::npos && DevOptions().installSlug.empty() && !DevOptions().testBadMd5);
	setenv("OPENSHOP_DEV_INSTALL", " Eject_DVD ", 1);
	setenv("OPENSHOP_TEST_BAD_MD5", "1", 1);
	const DevOptions e = DevOptions::load("/nonexistent-openshop-dir");
	CHECK(e.installSlug == "Eject_DVD" && e.testBadMd5);
	setenv("OPENSHOP_TEST_BAD_MD5", "0", 1);
	CHECK(!DevOptions::load("/nonexistent-openshop-dir").testBadMd5);
	unsetenv("OPENSHOP_DEV_INSTALL");
	unsetenv("OPENSHOP_TEST_BAD_MD5");
}

// ---- Increment 11: the installed-apps scan, the index, and the Update / Installed views ----------------------------------------------------------------------------

static void putManifest(const std::string& root, const std::string& slug, const std::string& version, const std::string& dir,
                        const std::string& device = "sd") {
	Manifest m = sampleManifest(slug);
	m.version = version;
	m.device = device;
	m.dirs[0].path = "apps/" + dir;
	m.dirs[0].files = {{"apps/" + dir + "/boot.dol"}};
	m.dirs[0].createdSubdirs.clear();
	m.files.clear();
	m.createdDirs.clear();
	validateManifest(m);
	CHECK(saveManifest(root, m));
}

static std::string metaXml(const std::string& name, const std::string& version) {
	return "<?xml version=\"1.0\"?><app><name>" + name + "</name><version>" + version + "</version></app>";
}

static const ScanApp* scanFind(const ScanResult& r, const std::string& dir) {
	for (const ScanApp& a : r.apps)
		if (a.dir == dir) return &a;
	return nullptr;
}

static void testScanDevice() {
	RecTemp t;
	const std::string& R = t.path;
	putManifest(R, "wiimc", "1.2.3", "WiiMC");   // an OpenShop install, folder present
	put(R + "/apps/WiiMC/boot.dol", "x");
	put(R + "/apps/WiiMC/meta.xml", metaXml("Should not be read", "9.9")); // a manifest-covered folder is never opened
	putManifest(R, "ghost", "1.0", "ghostdir");  // folder gone: stale
	putManifest(R, "foreign", "1.0", "foreigndir", "usb"); // written for the other device: unusable here
	put(R + "/apps/foreigndir/boot.dol", "x");
	put(R + "/apps/TinyLoad/meta.xml", metaXml("Tiny Load", "0.1"));   // a hand install
	put(R + "/apps/TinyLoad/boot.dol", "x");
	put(R + "/apps/nometa/boot.dol", "x");                              // a folder without meta.xml
	put(R + "/apps/afile", "i am a file, not an app");
	put(R + "/apps/.hidden/meta.xml", metaXml("H", "1"));
	put(R + "/apps/__MACOSX/meta.xml", metaXml("M", "1"));
	put(R + "/apps/openshop-case/meta.xml", metaXml("Mixed", "2"));
	put(R + "/apps/OpenShop/bgm.mp3", "x");

	ScanResult r = scanDevice(R, "sd");
	CHECK(r.listed && !r.cancelled && !r.foldersTruncated && !r.manifestsTruncated);
	CHECK(r.manifests == 2 && r.corrupt == 1 && r.stale == 1);
	const ScanApp* wm = scanFind(r, "WiiMC");
	CHECK(wm && wm->manifestSlug == "wiimc" && wm->version == "1.2.3" && !wm->hasMeta && wm->name.empty()); // the manifest's version, no open
	const ScanApp* tl = scanFind(r, "TinyLoad");
	CHECK(tl && tl->manifestSlug.empty() && tl->version == "0.1" && tl->name == "Tiny Load" && tl->hasMeta);
	CHECK(scanFind(r, "nometa") && !scanFind(r, "nometa")->hasMeta);
	CHECK(!scanFind(r, "afile"));                                        // a plain file is not an app
	CHECK(!scanFind(r, "OpenShop") && !scanFind(r, ".hidden") && !scanFind(r, "__MACOSX") && !scanFind(r, "ghostdir"));
	CHECK(scanFind(r, "foreigndir") && scanFind(r, "foreigndir")->manifestSlug.empty()); // its manifest is foreign: a plain folder
	CHECK(scanFind(r, "openshop-case"));                                 // only the exact (case-folded) name OpenShop is skipped
	// Cost: meta.xml opened once for every folder the manifests do not cover, a stat only for a miss.
	// opened: TinyLoad, nometa, afile, foreigndir, openshop-case = 5; stat: nometa, afile, foreigndir (no meta.xml) = 3
	CHECK(r.metaOpened == 5 && r.statCalls == 3);
	CHECK(r.folders == 9 && r.apps.size() == 5);

	// A scan never writes: the tree is unchanged.
	size_t before = 0, after = 0;
	for (auto& e : fs::recursive_directory_iterator(R)) { (void)e; before++; }
	(void)scanDevice(R, "sd");
	for (auto& e : fs::recursive_directory_iterator(R)) { (void)e; after++; }
	CHECK(before == after);

	// Cancel: polled per folder, the result says so.
	{
		ScanOptions o;
		int polls = 0;
		o.cancelled = [&] { return ++polls > 3; };
		ScanResult c = scanDevice(R, "sd", o);
		CHECK(c.cancelled);
	}
	// Caps: more folders than the cap -> truncated (ownership unknown), at most `maxApps` kept.
	{
		ScanOptions o;
		o.maxFolders = 3;
		ScanResult c = scanDevice(R, "sd", o);
		CHECK(c.foldersTruncated && c.folders == 3);
		ScanOptions o2;
		o2.maxApps = 2;
		ScanResult c2 = scanDevice(R, "sd", o2);
		CHECK(c2.foldersTruncated && c2.apps.size() == 2);
	}
	// The timing hook fills the *Ms fields.
	{
		ScanOptions o;
		uint32_t tick = 0;
		o.nowMs = [&] { return tick += 5; };
		ScanResult c = scanDevice(R, "sd", o);
		CHECK(c.listMs == 5 && c.manifestMs == 5 && c.metaMs == 5 && c.totalMs == 20); // five clock reads, one per phase edge
	}
}

// apps/ itself cannot be listed, every other directory can (a flaky card read at the wrong moment).
static bool failAppsList(const std::string& dir, std::vector<std::string>& names) {
	if (dir.size() >= 5 && dir.compare(dir.size() - 5, 5, "/apps") == 0) return false;
	std::error_code ec;
	names.clear();
	for (const auto& e : fs::directory_iterator(dir, ec)) names.push_back(e.path().filename().string());
	return !ec;
}

static void testScanEdges() {
	{ // no apps/ at all: listed=false, nothing found, nothing thrown
		RecTemp t;
		ScanResult r = scanDevice(t.path, "sd");
		CHECK(!r.listed && r.apps.empty() && !r.cancelled);
	}
	{ // apps/ cannot be listed (flaky card): the manifests are trusted as they are, hand installs cannot be found
		RecTemp t;
		putManifest(t.path, "wiimc", "1.0", "WiiMC");
		put(t.path + "/apps/Other/meta.xml", metaXml("Other", "1"));
		ScanOptions o;
		o.ops.list = failAppsList;
		ScanResult r = scanDevice(t.path, "sd", o);
		CHECK(!r.listed);
		const ScanApp* a = scanFind(r, "WiiMC");
		CHECK(a && a->manifestSlug == "wiimc" && a->version == "1.0" && r.stale == 0);
	}
	{ // a manifest without a version falls back to meta.xml's; the folder named like the slug is the app's own among several
		RecTemp t;
		Manifest m = sampleManifest("wii64");
		m.version = "x";
		m.dirs.clear();
		m.dirs.push_back({"apps/wii64-extra", true, false, {{"apps/wii64-extra/a"}}, {}, true});
		m.dirs.push_back({"apps/Wii64", true, false, {{"apps/Wii64/boot.dol"}}, {}, true});
		m.files.clear();
		m.createdDirs.clear();
		validateManifest(m);
		CHECK(saveManifest(t.path, m));
		put(t.path + "/apps/wii64-extra/a", "x");
		put(t.path + "/apps/Wii64/boot.dol", "x");
		ScanResult r = scanDevice(t.path, "sd");
		CHECK(r.apps.size() == 1 && r.apps[0].dir == "Wii64" && r.apps[0].manifestSlug == "wii64" && r.apps[0].version == "x");
	}
	{ // a hostile meta.xml (huge, binary) does not break the scan: too large = a folder without name or version
		RecTemp t;
		put(t.path + "/apps/big/meta.xml", std::string(kMaxMetaXmlBytes + 10, 'a'));
		put(t.path + "/apps/bin/meta.xml", std::string("\x00\x01\xff<name>x</name>", 17));
		ScanResult r = scanDevice(t.path, "sd");
		CHECK(r.apps.size() == 2 && scanFind(r, "big") && !scanFind(r, "big")->hasMeta);
	}
}

static CatalogRefs refsOf(std::initializer_list<std::pair<const char*, const char*>> apps) {
	CatalogRefs r;
	for (const auto& a : apps) r[foldKey(a.first)] = {a.first, a.second};
	return r;
}

static ScanApp sa(const std::string& dir, const std::string& version, const std::string& manifestSlug = {}) {
	ScanApp a;
	a.dir = dir;
	a.version = version;
	a.manifestSlug = manifestSlug;
	a.hasMeta = manifestSlug.empty();
	return a;
}

// ---- REPLACE (Increment 19): journal ops, who owns a folder, the dialog and result texts, the index after a replace ------------------------------
static Journal replaceJournal() {
	Journal j;
	j.phase = JournalPhase::Commit;
	j.jobId = 7;
	j.kind = JournalKind::Update;
	j.slug = "wiimcss";
	j.device = "sd";
	j.stagingDir = stagingRelPath(7);
	const std::string S = j.stagingDir;
	j.ops = {
	    {OpType::ParkOldDir, "apps/WiiMC2", S + "/old/apps/WiiMC2", false, false},
	    {OpType::ParkFile, "config/wiimc/w.ini", S + "/old/config/wiimc/w.ini", false, false},
	    {OpType::ParkRecord, "apps/OpenShop/installed/wiimc.json", S + "/old/apps/OpenShop/installed/wiimc.json", false, false},
	    {OpType::ParkDir, "apps/WiiMC", S + "/old/apps/WiiMC", false, false},
	    {OpType::RenameDir, "apps/WiiMC", S + "/root/apps/WiiMC", false, false},
	    {OpType::WriteManifest, "apps/OpenShop/installed/wiimcss.json", S + "/manifest.json", false, false},
	};
	return j;
}

static void testReplaceJournal() {
	const Journal good = replaceJournal();
	CHECK(validateJournal(good).empty() && journalSaveProblem(good).empty());
	const JournalParse back = parseJournal(journalToJson(good));
	CHECK(back.ok && back.journal.ops.size() == 6 && back.journal.ops[0].type == OpType::ParkOldDir && back.journal.ops[2].type == OpType::ParkRecord);
	CHECK(std::string(opName(OpType::ParkOldDir)) == "parkOldDir" && std::string(opName(OpType::ParkRecord)) == "parkRecord");
	Journal j = good;
	j.kind = JournalKind::Install; // an install journal has neither op
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.erase(j.ops.begin() + 2); // parkOldDir with no parkRecord: the old app's record would still claim a folder that is gone
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops.insert(j.ops.begin() + 3, j.ops[2]); // two moves of one record
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops[2].path = "apps/OpenShop/installed/wiimcss.json"; // the job's own record
	j.ops[2].other = stagedOldPath(j.stagingDir, j.ops[2].path);
	CHECK(!validateJournal(j).empty());
	for (const char* bad : {"apps/OpenShop/installed/.journal", "apps/OpenShop/installed/a/b.json", "apps/OpenShop/installed/.json", "apps/OpenShop/installed/Bad Slug.json",
	                        "apps/OpenShop/installed/wiimc.json.bak", "apps/OpenShop/staging/7/x.json", "apps/wiimc.json", "apps/OpenShop/installed/../x.json"}) {
		j = good;
		j.ops[2].path = bad;
		j.ops[2].other = stagedOldPath(j.stagingDir, bad);
		CHECK(!validateJournal(j).empty());
	}
	j = good;
	j.ops[2].other = stagedOldPath(j.stagingDir, "apps/OpenShop/installed/other.json"); // not bound to its path
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops[0].path = "apps/OpenShop"; // never OpenShop's own folder
	j.ops[0].other = stagedOldPath(j.stagingDir, "apps/OpenShop");
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops[0].path = "apps/WiiMC/sub"; // an app folder, not something in it
	j.ops[0].other = stagedOldPath(j.stagingDir, "apps/WiiMC/sub");
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops[0].path = "apps/WiiMC"; // a folder that a renameDir also fills is a parkDir
	j.ops[0].other = stagedOldPath(j.stagingDir, "apps/WiiMC");
	CHECK(!validateJournal(j).empty());
	j = good;
	j.ops[0].other = ""; // 'other' is required and exact
	CHECK(!validateJournal(j).empty());
}

static void testReplaceOwners() {
	// the folders the shop's hint names: "/apps/<dir>" entries (any slash, any case, a deeper path counts as its folder), plus the app's own name
	CHECK(replaceWantedDirs({"/apps/wiimc", "/config", "/apps/WiiMC/sub", "/apps/OpenShop", "/apps/", "\\Apps\\Other", "/apps/__MACOSX"}, "wiimc-ss") ==
	      (std::vector<std::string>{"wiimc", "Other", "wiimc-ss"}));
	CHECK(replaceWantedDirs({}, "foo") == std::vector<std::string>{"foo"});
	CHECK(replaceWantedDirs({"/apps/FOO"}, "foo") == std::vector<std::string>{"FOO"}); // one name once, whatever the case
	CHECK(replaceWantedDirs({"/x"}, "").empty());

	const CatalogRefs refs = refsOf({{"wiimc", "1.0"}, {"wii64", "1.0"}, {"wiimc-ss", "1.0"}});
	InstalledIndex ix;
	const auto nameOf = [](const InstalledApp& a) { return a.slug == "wiimc" ? std::string("WiiMC") : a.slug == "wii64" ? std::string("Wii64") : a.name; };
	CHECK(replaceOwnersOf(ix, "wiimc-ss", {"wiimc"}, nameOf).empty()); // Idle: nothing known
	ix.beginScan(1);
	ScanResult r;
	r.epoch = 1;
	r.device = "sd";
	r.listed = true;
	ScanApp mc = sa("WiiMC", "1.0", "wiimc");
	mc.facts.known = true;
	mc.facts.dirs = {"WiiMC", "WiiMC-data"};
	ScanApp w64 = sa("Wii64", "1.0", "wii64");
	w64.facts.known = true;
	w64.facts.dirs = {"Wii64", "wii64-extra", "wii64-more", "wii64-plugins"};
	ScanApp hand = sa("wiimc2", "1.0"); // a hand install has no record: the job-time question (existing folder) handles it
	ScanApp blind = sa("Blind", "1.0", "blind"); // a record the scan did not describe (unknown ownership)
	blind.facts.dirs = {"wiimc"};
	r.apps = {w64, mc, hand, blind};
	CHECK(ix.applyScan(std::move(r), 1, refs));
	{
		const std::vector<ReplaceOwner> o = replaceOwnersOf(ix, "wiimc-ss", replaceWantedDirs({"/apps/wiimc"}, "wiimc-ss"), nameOf);
		CHECK(o.size() == 1 && o[0].slug == "wiimc" && o[0].name == "WiiMC" && o[0].shared == std::vector<std::string>{"WiiMC"} && o[0].others == std::vector<std::string>{"WiiMC-data"});
	}
	{ // two owners at once, sorted by name; wii64 ships four folders and the new app needs two of them
		const std::vector<ReplaceOwner> o = replaceOwnersOf(ix, "other", {"wiimc", "WII64", "wii64-extra"}, nameOf);
		CHECK(o.size() == 2 && o[0].name == "Wii64" && o[1].name == "WiiMC");
		CHECK(o[0].shared == (std::vector<std::string>{"Wii64", "wii64-extra"}) && o[0].others == (std::vector<std::string>{"wii64-more", "wii64-plugins"}));
	}
	CHECK(replaceOwnersOf(ix, "wiimc", {"wiimc"}, nameOf).empty());      // an app is never its own owner
	CHECK(replaceOwnersOf(ix, "WIIMC", {"wiimc"}, nameOf).empty());
	CHECK(replaceOwnersOf(ix, "x", {"nothing"}, nameOf).empty() && replaceOwnersOf(ix, "x", {}, nameOf).empty());
	CHECK(replaceOwnersOf(ix, "x", {"Blind"}, nameOf).empty());          // not described: the job decides
	CHECK(replaceOwnersOf(ix, "x", {"wiimc2"}, nameOf).empty());          // hand install
	CHECK(replaceOwnersOf(ix, "wiimc-ss", {"wiimc"}).front().name == "WiiMC"); // no nameOf: the scan's own name or folder
	// After a replace the index shows the old app gone and the new one installed (the history -> index step)
	{
		JobSnapshot snap;
		JobView done = jv(5, "wiimc-ss", JobState::Done);
		done.device = "sd";
		done.dir = "WiiMC";
		done.version = "2.0";
		done.replaced = {{"wiimc", "WiiMC"}};
		snap.history = {done};
		int applied = 0;
		CHECK(ix.find("wiimc") != nullptr);
		CHECK(applyFinishedJobs(ix, snap, 0, "sd", refs, &applied) == 5 && applied == 2); // the delete and the install
		CHECK(ix.find("wiimc") == nullptr);
		const InstalledApp* n = ix.find("wiimc-ss");
		CHECK(n && n->hasManifest() && n->manifestSlug == "wiimc-ss" && n->dir == "WiiMC" && n->version == "2.0");
		CHECK(ix.findByDir("WiiMC") == n);
		CHECK(ix.find("wii64") != nullptr); // another app is not touched
	}
}

// After a replace (user requirement 2026-12-18): WiiMC is NOT installed, anywhere, after a full re-scan either; only WiiMC-SS is, and only WiiMC-SS can show an update.
// The folder apps/wiimc is now WiiMC-SS's by its record; it must never be matched to the catalog app "wiimc" by its name.
static void testAfterReplaceIndex() {
	const CatalogRefs refs = refsOf({{"wiimc", "1.0"}, {"WiiMC-SS", "3.0"}, {"other", "1.0"}});
	for (int layout = 0; layout < 3; layout++) {
		RecTemp t;
		// the record of the replacing app: it lists apps/wiimc and (layout 0 and 2) apps/WiiMC-SS; installed version 2.0, the catalog has 3.0
		Manifest m = sampleManifest("WiiMC-SS");
		m.version = "2.0";
		m.dirs.clear();
		m.files.clear();
		m.createdDirs.clear();
		m.dirs.push_back({"apps/wiimc", true, false, {{"apps/wiimc/onlinemedia.xml"}}, {}, true});
		if (layout != 1) m.dirs.push_back({"apps/WiiMC-SS", true, false, {{"apps/WiiMC-SS/boot.dol"}}, {}, true});
		validateManifest(m);
		CHECK(saveManifest(t.path, m));
		put(t.path + "/apps/wiimc/onlinemedia.xml", "x");
		put(t.path + "/apps/wiimc/boot.dol", "this is what a hand install of WiiMC would look like");
		put(t.path + "/apps/wiimc/meta.xml", metaXml("WiiMC", "0.5")); // an old WiiMC meta.xml left in the shared folder
		if (layout != 1) put(t.path + "/apps/WiiMC-SS/boot.dol", "ss");
		if (layout == 2) putManifest(t.path, "other", "1.0", "Other"), put(t.path + "/apps/Other/boot.dol", "o");
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r = scanDevice(t.path, "sd");
		r.epoch = 1;
		CHECK(ix.applyScan(std::move(r), 1, refs));
		CHECK(ix.find("wiimc") == nullptr);                                  // WiiMC is not installed: no badge, not in My apps
		const InstalledApp* ss = ix.find("WiiMC-SS");
		CHECK(ss && ss->hasManifest() && ss->manifestSlug == "WiiMC-SS" && ss->version == "2.0");
		CHECK(ss && ss->status == AppStatus::UpdateAvailable && ss->updatable);  // the update shows for WiiMC-SS only
		CHECK(ix.updateCount() == 1);                                        // Update all and My apps count WiiMC-SS alone
		size_t wiimcEntries = 0;
		for (const InstalledApp& a : ix.apps()) wiimcEntries += a.slug == "wiimc";
		CHECK(wiimcEntries == 0);
		// a catalog that has WiiMC only: the folder is the replacing app's, not a hand install of WiiMC
		InstalledIndex ix2;
		ix2.beginScan(2);
		ScanResult r2 = scanDevice(t.path, "sd");
		r2.epoch = 2;
		CHECK(ix2.applyScan(std::move(r2), 2, refsOf({{"wiimc", "1.0"}})));
		CHECK(ix2.find("wiimc") == nullptr && ix2.updateCount() == 0);
	}
	// Adam's edge case (pinning today's behaviour): after a replace, restart with WiiMC-SS's record UNREADABLE. Nothing covers apps/wiimc any more, so WiiMC may show as
	// installed (a hand install), but it gets no "Update available" (ownership of the folders is unknown) and Update all does not count it.
	{
		RecTemp t;
		put(t.path + "/apps/OpenShop/installed/WiiMC-SS.json", "{ nope");
		put(t.path + "/apps/wiimc/onlinemedia.xml", "x");
		InstalledIndex ix; // (what the replace leaves in the shared folder is only what WiiMC-SS ships there: no boot.dol, no meta.xml)
		ix.beginScan(1);
		ScanResult r = scanDevice(t.path, "sd");
		r.epoch = 1;
		CHECK(ix.applyScan(std::move(r), 1, refs));
		CHECK(!ix.recordsReadable() && !ix.unreadableRecords().empty());
		const InstalledApp* mc = ix.find("wiimc");
		CHECK(mc == nullptr || (!mc->updatable && !mc->hasManifest())); // may show as installed; never offered an update
		CHECK(ix.updateCount() == 0);
	}
	// the hand install is still found when NO record lists the folder (the unchanged rule)
	{
		RecTemp t;
		put(t.path + "/apps/wiimc/meta.xml", metaXml("WiiMC", "0.5"));
		put(t.path + "/apps/wiimc/boot.dol", "x");
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r = scanDevice(t.path, "sd");
		r.epoch = 1;
		CHECK(ix.applyScan(std::move(r), 1, refs));
		CHECK(ix.find("wiimc") != nullptr && !ix.find("wiimc")->hasManifest() && ix.find("wiimc")->updatable);
	}
	// right after the job (no re-scan yet): the old app is gone, the new one is the only one with an update
	{
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.device = "sd";
		r.listed = true;
		ScanApp old = sa("wiimc", "0.5", "wiimc");
		old.facts.known = true;
		r.apps = {old};
		CHECK(ix.applyScan(std::move(r), 1, refs));
		CHECK(ix.find("wiimc") && ix.updateCount() == 1);
		JobSnapshot snap;
		JobView done = jv(9, "WiiMC-SS", JobState::Done);
		done.device = "sd";
		done.dir = "wiimc"; // the folder is named like the OLD app: it must not bring it back
		done.version = "2.0";
		done.replaced = {{"wiimc", "WiiMC"}};
		snap.history = {done};
		CHECK(applyFinishedJobs(ix, snap, 0, "sd", refs) == 9);
		CHECK(ix.find("wiimc") == nullptr && ix.find("WiiMC-SS") && ix.find("WiiMC-SS")->manifestSlug == "WiiMC-SS" && ix.updateCount() == 1);
		CHECK(ix.apps().size() == 1);
	}
}

// The Replace question never covers an app that only keeps a file in the folder (queue time): it is refused, named with the folder.
static void testReplaceFileOnlyIndex() {
	const CatalogRefs refs = refsOf({{"wiimc", "1.0"}, {"keeper", "1.0"}, {"alias", "1.0"}});
	InstalledIndex ix;
	ix.beginScan(1);
	ScanResult r;
	r.epoch = 1;
	r.device = "sd";
	r.listed = true;
	ScanApp k = sa("Keeper", "1.0", "keeper");
	k.facts.known = true;
	k.facts.dirs = {"Keeper"};
	k.facts.claimedFolders = {"WiiMC"}; // lists a file inside apps/WiiMC, not the folder
	ScanApp al = sa("Alias", "1.0", "alias");
	al.facts.known = true;
	al.facts.dirs = {"WIIMC~1"}; // names the folder by its short alias
	ScanApp mc = sa("WiiMC", "1.0", "wiimc");
	mc.facts.known = true;
	mc.facts.dirs = {"WiiMC"};
	r.apps = {k, al, mc};
	CHECK(ix.applyScan(std::move(r), 1, refs));
	const std::vector<ReplaceOwner> fo = replaceFileOnlyOf(ix, "wiimc-ss", {"wiimc"});
	CHECK(fo.size() == 2 && fo[0].slug == "alias" && fo[1].slug == "keeper" && fo[1].shared == std::vector<std::string>{"wiimc"});
	const std::vector<ReplaceOwner> ow = replaceOwnersOf(ix, "wiimc-ss", {"wiimc"});
	CHECK(ow.size() == 1 && ow[0].slug == "wiimc"); // the real owner is still the only one that can be replaced
	CHECK(replaceFileOnlyOf(ix, "keeper", {"wiimc"}).size() == 1);   // (the app itself is not its own claimant)
	CHECK(replaceFileOnlyOf(ix, "wiimc-ss", {"nothing"}).empty());
	// the scan fills claimedFolders from a record's files inside folders it does not list
	RecTemp t;
	Manifest m = sampleManifest("keeper");
	m.dirs.clear();
	m.dirs.push_back({"apps/Keeper", true, false, {{"apps/Keeper/boot.dol"}, {"apps/WiiMC/plugin.dol"}, {"apps/wiimc/x"}}, {}, true});
	m.files = {{"apps/Plug/p.dol", false}, {"config/k.ini", false}};
	m.createdDirs.clear();
	validateManifest(m);
	CHECK(saveManifest(t.path, m));
	put(t.path + "/apps/Keeper/boot.dol", "k");
	const ScanResult sr = scanDevice(t.path, "sd");
	const ScanApp* ka = scanFind(sr, "Keeper");
	CHECK(ka && ka->facts.known && ka->facts.dirs == std::vector<std::string>{"Keeper"});
	CHECK(ka && ka->facts.claimedFolders.size() == 2 && ka->facts.claimedFolders[0] == "WiiMC" && ka->facts.claimedFolders[1] == "Plug");
}

static void testReplaceTexts() {
	// the dialog of the user's example
	ReplaceOwner mc;
	mc.slug = "wiimc";
	mc.name = "WiiMC";
	mc.shared = {"wiimc"};
	ConfirmText t = replaceConfirmText("WiiMC-SS", mc, Device::Sd, "sd");
	CHECK(t.title == "Replace WiiMC?" && t.confirmLabel == "Replace" && t.footnote == "Installs to: SD card" && t.warning.empty());
	CHECK(t.message == "WiiMC-SS uses the same folder as WiiMC (sd:/apps/wiimc).\n\nAfter WiiMC-SS has been downloaded and checked, WiiMC will be removed completely, "
	                   "including any saves or settings in its folders, and WiiMC-SS will be installed. If the download fails, nothing is removed.");
	t = replaceConfirmText("WiiMC-SS", mc, Device::Usb, "usb");
	CHECK(t.message.find("(usb:/apps/wiimc)") != std::string::npos && t.footnote == "Installs to: USB drive");
	// the job's own variant (already downloaded)
	t = replaceConfirmText("WiiMC-SS", mc, Device::Sd, "sd", true);
	CHECK(t.message == "WiiMC-SS uses the same folder as WiiMC (sd:/apps/wiimc).\n\nWiiMC-SS has been downloaded and checked. If you replace WiiMC, it will be removed completely, "
	                   "including any saves or settings in its folders, and WiiMC-SS will be installed. If you cancel, nothing is removed.");
	// SHARED folders only (user decision 2026-12-18): the other folders of the old app are removed too, but never listed
	ReplaceOwner w;
	w.slug = "wii64";
	w.name = "Wii64";
	w.shared = {"Wii64", "wii64-extra"};
	w.others = {"wii64-a", "wii64-b", "wii64-c", "wii64-d", "wii64-e"};
	t = replaceConfirmText("Other", w, Device::Sd, "sd");
	CHECK(t.title == "Replace Wii64?" && t.message.find("the same folders as Wii64 (sd:/apps/Wii64, sd:/apps/wii64-extra).") != std::string::npos);
	CHECK(t.message.find("wii64-a") == std::string::npos && t.message.find("also has") == std::string::npos && t.message.find("and also") == std::string::npos && t.message.find("more") == std::string::npos);
	CHECK(t.message.find("removed completely") != std::string::npos && t.message.find("including any saves or settings in its folders") != std::string::npos);
	// one question per app: the place is in the footnote, never in the title or the body
	t = replaceConfirmText("Combo", mc, Device::Sd, "sd", false, 0, 2);
	CHECK(t.title == "Replace WiiMC?" && t.footnote == "Installs to: SD card (1 of 2)" && t.message.find("1 of 2") == std::string::npos);
	t = replaceConfirmText("Combo", w, Device::Usb, "usb", true, 2, 3);
	CHECK(t.title == "Replace Wii64?" && t.footnote == "Installs to: USB drive (3 of 3)" && t.message.find("Wii64") != std::string::npos);
	CHECK(replaceConfirmText("Combo", w, Device::Sd, "sd", false, 0, 1).footnote == "Installs to: SD card");
	std::vector<ReplaceOwner> many(6, mc);
	// every promise the user asked for is in every variant, and the words the integrity rules forbid are in none
	for (const ReplaceOwner& o : {mc, w})
		for (bool dl : {false, true}) {
			const ConfirmText c = replaceConfirmText("New app", o, Device::Sd, "sd", dl, 1, 2);
			CHECK(cleanWording(c.title + " " + c.message + " " + c.footnote + " " + c.confirmLabel));
			CHECK(c.message.find("removed completely") != std::string::npos && c.message.find("saves or settings") != std::string::npos);
			CHECK(c.message.find("downloaded and checked") != std::string::npos && c.message.find("nothing is removed") != std::string::npos);
			CHECK(c.message.find("sd:/apps/") != std::string::npos && utf8Valid(c.message) && c.message.find("...") == std::string::npos && replaceTextFits(c));
		}
	// the title may cut an app name (one line); the body names both apps in FULL, however long (control characters still made safe)
	ReplaceOwner odd = mc;
	odd.name = std::string("A\nB\x01") + std::string(80, 'x');
	t = replaceConfirmText(std::string(100, 'n'), odd, Device::Sd, "sd");
	CHECK(t.title.size() <= 40 && t.title.find('\n') == std::string::npos && t.title.find('\x01') == std::string::npos);
	CHECK(t.message.find('\x01') == std::string::npos && t.message.find(std::string(100, 'n')) != std::string::npos && t.message.find("A?B?" + std::string(80, 'x')) != std::string::npos);
	CHECK(t.message.find("...") == std::string::npos);
	{ // two apps whose first 24 bytes are the same: the titles look alike, the bodies tell them apart
		ReplaceOwner a1 = mc, a2 = mc;
		a1.name = "A very long app name number one";
		a2.name = "A very long app name number two";
		const ConfirmText c1 = replaceConfirmText("N", a1, Device::Sd, "sd"), c2 = replaceConfirmText("N", a2, Device::Sd, "sd");
		CHECK(c1.title == c2.title && c1.message.find("number one") != std::string::npos && c2.message.find("number two") != std::string::npos);
	}
	// a folder name is shown in full too (shown() would have cut it at 60 bytes)
	{
		ReplaceOwner f = mc;
		f.shared = {std::string(70, 'f')};
		t = replaceConfirmText("N", f, Device::Sd, "sd");
		CHECK(t.message.find("sd:/apps/" + std::string(70, 'f') + ")") != std::string::npos);
	}
	// NEVER trimmed: what fits is asked in full, what does not fit is not asked (the caller refuses)
	{
		CHECK(replaceTextFits(replaceConfirmText("WiiMC-SS", mc, Device::Sd, "sd")));
		ReplaceOwner longName = mc;
		longName.name = std::string(300, 'x');
		CHECK(!replaceTextFits(replaceConfirmText("WiiMC-SS", longName, Device::Sd, "sd")));
		ReplaceOwner manyDirs = mc;
		manyDirs.shared.clear();
		for (int i = 0; i < 40; i++) manyDirs.shared.push_back("shared-folder-" + std::to_string(i));
		CHECK(!replaceTextFits(replaceConfirmText("WiiMC-SS", manyDirs, Device::Sd, "sd")));
		CHECK(!replaceTextFits(replaceConfirmText(std::string(300, 'n'), mc, Device::Sd, "sd")));
		// the largest input that still fits: grow the name until it does not; the text before that point has no "..." and no cut
		size_t last = 0;
		for (size_t n = 1; n < 400; n++) {
			ReplaceOwner g = mc;
			g.name = std::string(n, 'x');
			const ConfirmText c = replaceConfirmText("WiiMC-SS", g, Device::Sd, "sd");
			if (!replaceTextFits(c)) break;
			last = n;
			CHECK(c.message.find(g.name) != std::string::npos && c.message.find("...") == std::string::npos);
		}
		CHECK(last > 60 && last < 400); // more than the old 60-byte cut, but not unbounded
		CHECK(installErrorText(InstallError::ReplaceTooLong) == replaceTooLongText() && cleanWording(replaceTooLongText()) && replaceTooLongText().find("Nothing was changed.") != std::string::npos);
		CHECK(installErrorSummary(InstallError::ReplaceTooLong) == "the replace question is too long to show");
	}
	// QUEUE time, the chain of questions (what App::queueInstallImpl does): one popup per old app, in order; Replace on each proceeds, Cancel on any stops
	{
		auto owner = [](const std::string& slug, const std::string& name, const std::string& dir) {
			ReplaceOwner o;
			o.slug = slug;
			o.name = name;
			o.shared = {dir};
			o.others = {std::string(dir) + "-other"};
			return o;
		};
		for (size_t n : {size_t(1), size_t(2), size_t(3)}) {
			const std::vector<ReplaceOwner> owners = {owner("a", "Alpha", "alpha"), owner("b", "Beta", "beta"), owner("c", "Gamma", "gamma")};
			const std::vector<ReplaceOwner> mine(owners.begin(), owners.begin() + (long)n);
			// Replace on every popup: exactly n questions, in order, then Proceed
			std::vector<std::string> yes;
			size_t asked = 0;
			for (;;) {
				const ReplaceStep st = nextReplaceStep("New", mine, yes, Device::Sd, "sd");
				if (st.action == ReplaceStep::Action::Proceed) break;
				CHECK(st.action == ReplaceStep::Action::Ask && st.next == asked && st.text.title == "Replace " + mine[asked].name + "?");
				CHECK(st.text.footnote == (n > 1 ? "Installs to: SD card (" + std::to_string(asked + 1) + " of " + std::to_string(n) + ")" : std::string("Installs to: SD card")));
				CHECK(st.text.message.find(mine[asked].shared[0]) != std::string::npos && st.text.message.find("-other") == std::string::npos);
				for (size_t k = 0; k < mine.size(); k++) // no other app is named
					if (k != asked) CHECK(st.text.message.find(mine[k].name) == std::string::npos && st.text.title.find(mine[k].name) == std::string::npos);
				CHECK(replaceTextFits(st.text) && !st.text.message.empty());
				yes.push_back(mine[st.next].slug);
				asked++;
				CHECK(asked <= n);
			}
			CHECK(asked == n && yes.size() == n);
			// Cancel on the 2nd: the 3rd is never asked, nothing proceeds
			if (n >= 2) {
				std::vector<std::string> one = {"a"};
				const ReplaceStep st2 = nextReplaceStep("New", mine, one, Device::Sd, "sd");
				CHECK(st2.action == ReplaceStep::Action::Ask && st2.next == 1); // the 2nd; the user cancels here: the caller stops asking, nothing is queued
			}
		}
		CHECK(nextReplaceStep("New", {}, {}, Device::Sd, "sd").action == ReplaceStep::Action::Proceed);
		// slugs are compared folded
		CHECK(nextReplaceStep("New", {owner("Wii", "W", "w")}, {"WII"}, Device::Sd, "sd").action == ReplaceStep::Action::Proceed);
		// a popup that cannot fit: nothing is asked (not even the ones before it that would fit)
		std::vector<ReplaceOwner> mixed = {owner("a", "Alpha", "alpha"), owner("b", std::string(400, 'B'), "beta")};
		CHECK(nextReplaceStep("New", mixed, {}, Device::Sd, "sd").action == ReplaceStep::Action::TooLong);
		CHECK(nextReplaceStep("New", mixed, {"a"}, Device::Sd, "sd").action == ReplaceStep::Action::TooLong);
		CHECK(nextReplaceStep("New", mixed, {"a", "b"}, Device::Sd, "sd").action == ReplaceStep::Action::Proceed); // all agreed already
		// a name that fits only the "not yet downloaded" wording is refused at queue time (the job would later show the longer one)
		{
			size_t found = 0;
			for (size_t len = 1; len < 400 && !found; len++) {
				const ReplaceOwner o = owner("a", std::string(len, 'B'), "alpha");
				if (replaceTextFits(replaceConfirmText("New", o, Device::Sd, "sd", false, 0, 1)) && !replaceTextFits(replaceConfirmText("New", o, Device::Sd, "sd", true, 0, 1))) found = len;
			}
			CHECK(found > 0);
			CHECK(nextReplaceStep("New", {owner("a", std::string(found, 'B'), "alpha")}, {}, Device::Sd, "sd").action == ReplaceStep::Action::TooLong);
		}
		// no text of any step ever carries a trim marker, even for long input that still fits
		ReplaceOwner big = owner("big", std::string(25, 'x'), std::string(20, 'd'));
		const ReplaceStep sb = nextReplaceStep(std::string(25, 'n'), {big}, {}, Device::Sd, "sd");
		CHECK(sb.action == ReplaceStep::Action::Ask && sb.text.message.find(" \xe2\x80\xa6") == std::string::npos && sb.text.message.find("...") == std::string::npos);
	}
	// the skip text of Update all, and the job-time failures
	CHECK(replaceSkipText({mc}) == "It would replace WiiMC. Open the app and press Update to be asked first.");
	CHECK(replaceSkipText({mc, w}).find("WiiMC, Wii64.") != std::string::npos && replaceSkipText(many).find("and 3 more") != std::string::npos);
	CHECK(cleanWording(replaceSkipText({mc, w})));
	CHECK(installErrorText(InstallError::ReplaceShared, Device::Sd, 0, 0, "WiiMC") ==
	      "WiiMC can't be removed completely, because another app you installed also uses a folder or file of it. Nothing was changed.");
	CHECK(installErrorText(InstallError::ReplaceBlocked, Device::Sd, 0, 0, "WiiMC").find("WiiMC can't be removed completely") == 0);
	CHECK(installErrorText(InstallError::ReplaceBlocked, Device::Sd, 0, 0, "WiiMC").find("a folder or file of it isn't one OpenShop created and may remove") != std::string::npos);
	{ // the app that only keeps a file in the folder: named with the folder, "delete it first"
		ReplaceOwner c = mc;
		c.name = "Hand";
		CHECK(replaceFileOnlyText({c}, "sd") == "Hand also keeps files in sd:/apps/wiimc. Delete Hand first, then try again. Nothing was changed.");
		ReplaceOwner c2 = w;
		c2.name = "Other";
		const std::string two = replaceFileOnlyText({c, c2}, "usb");
		CHECK(two == "Hand also keeps files in usb:/apps/wiimc. Other also keeps files in usb:/apps/Wii64, usb:/apps/wii64-extra. Delete them first, then try again. Nothing was changed.");
		CHECK(cleanWording(two) && utf8Valid(two));
		// full names, never cut at 60 bytes
		ReplaceOwner longc = mc;
		longc.name = std::string(30, 'L');
		CHECK(replaceFileOnlyText({longc}, "sd") == std::string(30, 'L') + " also keeps files in sd:/apps/wiimc. Delete " + std::string(30, 'L') + " first, then try again. Nothing was changed.");
		// too long for the notice: ONE message without the names
		ReplaceOwner huge = mc;
		huge.name = std::string(300, 'H');
		CHECK(replaceFileOnlyText({huge}, "sd") == "Another app also keeps files in a folder this app needs. Delete it first, then try again. Nothing was changed.");
		CHECK(replaceFileOnlyText({huge, huge, huge}, "sd") == "3 apps also keep files in folders this app needs. Delete them first, then try again. Nothing was changed.");
		CHECK(cleanWording(replaceFileOnlyText({huge, huge}, "sd")));
	}
	CHECK(installErrorText(InstallError::ReplaceBlocked).find("The app that uses this folder") == 0);
	CHECK(installErrorText(InstallError::FolderOwned) == "Another app you installed uses a folder this app needs, and that changed while OpenShop was checking. Nothing was changed. Press Download again to be asked.");
	CHECK(installErrorSummary(InstallError::ReplaceShared) == "old app is shared with another app" && installErrorSummary(InstallError::ReplaceBlocked) == "old app can't be removed completely");
	// the result line (toasts, Downloads)
	CHECK(replacedLine({}).empty() && replacedLine({{"wiimc", "WiiMC"}}) == "Replaced WiiMC" && replacedLine({{"wiimc", ""}}) == "Replaced wiimc");
	CHECK(replacedLine({{"a", "A"}, {"b", "B"}}) == "Replaced A and B" && replacedLine({{"a", "A"}, {"b", "B"}, {"c", "C"}}) == "Replaced 3 apps");
	CHECK(replacedLine({{"a", std::string(50, 'z')}}).size() <= 9 + 24 && replacedLine({{"a", "x\ny"}}) == "Replaced x?y");
	// Downloads' row names the replacement
	{
		JobSnapshot s;
		JobView done = jv(5, "wiimc-ss", JobState::Done);
		done.device = "sd";
		done.dir = "WiiMC";
		done.replaced = {{"wiimc", "WiiMC"}};
		JobView upd = jv(6, "wiimc-ss", JobState::Done, JobKind::Update);
		upd.version = "2.0";
		upd.replaced = {{"wiimc", "WiiMC"}};
		JobView plain = jv(7, "plain", JobState::Done);
		plain.device = "sd";
		plain.dir = "plain";
		s.history = {plain, upd, done};
		const std::vector<DlRow> rows = buildDownloadRows(s, DlContext{});
		CHECK(rows.size() == 3 && rows[0].tail == "sd:/apps/plain" && rows[1].status == "Updated" && rows[1].tail == "to v2.0, replaced WiiMC");
		CHECK(rows[2].status == "Installed" && rows[2].tail == "sd:/apps/WiiMC, replaced WiiMC");
	}
}

// Increment 12: per-app Delete facts from the scan, the quiet refresh scan, recordsReadable, the folder a Delete leaves behind.
static void testDeleteFactsAndRefresh() {
	{
		RecTemp t;
		const std::string& R = t.path;
		Manifest a = sampleManifest("alpha"), b = sampleManifest("beta");
		a.device = b.device = "sd";
		a.dirs = {ManifestDir{"apps/alpha", true, false, {{"apps/alpha/boot.dol"}}, {}, true}};
		b.dirs = {ManifestDir{"apps/beta", false, false, {{"apps/beta/boot.dol"}}, {}, true}};
		a.files = {{"config/alpha.ini", false}, {"config/shared.ini", false}, {"config/pre.ini", true}};
		b.files = {{"config/shared.ini", false}};
		a.createdDirs = {{"config"}};
		b.createdDirs.clear();
		validateManifest(a);
		validateManifest(b);
		CHECK(saveManifest(R, a) && saveManifest(R, b));
		put(R + "/apps/alpha/boot.dol", "x");
		put(R + "/apps/beta/boot.dol", "x");
		const ScanResult r = scanDevice(R, "sd");
		const ScanApp* fa = scanFind(r, "alpha");
		const ScanApp* fb = scanFind(r, "beta");
		CHECK(fa && fa->facts.known && fa->facts.dirs == std::vector<std::string>{"alpha"} && fa->facts.everythingDirs == std::vector<std::string>{"alpha"});
		CHECK(fa && fa->facts.outsideFiles == 1); // config/alpha.ini only: shared.ini is beta's too, pre.ini was there before
		CHECK(fb && fb->facts.known && fb->facts.dirs == std::vector<std::string>{"beta"} && fb->facts.everythingDirs.empty() && fb->facts.outsideFiles == 0);
		// A hand install has no facts (it has no record).
		put(R + "/apps/hand/boot.dol", "x");
		const ScanResult handScan = scanDevice(R, "sd");
		const ScanApp* fh = scanFind(handScan, "hand");
		CHECK(fh && !fh->facts.known && fh->manifestSlug.empty());
		// One unreadable record anywhere: ownership is unknown, so no app has facts, and the index says its records are not readable.
		put(R + "/apps/OpenShop/installed/junk.json", "{ nope");
		const ScanResult bad = scanDevice(R, "sd");
		CHECK(bad.corrupt == 1 && scanFind(bad, "alpha") && !scanFind(bad, "alpha")->facts.known && !scanFind(bad, "beta")->facts.known);
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult copy = bad;
		copy.epoch = 1;
		CHECK(ix.applyScan(std::move(copy), 1, refsOf({{"alpha", "1.0"}})) && !ix.recordsReadable() && ix.ownershipKnown()); // updates stay available
		ix.beginScan(2);
		CHECK(ix.recordsReadable()); // a new scan starts from "readable"
		ScanResult good = r;
		good.epoch = 2;
		CHECK(ix.applyScan(std::move(good), 2, refsOf({{"alpha", "1.0"}})) && ix.recordsReadable() && ix.find("alpha")->facts.known);
	}
	{ // the quiet refresh scan: only into a Ready index of the same epoch, no "Checking..."; a full scan is not disturbed
		const CatalogRefs refs = refsOf({{"wiimc", "1.0"}});
		InstalledIndex ix;
		ScanResult r;
		r.epoch = 4;
		r.device = "sd";
		r.listed = true;
		r.apps = {sa("WiiMC", "1.0", "wiimc")};
		r.refresh = true;
		CHECK(!ix.applyScan(ScanResult(r), 4, refs));                    // Idle: nothing to refresh
		ix.beginScan(4);
		CHECK(!ix.applyScan(ScanResult(r), 4, refs) && ix.state() == InstalledIndex::State::Scanning); // a full scan is out: it reads the card itself
		r.refresh = false;
		CHECK(ix.applyScan(ScanResult(r), 4, refs) && ix.ready());
		ScanResult f = r;
		f.refresh = true;
		f.apps = {sa("WiiMC", "1.0", "wiimc"), sa("New", "1.0")};
		CHECK(ix.applyScan(ScanResult(f), 4, refs) && ix.ready() && ix.size() == 2);          // replaced in place, still Ready
		f.epoch = 3;
		f.apps.clear();
		CHECK(!ix.applyScan(ScanResult(f), 4, refs) && ix.size() == 2);                       // another device epoch: dropped
		f.epoch = 4;
		f.cancelled = true;
		CHECK(!ix.applyScan(ScanResult(f), 4, refs) && ix.size() == 2);
	}
	{ // a Delete that left its folder behind (user files kept): the folder stays as a hand install; the count of applied jobs is reported
		const CatalogRefs refs = refsOf({{"wiimc", "1.0"}});
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.device = "sd";
		r.listed = true;
		r.apps = {sa("WiiMC", "1.0", "wiimc")};
		CHECK(ix.applyScan(std::move(r), 1, refs) && ix.find("wiimc"));
		JobSnapshot snap;
		JobView d = jv(5, "wiimc", JobState::Done, JobKind::Delete);
		d.device = "sd";
		d.dir = "WiiMC";
		snap.history = {d};
		int applied = 0;
		CHECK(applyFinishedJobs(ix, snap, 0, "sd", refs, &applied) == 5 && applied == 1);
		const InstalledApp* left = ix.find("wiimc");
		CHECK(left && !left->hasManifest() && left->dir == "WiiMC" && left->version.empty()); // a hand install now, version unknown
		CHECK(left && !left->facts.known);
		// The same Delete with nothing left behind: the entry is gone.
		ix.jobInstalled("wiimc", "WiiMC", "1.0", refs);
		d.dir.clear();
		d.id = 6;
		snap.history = {d};
		applied = 0;
		CHECK(applyFinishedJobs(ix, snap, 5, "sd", refs, &applied) == 6 && applied == 1 && ix.find("wiimc") == nullptr);
		// A Delete on the other device or a failed one changes nothing and is not counted.
		ix.jobInstalled("wiimc", "WiiMC", "1.0", refs);
		d.id = 7;
		d.device = "usb";
		JobView f = jv(8, "wiimc", JobState::Failed, JobKind::Delete);
		f.device = "sd";
		snap.history = {f, d};
		applied = 0;
		CHECK(applyFinishedJobs(ix, snap, 6, "sd", refs, &applied) == 8 && applied == 0 && ix.find("wiimc"));
		CHECK(ix.findByDir("wimc") == nullptr && ix.findByDir("wiimc") == ix.find("wiimc") && ix.findByDir("WIIMC") == ix.find("wiimc"));
	}
	{ // the dev options
		DevOptions o;
		DevOptions::parseFile("delete=wiimc:everything\ndeletestepms=1500\ndeleteabort=3\n", o);
		CHECK(o.deleteSlug == "wiimc:everything" && o.deleteStepMs == 1500 && o.deleteAbortAfter == 3);
		CHECK(o.active().find("delete=wiimc:everything") != std::string::npos && o.active().find("deletestepms=1500") != std::string::npos &&
		      o.active().find("deleteabort=3") != std::string::npos && o.describe().find("deleteabort=3") != std::string::npos);
		DevOptions p;
		DevOptions::parseFile("deletestepms=999999\ndeleteabort=-4\n", p);
		CHECK(p.deleteStepMs == 60000 && p.deleteAbortAfter == 0);
		CHECK(DevOptions().active().find("delete") == std::string::npos && DevOptions().describe().find("delete") == std::string::npos);
	}
}

// Increment 12, review of 2026-12-02: M2 (a Delete with no slug), D2 (leftovers), D1 (the unreadable records the index carries), M1 (the pure dialog rules).
static void testReview2() {
	const CatalogRefs refs = refsOf({{"wiimc", "2.0"}, {"tiny", "2.0"}});
	{ // M2 (the reviewer's ix.cpp): a finished no-record Delete (slug "") of one folder removes THAT folder's entry only
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.device = "sd";
		r.listed = true;
		for (const char* d : {"HandA", "HandB", "HandC"}) r.apps.push_back(sa(d, "1"));
		r.apps.push_back(sa("Gone", "1", "gone-from-catalog"));
		CHECK(ix.applyScan(std::move(r), 1, refs) && ix.size() == 4);
		ix.jobDeleted("", "", "", refs); // no slug and no folder: nothing is matched (it used to remove every entry without a slug)
		CHECK(ix.size() == 4);
		ix.jobDeleted("", "", "handa", refs); // the folder the job was asked about (any case)
		CHECK(ix.size() == 3 && ix.findByDir("HandA") == nullptr && ix.findByDir("HandB") && ix.findByDir("HandC") && ix.findByDir("Gone"));
		ix.jobDeleted("", "HandB", "HandB", refs); // it left its folder behind: that entry stays (as a hand install)
		CHECK(ix.size() == 3 && ix.findByDir("HandB"));
		ix.jobDeleted("", "", "Gone", refs); // an entry WITH a record is not a "no slug" entry: untouched
		CHECK(ix.size() == 3 && ix.findByDir("Gone"));
		// Through the history step: JobView::deleteDir carries the folder.
		JobSnapshot snap;
		JobView d = jv(9, "", JobState::Done, JobKind::Delete);
		d.device = "sd";
		d.deleteDir = "HandC";
		snap.history = {d};
		int applied = 0;
		CHECK(applyFinishedJobs(ix, snap, 0, "sd", refs, &applied) == 9 && applied == 1 && ix.size() == 2 && ix.findByDir("HandC") == nullptr && ix.findByDir("HandB"));
	}
	{ // D2: what the scan says about folders without a meta.xml (RecTemp; only those are listed)
		RecTemp t;
		const std::string& R = t.path;
		put(R + "/apps/wiimc/save.dat", "the user's");                 // no meta.xml, no boot: a leftover candidate
		put(R + "/apps/Tiny/boot.elf", "x");                          // no meta.xml but a boot file (any case): not a leftover
		put(R + "/apps/hasmeta/readme.txt", "x");                     // no boot, but it has a meta.xml: an app
		put(R + "/apps/hasmeta/meta.xml", metaXml("Has Meta", "1"));
		fs::create_directories(R + "/apps/emptydir");                 // an empty folder: a candidate too
		put(R + "/apps/BOOTCASE/BOOT.DOL", "x");
		const ScanResult sc = scanDevice(R, "sd");
		CHECK(scanFind(sc, "wiimc") && scanFind(sc, "wiimc")->leftoverCandidate && !scanFind(sc, "wiimc")->hasMeta);
		CHECK(scanFind(sc, "Tiny") && !scanFind(sc, "Tiny")->leftoverCandidate);
		CHECK(scanFind(sc, "hasmeta") && !scanFind(sc, "hasmeta")->leftoverCandidate && scanFind(sc, "hasmeta")->hasMeta);
		CHECK(scanFind(sc, "emptydir") && scanFind(sc, "emptydir")->leftoverCandidate);
		CHECK(scanFind(sc, "BOOTCASE") && !scanFind(sc, "BOOTCASE")->leftoverCandidate);
		CHECK(sc.folderListings == 4); // one listing for each folder without a meta.xml, none for the one with
		// A listing that fails is "unknown", never "leftover".
		ScanOptions o;
		o.ops.list = [](const std::string& dir, std::vector<std::string>& names) {
			if (dir.find("/apps/wiimc") != std::string::npos) return false;
			std::error_code ec;
			names.clear();
			for (const auto& e : fs::directory_iterator(dir, ec)) names.push_back(e.path().filename().string());
			return !ec;
		};
		const ScanResult bad = scanDevice(R, "sd", o);
		CHECK(scanFind(bad, "wiimc") && !scanFind(bad, "wiimc")->leftoverCandidate);
		// The index: matched by name, a leftover is not an update, not counted, not "Installed"-looking for the list chip (leftover flag), and Detail's input says Leftover.
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult copy = sc;
		copy.epoch = 1;
		CHECK(ix.applyScan(std::move(copy), 1, refs));
		const InstalledApp* lw = ix.find("wiimc");
		CHECK(lw && lw->leftover && lw->status == AppStatus::Installed && !lw->updatable && ix.updateCount() == 1);
		const InstalledApp* tn = ix.find("tiny");
		CHECK(tn && !tn->leftover && tn->status == AppStatus::UpdateAvailable && tn->updatable && ix.updateCount() == 1); // a real hand install still offers its update
		ix.rematch(refs);
		CHECK(ix.find("wiimc")->leftover && ix.updateCount() == 1);
		// An Install over it makes it a real app again.
		ix.jobInstalled("wiimc", "wiimc", "2.0", refs);
		CHECK(ix.find("wiimc") && !ix.find("wiimc")->leftover && ix.find("wiimc")->hasManifest() && ix.find("wiimc")->status == AppStatus::Installed);
		// A leftover that is not in the catalog is just a folder.
		InstalledIndex nx;
		nx.beginScan(1);
		ScanResult c2 = sc;
		c2.epoch = 1;
		CHECK(nx.applyScan(std::move(c2), 1, refsOf({{"other", "1"}})) && nx.findByDir("wiimc") && !nx.findByDir("wiimc")->leftover);
	}
	{ // D2 (round 2, L4): a partial Delete (user files kept) is NOT a leftover before the quiet re-scan has looked: it may hold a boot.dol of the user's own
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.device = "sd";
		r.listed = true;
		r.apps = {sa("WiiMC", "1.0", "wiimc")};
		CHECK(ix.applyScan(std::move(r), 1, refs) && ix.updateCount() == 1);
		ix.jobDeleted("wiimc", "WiiMC", "WiiMC", refs);
		CHECK(ix.find("wiimc") && !ix.find("wiimc")->leftover && ix.find("wiimc")->status == AppStatus::Installed && !ix.find("wiimc")->updatable && ix.updateCount() == 0 && !ix.find("wiimc")->hasManifest());
	}
	{ // round 2, L4: the leftover look is bounded: it stops at a boot file, and a folder with 256 or more entries is "unknown", never a leftover
		RecTemp t;
		const std::string& R = t.path;
		for (int i = 0; i < 255; i++) put(R + "/apps/few/f" + std::to_string(i), "x");
		for (int i = 0; i < 256; i++) put(R + "/apps/many/f" + std::to_string(i), "x");
		for (int i = 0; i < 300; i++) put(R + "/apps/huge/f" + std::to_string(i), "x");
		for (int i = 0; i < 300; i++) put(R + "/apps/bootlast/f" + std::to_string(i), "x");
		put(R + "/apps/bootlast/Boot.Dol", "x");
		const ScanResult sc = scanDevice(R, "sd");
		CHECK(scanFind(sc, "few") && scanFind(sc, "few")->leftoverCandidate);
		CHECK(scanFind(sc, "many") && !scanFind(sc, "many")->leftoverCandidate);
		CHECK(scanFind(sc, "huge") && !scanFind(sc, "huge")->leftoverCandidate);
		CHECK(scanFind(sc, "bootlast") && !scanFind(sc, "bootlast")->leftoverCandidate);
		// With an injected listing the visitor stops early too (the count of names it was handed is not bounded, the decision is the same).
		ScanOptions o;
		o.ops.list = [](const std::string& dir, std::vector<std::string>& names) {
			std::error_code ec;
			names.clear();
			for (const auto& e : fs::directory_iterator(dir, ec)) names.push_back(e.path().filename().string());
			return !ec;
		};
		const ScanResult sc2 = scanDevice(R, "sd", o);
		CHECK(scanFind(sc2, "few")->leftoverCandidate && !scanFind(sc2, "many")->leftoverCandidate && !scanFind(sc2, "bootlast")->leftoverCandidate);
	}
	{ // round 2: what the scan reports as damaged (Delete's whole-folder-only mode): an unreadable install journal, an installed/ folder that cannot be listed
		RecTemp t;
		const std::string& R = t.path;
		put(R + "/apps/foo/meta.xml", metaXml("Foo", "1"));
		const CatalogRefs refs = refsOf({{"foo", "1"}});
		auto apply = [&](ScanResult sc, InstalledIndex& ix) { ix.beginScan(1); sc.epoch = 1; return ix.applyScan(std::move(sc), 1, refs); };
		{
			InstalledIndex ix;
			const ScanResult sc = scanDevice(R, "sd");
			CHECK(!sc.journalUnreadable && !sc.recordsListFailed && apply(sc, ix) && ix.recordsReadable() && !ix.journalUnreadable() && !ix.recordsListFailed());
		}
		put(R + "/apps/OpenShop/installed/.journal", "{ not a journal");
		{
			InstalledIndex ix;
			const ScanResult sc = scanDevice(R, "sd");
			CHECK(sc.journalUnreadable && apply(sc, ix) && !ix.recordsReadable() && ix.journalUnreadable() && !ix.recordsListFailed() && ix.unreadableRecords().empty());
			ix.beginScan(2); // a new scan starts clean
			CHECK(ix.recordsReadable() && !ix.journalUnreadable());
		}
		fs::remove(R + "/apps/OpenShop/installed/.journal");
		put(R + "/apps/OpenShop/installed/.journal.bak", "only a damaged backup");
		CHECK(scanDevice(R, "sd").journalUnreadable);
		fs::remove(R + "/apps/OpenShop/installed/.journal.bak");
		CHECK(!scanDevice(R, "sd").journalUnreadable); // cleanly missing
		ScanOptions o;
		o.ops.list = [](const std::string& dir, std::vector<std::string>& names) {
			if (dir.size() >= 10 && dir.compare(dir.size() - 10, 10, "/installed") == 0) return false;
			std::error_code ec;
			names.clear();
			for (const auto& e : fs::directory_iterator(dir, ec)) names.push_back(e.path().filename().string());
			return !ec;
		};
		{
			InstalledIndex ix;
			const ScanResult sc = scanDevice(R, "sd", o);
			CHECK(sc.recordsListFailed && !sc.journalUnreadable && apply(sc, ix) && !ix.recordsReadable() && ix.recordsListFailed() && !ix.recordsTruncated());
		}
		fs::remove_all(R + "/apps/OpenShop");
		CHECK(!scanDevice(R, "sd", o).recordsListFailed); // no installed/ folder at all: nothing is recorded, nothing is damaged
	}
	{ // D2: Detail's wording
		PrimaryInput in;
		in.archiveSize = 11 * 1024 * 1024;
		in.uncompressedSize = 34 * 1024 * 1024;
		in.device = Device::Sd;
		in.index = PrimaryInput::Index::Leftover;
		in.leftoverPath = "sd:/apps/WiiMC";
		in.installedVersion = "";
		in.catalogVersion = "2.0";
		PrimaryView v = primaryView(in);
		CHECK(v.kind == PrimaryKind::Reinstall && v.label == "Reinstall" && v.enabled);
		CHECK(v.caption.size() == 1 && v.caption[0].text == "Your files are still in sd:/apps/WiiMC");
		in.refusal = InstallRefusal::NoArchiveUrl; // an app that cannot be installed today says so
		CHECK(primaryView(in).kind == PrimaryKind::CantInstall);
		in.refusal = InstallRefusal::None;
		in.last = PrimaryInput::Last::Failed;
		in.lastError = "boom";
		CHECK(primaryView(in).kind == PrimaryKind::Failed);
		in.last = PrimaryInput::Last::None;
		in.hasActive = true;
		in.active.state = JobState::Downloading;
		in.active.stage = Stage::Downloading;
		CHECK(primaryView(in).kind == PrimaryKind::Working);
		// The no-record warning for a leftover says so, and still warns about saves and settings.
		DeleteDialogInput di;
		di.appName = "WiiMC";
		di.dirs = {"WiiMC"};
		di.hasManifest = false;
		di.leftover = true;
		const DeleteConfirmText ct = deleteConfirmText(di);
		CHECK(ct.lead.find("isn't installed any more") != std::string::npos && ct.message.find("The whole sd:/apps/WiiMC folder will be deleted, including any saves or settings in it.") != std::string::npos);
	}
	{ // D1: the index carries the unreadable records' names (and whether the list was cut short)
		RecTemp t;
		const std::string& R = t.path;
		putManifest(R, "wiimc", "1.0", "wiimc");
		put(R + "/apps/wiimc/boot.dol", "x");
		put(R + "/apps/OpenShop/installed/zzz.json", "{ nope");
		const ScanResult sc = scanDevice(R, "sd");
		CHECK(sc.corrupt == 1 && sc.corruptRecords.size() == 1 && sc.corruptRecords[0] == "apps/OpenShop/installed/zzz.json");
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult c = sc;
		c.epoch = 1;
		CHECK(ix.applyScan(std::move(c), 1, refs) && !ix.recordsReadable() && !ix.recordsTruncated() && ix.unreadableRecords() == std::vector<std::string>{"apps/OpenShop/installed/zzz.json"});
		ix.beginScan(2);
		CHECK(ix.recordsReadable() && ix.unreadableRecords().empty());
		ScanResult cut;
		cut.epoch = 2;
		cut.manifestsTruncated = true;
		CHECK(ix.applyScan(std::move(cut), 2, refs) && ix.recordsTruncated() && !ix.recordsReadable());
		ix.beginScan(3);
		ix.scanFailed();
		CHECK(ix.recordsTruncated() && !ix.recordsReadable()); // nothing known: no delete at all
	}
	{ // M1: the pure rules behind the scope dialog
		CHECK(kScopeArmMs >= 800 && kScopeArmMs > 250);
		CHECK(!confirmArmed(1000 + kScopeArmMs - 1, 1000 + kScopeArmMs) && confirmArmed(1000 + kScopeArmMs, 1000 + kScopeArmMs));
		CHECK(!pointerMovedSince(true, 100, 100, true, 103, 102) && pointerMovedSince(true, 100, 100, true, 108, 100) && pointerMovedSince(true, 100, 100, true, 100, 90));
		CHECK(!pointerMovedSince(true, 100, 100, false, 500, 500));  // no pointer on screen: not a move
		CHECK(pointerMovedSince(false, 0, 0, true, 5, 5));           // it was not aimed at the screen and now is
		CHECK(!pointerMovedSince(false, 0, 0, false, 0, 0));
		// A pointer click before the pointer has moved is ignored; a D-pad / keyboard choice and a dialog that does not ask for it are not.
		CHECK(!pointerChoiceAllowed(true, false, true, true));
		CHECK(pointerChoiceAllowed(true, true, true, true));
		CHECK(pointerChoiceAllowed(true, false, false, true) && pointerChoiceAllowed(true, false, true, false));
		CHECK(pointerChoiceAllowed(false, false, true, true));
	}
}

static void testInstalledIndex() {
	// version status
	CHECK(statusFor("1.0", "1.0") == AppStatus::Installed && statusFor("v1.0", "1.0.0") == AppStatus::Installed);
	CHECK(statusFor("1.0", "1.1") == AppStatus::UpdateAvailable && statusFor("1.9", "1.10") == AppStatus::UpdateAvailable);
	CHECK(statusFor("2.0", "1.9") == AppStatus::Installed); // installed is newer than the catalog: nothing to offer
	CHECK(statusFor("4.0 r1283", "4.0 r1290") == AppStatus::UpdateAvailable);
	CHECK(statusFor("", "1.0") == AppStatus::UpdateAvailable && statusFor("", "") == AppStatus::Installed);

	const CatalogRefs refs = refsOf({{"wiimc", "1.3.0"}, {"TinyLoad", "0.2"}, {"Eject_DVD", "1.0"}, {"snes9xgx", "4.5"}});
	InstalledIndex ix;
	CHECK(ix.state() == InstalledIndex::State::Idle && !ix.ready() && ix.find("wiimc") == nullptr && ix.updateCount() == 0);

	ix.beginScan(7);
	CHECK(ix.state() == InstalledIndex::State::Scanning && !ix.ready());
	ScanResult r;
	r.epoch = 7;
	r.device = "sd";
	r.listed = true;
	r.apps = {sa("WiiMC", "1.2.3", "wiimc"),  // manifest, older than the catalog 1.3.0: Update
	          sa("tinyload", "0.2"),          // hand install, folder == slug case-insensitively, same version: Installed
	          sa("Eject_DVD", "0.5"),         // hand install, old: Update
	          sa("mystery", "3.0"),           // not in the catalog
	          sa("SNES9XGX", "4.5", "snes9xgx"), // manifest, current
	          sa("gone", "1", "retired")};    // manifest of an app no longer in the catalog
	CHECK(ix.applyScan(std::move(r), 7, refs));
	CHECK(ix.ready() && ix.size() == 6 && ix.matchedCount() == 4 && ix.updateCount() == 2 && ix.ownershipKnown());
	const InstalledApp* w = ix.find("wiimc");
	CHECK(w && w->dir == "WiiMC" && w->status == AppStatus::UpdateAvailable && w->version == "1.2.3" && w->catalogVersion == "1.3.0" && w->hasManifest());
	const InstalledApp* tl = ix.find("TinyLoad"); // found by the catalog's own spelling
	CHECK(tl && tl->dir == "tinyload" && tl->status == AppStatus::Installed && !tl->hasManifest());
	const InstalledApp* ej = ix.find("Eject_DVD");
	CHECK(ej && ej->status == AppStatus::UpdateAvailable);
	CHECK(ix.find("snes9xgx") && ix.find("snes9xgx")->status == AppStatus::Installed);
	CHECK(ix.find("retired") == nullptr && ix.find("mystery") == nullptr && ix.find("TINYLOAD") == nullptr);
	int notIn = 0;
	for (const InstalledApp& a : ix.apps()) notIn += a.slug.empty();
	CHECK(notIn == 2);

	// A manifest claims its slug before a folder named like it (two entries for one catalog app: the manifest wins).
	{
		InstalledIndex j;
		j.beginScan(1);
		ScanResult q;
		q.epoch = 1;
		q.apps = {sa("wiimc", "0.1"), sa("WiiMC-OS", "1.2.3", "wiimc")};
		CHECK(j.applyScan(std::move(q), 1, refs));
		CHECK(j.find("wiimc") && j.find("wiimc")->dir == "WiiMC-OS" && j.matchedCount() == 1);
	}

	// Re-match with a refreshed catalog (a Refresh bumped a version, dropped an app): no rescan, badges change.
	const CatalogRefs refs2 = refsOf({{"wiimc", "1.2.3"}, {"TinyLoad", "0.3"}, {"snes9xgx", "4.5"}});
	ix.rematch(refs2);
	CHECK(ix.find("wiimc")->status == AppStatus::Installed && ix.find("TinyLoad")->status == AppStatus::UpdateAvailable);
	CHECK(ix.find("Eject_DVD") == nullptr && ix.updateCount() == 1 && ix.matchedCount() == 3 && ix.size() == 6);
	ix.rematch(CatalogRefs{});
	CHECK(ix.matchedCount() == 0 && ix.updateCount() == 0 && ix.size() == 6);
	ix.rematch(refs);
	CHECK(ix.updateCount() == 2);

	// Finished jobs update the index directly: an update of an OpenShop install, and of a hand install (it gains a manifest).
	ix.jobInstalled("wiimc", "WiiMC", "1.3.0", refs);
	CHECK(ix.find("wiimc")->status == AppStatus::Installed && ix.find("wiimc")->version == "1.3.0" && ix.updateCount() == 1 && ix.size() == 6);
	ix.jobInstalled("Eject_DVD", "Eject_DVD", "1.0", refs);
	CHECK(ix.find("Eject_DVD")->status == AppStatus::Installed && ix.find("Eject_DVD")->hasManifest() && ix.updateCount() == 0 && ix.size() == 6);
	ix.jobInstalled("newapp", "newapp", "1", refsOf({{"newapp", "1"}})); // a first install adds an entry
	CHECK(ix.size() == 7 && ix.find("newapp") && ix.find("newapp")->status == AppStatus::Installed);
	ix.jobDeleted("newapp", "", "", refs);
	CHECK(ix.size() == 6 && ix.find("newapp") == nullptr);

	// A stale scan (the apps device changed meanwhile) or a cancelled one is dropped and changes nothing.
	{
		InstalledIndex j;
		j.beginScan(3);
		ScanResult q;
		q.epoch = 3;
		q.apps = {sa("wiimc", "1")};
		CHECK(!j.applyScan(std::move(q), 4, refs) && j.state() == InstalledIndex::State::Scanning && j.size() == 0); // the epoch moved on
		j.beginScan(4); // clear-and-rescan on a device switch
		ScanResult old;
		old.epoch = 3;
		old.apps = {sa("wiimc", "1")};
		CHECK(!j.applyScan(std::move(old), 4, refs) && j.size() == 0); // the old device's late result
		ScanResult cx;
		cx.epoch = 4;
		cx.cancelled = true;
		CHECK(!j.applyScan(std::move(cx), 4, refs) && !j.ready());
		ScanResult good;
		good.epoch = 4;
		good.apps = {sa("TinyLoad", "0.1")};
		CHECK(j.applyScan(std::move(good), 4, refs) && j.ready() && j.find("TinyLoad") && j.updateCount() == 1);
		// switching again clears what the other device showed
		j.beginScan(5);
		CHECK(!j.ready() && j.size() == 0 && j.find("TinyLoad") == nullptr && j.updateCount() == 0);
		// a result without a scan waiting for it (after clear) is dropped
		j.clear();
		ScanResult late;
		late.epoch = 5;
		CHECK(!j.applyScan(std::move(late), 5, refs) && j.state() == InstalledIndex::State::Idle);
		// a failed scan ends in Ready and empty, so the badge never sticks on "Checking..."
		j.beginScan(6);
		j.scanFailed();
		CHECK(j.ready() && j.size() == 0 && !j.ownershipKnown());
	}
	// Truncation is carried: ownership cannot be trusted.
	{
		InstalledIndex j;
		j.beginScan(1);
		ScanResult q;
		q.epoch = 1;
		q.manifestsTruncated = true;
		CHECK(j.applyScan(std::move(q), 1, refs) && !j.ownershipKnown());
		j.beginScan(2);
		CHECK(j.ownershipKnown()); // a new scan starts clean
	}
	// jobInstalled while Idle (no apps device) does nothing; while Scanning it is left to the scan that is out.
	{
		InstalledIndex j;
		j.jobInstalled("wiimc", "WiiMC", "1", refs);
		CHECK(j.size() == 0);
		j.beginScan(1);
		j.jobInstalled("wiimc", "WiiMC", "1", refs);
		CHECK(j.size() == 1 && j.find("wiimc") == nullptr); // recorded but not matched until the scan result re-matches
	}
}

static void testIndexPrimaryViews() {
	PrimaryInput in;
	in.archiveSize = 11 * 1024 * 1024;
	in.uncompressedSize = 34 * 1024 * 1024;
	in.device = Device::Sd;
	CHECK(versionLabel("1.2.3") == "v1.2.3" && versionLabel("v2.0") == "v2.0" && versionLabel("V2") == "V2" && versionLabel("r1283") == "r1283");
	CHECK(versionLabel("") == "" && versionLabel("  0.5 ") == "v0.5" && versionLabel("Beta 3") == "Beta 3");
	auto cap = [](const PrimaryView& v) { std::string s; for (auto& l : v.caption) s += (s.empty() ? "" : "|") + l.text; return s; };
	{ // update available
		PrimaryInput u = in;
		u.index = PrimaryInput::Index::UpdateAvailable;
		u.installedVersion = "0.2.0";
		u.catalogVersion = "0.3.0";
		PrimaryView v = primaryView(u);
		CHECK(v.kind == PrimaryKind::Update && v.enabled && v.label == "Update to v0.3.0");
		CHECK(cap(v) == "v0.2.0 installed · 11.0 MB download");
		u.catalogVersion = "v0.3.0"; // the prefix only when it is missing
		CHECK(primaryView(u).label == "Update to v0.3.0");
		u.catalogVersion = "";
		CHECK(primaryView(u).label == "Update");
		u.catalogVersion = "1.0";
		u.installedVersion = "";
		CHECK(cap(primaryView(u)) == "Installed version unknown · 11.0 MB download");
		u.refusal = InstallRefusal::NoArchiveUrl; // an update that cannot be installed today says so
		CHECK(primaryView(u).kind == PrimaryKind::CantInstall);
		u.refusal = InstallRefusal::None;
		u.last = PrimaryInput::Last::Failed; // a failed update offers Try again, not the update again
		u.lastError = "boom";
		CHECK(primaryView(u).kind == PrimaryKind::Failed);
		u.last = PrimaryInput::Last::None;
		u.hasActive = true; // a running update shows its progress
		u.active.state = JobState::Downloading;
		u.active.stage = Stage::Downloading;
		u.active.total = 100;
		CHECK(primaryView(u).kind == PrimaryKind::Working);
		u.active.state = JobState::Queued;
		CHECK(primaryView(u).kind == PrimaryKind::Queued);
	}
	{ // installed and current
		PrimaryInput c = in;
		c.index = PrimaryInput::Index::Current;
		c.installedVersion = "5.0.6";
		PrimaryView v = primaryView(c);
		CHECK(v.kind == PrimaryKind::Installed && !v.enabled && v.label == "Installed · v5.0.6" && cap(v) == "On your SD card");
		c.device = Device::Usb;
		CHECK(cap(primaryView(c)) == "On your USB drive");
		c.installedVersion = "";
		CHECK(primaryView(c).label == "Installed");
		c.refusal = InstallRefusal::NoArchiveUrl; // still Installed
		CHECK(primaryView(c).kind == PrimaryKind::Installed);
		c.hasActive = true;
		c.active.state = JobState::Queued;
		CHECK(primaryView(c).kind == PrimaryKind::Queued);
	}
	{ // this session's history says Done but the scan has not answered: the old plain Installed
		PrimaryInput d = in;
		d.last = PrimaryInput::Last::Done;
		CHECK(primaryView(d).kind == PrimaryKind::Installed && primaryView(d).label == "Installed");
		d.index = PrimaryInput::Index::UpdateAvailable; // the index wins over the history
		d.installedVersion = "1";
		d.catalogVersion = "2";
		CHECK(primaryView(d).kind == PrimaryKind::Update);
	}
	// wording: nothing here is a security claim
	for (PrimaryInput::Index ix : {PrimaryInput::Index::Current, PrimaryInput::Index::UpdateAvailable}) {
		PrimaryInput w = in;
		w.index = ix;
		w.installedVersion = "1";
		w.catalogVersion = "2";
		const PrimaryView v = primaryView(w);
		CHECK(cleanWording(v.label + " " + cap(v)));
	}
	// jobs: a Scan job is internal, never busy, and has its own stage
	JobQueue q;
	q.add(JobKind::Scan, JobSpec{});
	CHECK(!q.busy() && isInternal(JobKind::Scan) && q.userActiveCount() == 0);
	CHECK(std::string(stageLabel(Stage::Scanning)) == "Checking installed apps" && stateForStage(Stage::Scanning) == JobState::Installing);
	q.add(JobKind::Sleep, JobSpec{});
	CHECK(q.busy());
}

// ---- Increment 11 review fixes (2026-12-01) -------------------------------------------------------------------------------------
static ReadStatus ioErrOnBad(const char* p, std::string& out, size_t max) {
	if (std::strstr(p, "/bad/")) return ReadStatus::IoError;
	return readFileCapped(p, out, max);
}

static void testIndexReviewFixes() {
	// L5: a meta.xml that cannot be READ (I/O error, over the cap) leaves the folder matched and "Installed", never a false update.
	{
		RecTemp t;
		put(t.path + "/apps/bad/meta.xml", metaXml("Bad", "1"));
		put(t.path + "/apps/huge/meta.xml", std::string(kMaxMetaXmlBytes + 10, 'a'));
		put(t.path + "/apps/plain/meta.xml", metaXml("Plain", "1"));
		put(t.path + "/apps/nover/meta.xml", "<app><name>No version</name></app>");
		ScanOptions o;
		o.ops.read = ioErrOnBad;
		ScanResult r = scanDevice(t.path, "sd", o);
		CHECK(scanFind(r, "bad") && scanFind(r, "bad")->metaUnreadable && !scanFind(r, "bad")->hasMeta);
		CHECK(scanFind(r, "huge") && scanFind(r, "huge")->metaUnreadable);
		CHECK(scanFind(r, "plain") && !scanFind(r, "plain")->metaUnreadable && scanFind(r, "nover") && !scanFind(r, "nover")->metaUnreadable);
		InstalledIndex ix;
		ix.beginScan(1);
		r.epoch = 1;
		CHECK(ix.applyScan(std::move(r), 1, refsOf({{"bad", "9"}, {"huge", "9"}, {"plain", "9"}, {"nover", "9"}})));
		CHECK(ix.find("bad") && ix.find("bad")->status == AppStatus::Installed && !ix.find("bad")->updatable);
		CHECK(ix.find("huge") && ix.find("huge")->status == AppStatus::Installed);
		CHECK(ix.find("plain")->status == AppStatus::UpdateAvailable && ix.find("plain")->updatable);
		CHECK(ix.find("nover")->status == AppStatus::UpdateAvailable); // a folder with a readable meta.xml but no version still offers it
		CHECK(ix.updateCount() == 2);
	}
	// M3: an app that cannot be installed is never updatable (count, chip and "Update all" agree with Detail's "Can't be installed").
	{
		CatalogRefs refs = refsOf({{"wiimc", "2.0"}, {"tiny", "2.0"}});
		refs[foldKey("wiimc")].installable = false;
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.apps = {sa("WiiMC", "1.0", "wiimc"), sa("tiny", "1.0")};
		CHECK(ix.applyScan(std::move(r), 1, refs));
		const InstalledApp* w = ix.find("wiimc");
		CHECK(w && w->status == AppStatus::UpdateAvailable && !w->updatable); // the fact stays, the offer does not
		CHECK(ix.find("tiny")->updatable && ix.updateCount() == 1 && ix.matchedCount() == 2);
		refs[foldKey("wiimc")].installable = true; // the catalog fixes the entry: a re-match offers it
		ix.rematch(refs);
		CHECK(ix.find("wiimc")->updatable && ix.updateCount() == 2);
		refs[foldKey("tiny")].installable = false; // and the other way round
		ix.rematch(refs);
		CHECK(!ix.find("tiny")->updatable && ix.updateCount() == 1);
		// the updated version makes it current again whatever installable says
		ix.jobInstalled("wiimc", "WiiMC", "2.0", refs);
		CHECK(ix.find("wiimc")->status == AppStatus::Installed && !ix.find("wiimc")->updatable && ix.updateCount() == 0);
	}
	// M4: when ownership is unknown (a truncated listing, a failed scan) matched apps keep their status but nothing is offered.
	for (int how = 0; how < 3; how++) {
		const CatalogRefs refs = refsOf({{"wiimc", "2.0"}});
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.apps = {sa("WiiMC", "1.0", "wiimc")};
		r.foldersTruncated = how == 0;
		r.manifestsTruncated = how == 1;
		CHECK(ix.applyScan(std::move(r), 1, refs));
		if (how < 2) {
			CHECK(!ix.ownershipKnown() && ix.find("wiimc") && ix.find("wiimc")->status == AppStatus::UpdateAvailable);
			CHECK(!ix.find("wiimc")->updatable && ix.updateCount() == 0 && ix.matchedCount() == 1);
			ix.rematch(refs); // a re-match keeps the rule
			CHECK(ix.updateCount() == 0);
			ix.jobInstalled("wiimc", "WiiMC", "1.0", refs);
			CHECK(ix.updateCount() == 0 && !ix.find("wiimc")->updatable);
		} else {
			ix.beginScan(2);
			ix.scanFailed();
			CHECK(ix.ready() && !ix.ownershipKnown() && ix.updateCount() == 0 && ix.size() == 0);
		}
	}
	// L7: jobDeleted removes the entries of the slug, but a folder that is still on the device stays as a hand install (no manifest, version unknown).
	{
		const CatalogRefs refs = refsOf({{"wiimc", "2.0"}, {"tiny", "2.0"}});
		InstalledIndex ix;
		ix.jobDeleted("wiimc", "", "", refs); // Idle: nothing happens
		CHECK(ix.size() == 0 && ix.state() == InstalledIndex::State::Idle);
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.apps = {sa("WiiMC", "1.0", "wiimc"), sa("tiny", "1.0", "tiny"), sa("other", "1")};
		CHECK(ix.applyScan(std::move(r), 1, refs) && ix.size() == 3 && ix.updateCount() == 2);
		ix.jobDeleted("tiny", "", "", refs); // the folder is gone too
		CHECK(ix.size() == 2 && ix.find("tiny") == nullptr && ix.updateCount() == 1);
		ix.jobDeleted("wiimc", "wiimc", "", refs); // the folder stays (case-insensitive name)
		CHECK(ix.size() == 2 && ix.find("wiimc") && !ix.find("wiimc")->hasManifest() && ix.find("wiimc")->dir == "WiiMC" && ix.find("wiimc")->version.empty());
		// D2 + round 2 L4: the folder a partial Delete leaves is "unknown" until a rescan has looked (never a leftover without evidence): no "Update to...", not counted.
		CHECK(!ix.find("wiimc")->leftover && ix.find("wiimc")->status == AppStatus::Installed && !ix.find("wiimc")->updatable && ix.updateCount() == 0);
		ix.jobDeleted("nothing", "x", "", refs); // an unknown slug changes nothing
		CHECK(ix.size() == 2);
		ix.beginScan(2);
		ix.jobDeleted("wiimc", "", "", refs); // Scanning: the scan that is out sees the card as it is
		CHECK(ix.size() == 0 && ix.state() == InstalledIndex::State::Scanning);
	}
	// L8: the history -> index step, pure. Newest first in the snapshot, applied oldest first, each job once, only Done jobs of the apps device.
	{
		const CatalogRefs refs = refsOf({{"wiimc", "1.3.0"}, {"newapp", "1"}, {"gone", "1"}});
		InstalledIndex ix;
		ix.beginScan(1);
		ScanResult r;
		r.epoch = 1;
		r.apps = {sa("WiiMC", "1.0.0", "wiimc"), sa("gone", "1", "gone")};
		CHECK(ix.applyScan(std::move(r), 1, refs));
		auto done = [&](JobId id, const char* slug, JobKind k, const char* ver, const char* dir, const char* dev = "sd") {
			JobView v = jv(id, slug, JobState::Done, k);
			v.version = ver;
			v.dir = dir;
			v.device = dev;
			return v;
		};
		JobSnapshot snap;
		JobView failed = jv(9, "wiimc", JobState::Failed, JobKind::Update);
		failed.device = "sd";
		JobView internal = done(8, "wiimc", JobKind::Scan, "9", "x");
		internal.internal = true;
		snap.history = {failed,                                              // 9 failed: ignored, but seen
		                internal,                                            // 8 internal
		                done(7, "wiimc", JobKind::Update, "7.7", "WiiMC", "usb"), // 7 other device
		                done(6, "devjob1", JobKind::Install, "1", "x"),      // 6 dev job
		                done(5, "gone", JobKind::Delete, "", ""),            // 5 delete (nothing left behind): the entry goes
		                done(4, "newapp", JobKind::Install, "1", "newapp"),  // 4 a first install
		                done(3, "wiimc", JobKind::Update, "1.3.0", "WiiMC"), // 3 update (older than 4..: applied first)
		                done(2, "wiimc", JobKind::Install, "1.1.0", "WiiMC")}; // 2 applied before 3
		JobId seen = applyFinishedJobs(ix, snap, 0, "sd", refs);
		CHECK(seen == 9);
		CHECK(ix.find("wiimc") && ix.find("wiimc")->version == "1.3.0" && ix.find("wiimc")->status == AppStatus::Installed); // 2 then 3: the later wins
		CHECK(ix.find("newapp") && ix.find("newapp")->version == "1" && ix.find("gone") == nullptr && ix.find("devjob1") == nullptr);
		CHECK(ix.size() == 2 && ix.updateCount() == 0);
		// each job once: with lastSeen at 9 nothing is applied again; a manual edit survives a second call
		ix.jobInstalled("wiimc", "WiiMC", "0.5", refs);
		CHECK(applyFinishedJobs(ix, snap, seen, "sd", refs) == 9 && ix.find("wiimc")->version == "0.5");
		// a newer job is picked up on its own; the other device's jobs do not count
		snap.history.insert(snap.history.begin(), done(11, "wiimc", JobKind::Update, "1.3.0", "WiiMC"));
		snap.history.insert(snap.history.begin(), done(12, "newapp", JobKind::Update, "5", "newapp", "usb"));
		seen = applyFinishedJobs(ix, snap, seen, "sd", refs);
		CHECK(seen == 12 && ix.find("wiimc")->version == "1.3.0" && ix.find("newapp")->version == "1");
		// a job without a device (older entries) counts for the apps device
		snap.history.insert(snap.history.begin(), done(13, "newapp", JobKind::Update, "2", "newapp", ""));
		CHECK(applyFinishedJobs(ix, snap, seen, "sd", refs) == 13 && ix.find("newapp")->version == "2");
	}
	// L8: AppsDeviceSetting::set(..., persist=false): a session-only switch writes nothing, leaves saved() alone, bumps the epoch once.
	{
		using S = AppsDeviceSetting;
		const std::string dir = tmpDir(), ini = dir + "/settings.ini";
		S::Mounts both{true, true, "./sdcard", "./usbdrive"};
		S a;
		a.init(st(ini), both); // no file yet
		CHECK(a.resolved() == Device::Sd && a.saved() == Device::Sd);
		const unsigned e0 = a.epoch();
		std::string why;
		CHECK(a.set(Device::Usb, &why, false) == S::SetResult::Switched);
		CHECK(a.resolved() == Device::Usb && a.root() == "./usbdrive" && a.saved() == Device::Sd && a.epoch() == e0 + 1);
		CHECK(!fs::exists(ini)); // nothing was written
		CHECK(a.set(Device::Usb, &why, false) == S::SetResult::Switched && a.epoch() == e0 + 1 && !fs::exists(ini)); // the same device: no bump
		CHECK(a.set(Device::Sd, &why, false) == S::SetResult::Switched && a.resolved() == Device::Sd && a.epoch() == e0 + 2 && !fs::exists(ini));
		// a file that exists is left byte for byte
		writeFileAtomic(ini, "appsDevice=sd\n");
		CHECK(a.set(Device::Usb, &why, false) == S::SetResult::Switched && slurp(ini) == "appsDevice=sd\n" && a.saved() == Device::Sd);
		// a refusal bumps nothing (unmounted device)
		S sdOnly;
		sdOnly.init(st(ini), S::Mounts{true, false, "./sdcard", ""});
		const unsigned e1 = sdOnly.epoch();
		CHECK(sdOnly.set(Device::Usb, &why, false) == S::SetResult::Refused && sdOnly.epoch() == e1);
		// a persisted switch afterwards still saves
		CHECK(a.set(Device::Usb, &why, true) == S::SetResult::Switched && slurp(ini) == "version=1\nappsDevice=usb\n" && a.saved() == Device::Usb);
		removeTree(ini, dir, {"/tmp"});
		removeDirIfEmpty(dir);
	}
	// L9 (data side) and the Checking state of the primary area
	{
		PrimaryInput c;
		c.archiveSize = 5 * 1024 * 1024;
		c.device = Device::Usb;
		c.checking = true;
		const PrimaryView v = primaryView(c);
		CHECK(v.kind == PrimaryKind::Checking && !v.enabled && v.label == "Checking…" && !v.caption.empty());
		c.last = PrimaryInput::Last::Failed; // a failure offers Try again even while the scan is out
		c.lastError = "boom";
		CHECK(primaryView(c).kind == PrimaryKind::Failed);
		c.last = PrimaryInput::Last::None;
		c.refusal = InstallRefusal::NoArchiveUrl;
		CHECK(primaryView(c).kind == PrimaryKind::CantInstall);
		c.refusal = InstallRefusal::None;
		c.index = PrimaryInput::Index::Current;
		c.installedVersion = "1";
		CHECK(primaryView(c).kind == PrimaryKind::Installed);
		c.index = PrimaryInput::Index::None;
		c.checking = false;
		CHECK(primaryView(c).kind == PrimaryKind::Download);
	}
	// L13: the one version rule (Detail label, toast): "v" only before a digit, blanks trimmed.
	CHECK(versionLabel("1.0") == "v1.0" && versionLabel(" 2 ") == "v2" && versionLabel("v1") == "v1" && versionLabel("Alpha 0.3.0") == "Alpha 0.3.0");
	CHECK(versionLabel("V1") == "V1" && versionLabel("") == "" && versionLabel("  ") == "");
}


// Increment 13a: the top-bar capsule's state (strip fraction, count, failure flag) from snapshot values.
static void testCapsuleState() {
	{ // nothing in line: no strip, no badge
		JobSnapshot s;
		const CapsuleState c = capsuleState(s, 0);
		CHECK(!c.active && c.count == 0 && !c.failure && c.badge.empty());
	}
	{ // one running download: the strip follows done / total, the badge counts running + queued
		JobSnapshot s;
		JobView run = jv(1, "A", JobState::Downloading);
		run.done = 25;
		run.total = 100;
		run.position = 0;
		JobView q1 = jv(2, "B", JobState::Queued), q2 = jv(3, "C", JobState::Queued);
		s.line = {run};
		s.active = 1;
		CapsuleState c = capsuleState(s, 0);
		CHECK(c.active && c.count == 1 && c.badge == "1" && c.fraction > 0.249f && c.fraction < 0.251f && !c.failure);
		s.line = {run, q1, q2};
		s.active = 3;
		c = capsuleState(s, 0);
		CHECK(c.count == 3 && c.badge == "3" && c.fraction > 0.249f && c.fraction < 0.251f);
	}
	{ // an internal job in front does not count (JobSnapshot::active is user jobs only) and is not "the running job"
		JobSnapshot s;
		JobView clean = jv(1, "x", JobState::Installing, JobKind::Cleanup);
		clean.internal = true;
		clean.done = 90;
		clean.total = 100;
		JobView q = jv(2, "B", JobState::Queued);
		s.line = {clean, q};
		s.active = 1;
		const CapsuleState c = capsuleState(s, 0);
		CHECK(c.active && c.count == 1 && c.fraction == 0);
	}
	{ // no measure: checking, committing, a short Delete (a sweeping strip: fraction < 0); waiting for the user's OK is an empty strip
		JobSnapshot s;
		s.active = 1;
		JobView v = jv(1, "A", JobState::Verifying);
		s.line = {v};
		CHECK(capsuleState(s, 0).fraction < 0);
		v = jv(1, "A", JobState::Installing);
		v.stageId = Stage::Extracting;
		v.done = 1;
		v.total = 4;
		s.line = {v};
		CHECK(capsuleState(s, 0).fraction > 0.24f && capsuleState(s, 0).fraction < 0.26f);
		v.inCommit = true;
		s.line = {v};
		CHECK(capsuleState(s, 0).fraction < 0);
		v = jv(1, "A", JobState::AwaitingConfirmation);
		v.stageId = Stage::Confirming;
		s.line = {v};
		CHECK(capsuleState(s, 0).fraction == 0 && capsuleState(s, 0).active);
		v = jv(1, "A", JobState::Installing, JobKind::Delete);
		v.stageId = Stage::Deleting;
		v.done = 1;
		v.total = 1;
		s.line = {v};
		CHECK(capsuleState(s, 0).fraction < 0);
		v.total = 5;
		v.done = 2;
		s.line = {v};
		CHECK(capsuleState(s, 0).fraction > 0.39f && capsuleState(s, 0).fraction < 0.41f);
	}
	{ // the failure flag: a Failed user job newer than what Downloads last showed; "!" when nothing is in line, the warn-coloured count otherwise
		JobSnapshot s;
		s.history = {jv(7, "A", JobState::Failed), jv(5, "B", JobState::Done)};
		CapsuleState c = capsuleState(s, 0);
		CHECK(c.failure && !c.active && c.badge == "!" && newestFailedId(s) == 7);
		c = capsuleState(s, 7); // Downloads showed it
		CHECK(!c.failure && c.badge.empty());
		s.line = {jv(9, "C", JobState::Downloading), jv(10, "D", JobState::Queued)};
		s.active = 2;
		c = capsuleState(s, 3);
		CHECK(c.failure && c.badge == "2" && c.count == 2);
		c = capsuleState(s, 7);
		CHECK(!c.failure && c.badge == "2");
		s.history = {jv(12, "E", JobState::Failed), jv(7, "A", JobState::Failed)}; // a newer failure raises it again
		CHECK(capsuleState(s, 7).failure && newestFailedId(s) == 12);
		JobSnapshot d; // finished Done jobs never raise it
		d.history = {jv(3, "A", JobState::Done)};
		CHECK(!capsuleState(d, 0).failure && newestFailedId(d) == 0);
	}
	{ // a long line caps at "99+"
		JobSnapshot s;
		s.active = 150;
		s.line = {jv(1, "A", JobState::Downloading)};
		CHECK(capsuleState(s, 0).badge == "99+");
		s.active = 99;
		CHECK(capsuleState(s, 0).badge == "99");
	}
}

// Increment 13: the Downloads rows (sections, texts, actions) and the subtitle, from snapshot values.
static void testDownloadRows() {
	constexpr uint64_t MiB = 1024ull * 1024;
	auto find = [](const std::vector<DlRow>& rows, JobId id) -> const DlRow* {
		for (const DlRow& r : rows) if (r.id == id) return &r;
		return nullptr;
	};
	{ // the mockup: one running, two queued, one finished, one failed
		JobSnapshot s;
		JobView run = jv(1, "Run", JobState::Downloading);
		run.done = 5 * MiB;
		run.total = 11 * MiB;
		run.device = "sd";
		JobView q1 = jv(2, "Q1", JobState::Queued), q2 = jv(3, "Q2", JobState::Queued);
		q1.archiveSize = 6 * MiB;
		JobView clean = jv(9, "x", JobState::Installing, JobKind::Cleanup);
		clean.internal = true;
		JobView scan = jv(10, "y", JobState::Queued, JobKind::Scan);
		scan.internal = true;
		s.line = {clean, run, q1, scan, q2};
		JobView done = jv(5, "Done", JobState::Done);
		done.device = "sd";
		done.dir = "Done";
		JobView bad = jv(4, "Bad", JobState::Failed);
		bad.error = "The download was damaged. Please try again.";
		bad.summary = installErrorSummary(InstallError::Damaged);
		s.history = {done, bad};
		JobView cancelled = jv(11, "Gone", JobState::Cancelled);
		s.history.push_back(cancelled); // a cancellation is never listed
		DlContext ctx;
		ctx.inCatalog = [](const std::string& slug) { return slug != "Bad"; };
		ctx.etaJob = 1;
		ctx.etaSeconds = 40;
		const std::vector<DlRow> rows = buildDownloadRows(s, ctx);
		CHECK(rows.size() == 5); // no Cleanup, no Scan, no Cancelled
		CHECK(rows[0].id == 1 && rows[0].section == DlSection::Now && rows[1].id == 2 && rows[2].id == 3 && rows[1].section == DlSection::UpNext);
		CHECK(rows[3].id == 5 && rows[4].id == 4 && rows[3].section == DlSection::Finished);
		CHECK(rows[0].status == "5.0 of 11.0 MB · 45% · about 40 s left" && rows[0].action == DlAction::Cancel && rows[0].actionEnabled);
		CHECK(rows[0].fraction > 0.45f && rows[0].fraction < 0.46f && rows[0].name == "Name of Run");
		CHECK(rows[1].status == "6.0 MB · waiting" && rows[1].action == DlAction::Remove && rows[1].actionEnabled);
		CHECK(rows[2].status == "Waiting"); // no size known
		CHECK(rows[3].status == "Installed" && rows[3].tail == "sd:/apps/Done" && rows[3].result == DlResult::Installed && rows[3].action == DlAction::None);
		CHECK(rows[3].tone == DlRow::Tone::Ok);
		CHECK(rows[4].status == "Failed: download damaged" && rows[4].result == DlResult::Failed);
		CHECK(rows[4].reason == "The download was damaged. Please try again." && rows[4].summary == "download damaged"); // the row says the summary, the dialog the reason
		CHECK(rows[4].action == DlAction::Retry && !rows[4].actionEnabled && rows[4].note == "No longer in the catalog"); // Retry is re-resolved
		ctx.inCatalog = [](const std::string&) { return true; };
		const std::vector<DlRow> r2 = buildDownloadRows(s, ctx);
		CHECK(find(r2, 4)->actionEnabled && find(r2, 4)->note.empty());
		ctx.etaJob = 7; // the time left shows only for the job it was measured for
		CHECK(buildDownloadRows(s, ctx)[0].status == "5.0 of 11.0 MB · 45%");
		CHECK(downloadsSubtitle(s) == "1 downloading · 2 waiting");
	}
	{ // no catalog callback: every slug resolves; an empty slug never does (a Delete's Retry always asks again)
		JobSnapshot s;
		JobView f = jv(1, "Z", JobState::Failed);
		f.slug = "";
		JobView d = jv(2, "D", JobState::Failed, JobKind::Delete);
		d.slug = "";
		JobView u = jv(3, "U", JobState::Failed, JobKind::Update);
		s.history = {f, d, u};
		const std::vector<DlRow> rows = buildDownloadRows(s);
		CHECK(!rows[0].actionEnabled && rows[1].actionEnabled && rows[1].action == DlAction::Retry && rows[2].actionEnabled);
	}
	{ // commit: Cancel is greyed with the reason; the stage text says what is going on
		JobSnapshot s;
		JobView v = jv(1, "A", JobState::Installing);
		v.stageId = Stage::Committing;
		v.inCommit = true;
		v.device = "usb";
		s.line = {v};
		DlRow r = buildDownloadRows(s)[0];
		CHECK(r.status == "Finishing… don't turn off your console" && r.action == DlAction::Cancel && !r.actionEnabled);
		CHECK(r.actionWhy.find("USB drive") != std::string::npos && r.actionWhy.find("turn off") != std::string::npos);
		CHECK(r.fraction < 0);
		v = jv(1, "A", JobState::Installing, JobKind::Delete);
		v.stageId = Stage::Deleting;
		v.inCommit = true;
		v.done = 1;
		v.total = 1;
		s.line = {v};
		r = buildDownloadRows(s)[0];
		CHECK(r.status == "Deleting… don't turn off your console" && !r.actionEnabled && r.actionWhy.find("removing") != std::string::npos);
		v.inCommit = false;
		v.total = 4;
		v.done = 1;
		s.line = {v};
		r = buildDownloadRows(s)[0];
		CHECK(r.status == "Deleting… · 25%" && r.actionEnabled);
		CHECK(downloadsSubtitle(s) == "1 deleting");
		v = jv(1, "A", JobState::Finalizing);
		v.stageId = Stage::Finalizing;
		s.line = {v};
		CHECK(!buildDownloadRows(s)[0].actionEnabled);
	}
	{ // waiting for the user's OK: its own words, and Cancel is the ordinary cancel
		JobSnapshot s;
		JobView v = jv(1, "A", JobState::AwaitingConfirmation);
		v.stageId = Stage::Confirming;
		v.confirmPending = true;
		s.line = {v};
		const DlRow r = buildDownloadRows(s)[0];
		CHECK(r.status == "Waiting for your OK" && r.action == DlAction::Cancel && r.actionEnabled && r.fraction == 0);
	}
	{ // a job that is stopping; checking; installing; starting
		JobSnapshot s;
		JobView v = jv(1, "A", JobState::Cancelled);
		v.cancelling = true;
		v.stageId = Stage::Downloading;
		s.line = {v};
		DlRow r = buildDownloadRows(s)[0];
		CHECK(r.section == DlSection::Now && r.status == "Cancelling…" && !r.actionEnabled);
		v = jv(1, "A", JobState::Verifying);
		s.line = {v};
		CHECK(buildDownloadRows(s)[0].status == "Checking the download…");
		v = jv(1, "A", JobState::Installing);
		v.stageId = Stage::Extracting;
		v.done = 1;
		v.total = 2;
		s.line = {v};
		CHECK(buildDownloadRows(s)[0].status == "Installing · 50%");
		v.stageId = Stage::Checking;
		s.line = {v};
		CHECK(buildDownloadRows(s)[0].status == "Starting…");
	}
	{ // finished rows: Updated, Deleted (with what is left behind), a failed Delete and the reason shown as is
		JobSnapshot s;
		JobView up = jv(1, "A", JobState::Done, JobKind::Update);
		up.version = "1.2";
		JobView del = jv(2, "B", JobState::Done, JobKind::Delete);
		JobView left = jv(3, "C", JobState::Done, JobKind::Delete);
		left.dir = "C";
		left.device = "usb";
		JobView bad = jv(4, "D", JobState::Failed, JobKind::Delete);
		bad.error = "";
		s.history = {up, del, left, bad};
		const std::vector<DlRow> rows = buildDownloadRows(s);
		CHECK(rows[0].status == "Updated" && rows[0].tail == "to v1.2" && rows[0].result == DlResult::Updated);
		CHECK(rows[1].status == "Deleted" && rows[1].tail.empty() && rows[1].result == DlResult::Deleted);
		CHECK(rows[2].tail.find("usb:/apps/C") != std::string::npos);
		CHECK(rows[3].status == "Failed: something went wrong" && rows[3].reason == "Something went wrong." && rows[3].action == DlAction::Retry);
	}
	{ // wording: nothing claims the download is secure or verified
		JobSnapshot s;
		JobView a = jv(1, "A", JobState::Verifying);
		JobView b = jv(2, "B", JobState::Failed);
		b.error = "The download was damaged. Please try again.";
		s.line = {a};
		s.history = {b, jv(3, "C", JobState::Done)};
		for (const DlRow& r : buildDownloadRows(s)) {
			const std::string t = r.status + " " + r.tail + " " + r.note + " " + r.actionWhy;
			CHECK(t.find("secure") == std::string::npos && t.find("verified") == std::string::npos && t.find("safe") == std::string::npos &&
			      t.find("tamper") == std::string::npos);
		}
	}
	{ // subtitles
		JobSnapshot s;
		CHECK(downloadsSubtitle(s) == "Nothing downloading");
		s.line = {jv(1, "A", JobState::Queued), jv(2, "B", JobState::Queued)};
		CHECK(downloadsSubtitle(s) == "2 waiting");
		s.line = {jv(1, "A", JobState::Downloading), jv(2, "B", JobState::Queued)};
		CHECK(downloadsSubtitle(s) == "1 downloading · 1 waiting");
		JobView clean = jv(3, "x", JobState::Installing, JobKind::Cleanup);
		clean.internal = true;
		s.line = {clean};
		CHECK(downloadsSubtitle(s) == "Nothing downloading");
	}
	CHECK(cancelRefusedText(JobKind::Install, Device::Sd).find("SD card") != std::string::npos);
	CHECK(cancelRefusedText(JobKind::Delete, Device::Usb).find("USB drive") != std::string::npos);
}

// Increment 13, review fixes 2026-12-03: one-line summaries, the failure dialog, Retry's guards, the page-wise "seen", the cancel answers, the focus rule.
static void testDownloadsReview() {
	auto badWord = [](const std::string& t) {
		for (const char* w : {"secure", "verified", "safe", "tamper", "https", "TLS"})
			if (t.find(w) != std::string::npos) return true;
		return false;
	};
	{ // a summary for EVERY case: short, lowercase, one line, no security wording
		std::vector<std::string> all;
		for (int i = 0; i <= (int)InstallError::Interrupted; i++) all.push_back(installErrorSummary((InstallError)i));
		for (int i = 0; i <= (int)DeleteError::JournalNamesApp; i++) all.push_back(deleteErrorSummary((DeleteError)i));
		for (int i = (int)HttpError::NoNetwork; i <= (int)HttpError::Redirects; i++) all.push_back(downloadErrorSummary((HttpError)i));
		all.push_back(journalBlockerSummary(kJournalRestartText));
		all.push_back(journalBlockerSummary(kJournalUnreadableText));
		all.push_back(kSummaryGeneric);
		for (const std::string& t : all) {
			CHECK(!t.empty() && t.size() <= 40);
			CHECK(t[0] >= 'a' && t[0] <= 'z');
			CHECK(t.find('\n') == std::string::npos && t.back() != '.' && !badWord(t));
		}
		CHECK(downloadErrorSummary(HttpError::None).empty() && journalBlockerSummary("anything else").empty());
		CHECK(installErrorSummary(InstallError::Damaged) == "download damaged" && installErrorSummary(InstallError::NoSpace) == "not enough space");
		CHECK(installErrorSummary(InstallError::ListingMismatch) == "shop file doesn't match its listing");
		CHECK(installErrorSummary(InstallError::NetworkDown) == "no internet connection" && installErrorSummary(InstallError::FolderOwned) == "another app uses this folder");
		CHECK(deleteErrorSummary(DeleteError::FolderOwned) == "another app uses this folder" && deleteErrorSummary(DeleteError::RecordsUnreadable) == "records can't be read");
		CHECK(deleteErrorSummary(DeleteError::JournalPending) == "an unfinished install is in the way" && journalBlockerSummary(kJournalRestartText) == "an unfinished install is in the way");
		CHECK(downloadErrorSummary(HttpError::NoNetwork) == "no internet connection");
		PreflightInput pi;
		pi.hasAppsDevice = true;
		pi.urlAllowed = true;
		pi.archiveSize = 10 << 20;
		pi.uncompressedSize = 20 << 20;
		pi.freeBytes = 1 << 20;
		const PreflightResult pr = decide(pi);
		CHECK(pr.fail == PreflightFail::NoSpace && pr.summary == "not enough space");
		pi.skipSpace = true; // the queue-time check: no disk figure, no space rule
		pi.freeBytes.reset();
		CHECK(decide(pi).ok());
		pi.skipSpace = false;
		pi.freeBytes = 1ull << 40;
		pi.net = net::NetState::Down;
		CHECK(decide(pi).summary == "no internet connection");
	}
	{ // the queue carries the summary of a Failed job, and a later Delete that succeeds clears the older failed Delete of the same app (review L3)
		JobQueue q;
		JobSpec sp;
		sp.slug = "wiimc";
		sp.name = "WiiMC";
		const JobId a = q.add(JobKind::Delete, sp);
		q.markStarted(q.nextToStart()->id);
		CHECK(q.finish(a, JobState::Failed, "Some files or folders couldn't be deleted. Try again.", false, {}, "some files couldn't be deleted"));
		CHECK(q.history().size() == 1 && q.history()[0].summary == "some files couldn't be deleted");
		JobSpec other;
		other.slug = "other";
		const JobId o = q.add(JobKind::Delete, other);
		q.markStarted(q.nextToStart()->id);
		q.finish(o, JobState::Failed, "x", false, {}, "y");
		const JobId inst = q.add(JobKind::Install, sp);
		q.markStarted(q.nextToStart()->id);
		q.finish(inst, JobState::Failed, "x", false, {}, "z");
		CHECK(q.history().size() == 3);
		const JobId b = q.add(JobKind::Delete, sp);
		q.markStarted(q.nextToStart()->id);
		CHECK(q.finish(b, JobState::Done, "", false, "wiimc", "ignored"));
		CHECK(q.history().size() == 3); // the Done Delete is in, the older failed Delete of wiimc is out; the other app's and the Install failure stay
		CHECK(q.history()[0].id == b && q.history()[0].summary.empty());
		bool oldGone = true, otherKept = false, instKept = false;
		for (const JobEntry& e : q.history()) {
			if (e.id == a) oldGone = false;
			if (e.id == o) otherKept = true;
			if (e.id == inst) instKept = true;
		}
		CHECK(oldGone && otherKept && instKept);
		// a folder-only delete (no slug) is matched by its folder
		JobQueue q2;
		JobSpec d1;
		d1.deleteDir = "Mine";
		const JobId f = q2.add(JobKind::Delete, d1);
		q2.markStarted(q2.nextToStart()->id);
		q2.finish(f, JobState::Failed, "x", false, {}, "y");
		const JobId g = q2.add(JobKind::Delete, d1);
		q2.markStarted(q2.nextToStart()->id);
		q2.finish(g, JobState::Done, "", false, {});
		CHECK(q2.history().size() == 1 && q2.history()[0].id == g);
		// a failed second Delete does not clear the first (both reasons stay)
		JobQueue q3;
		const JobId h1 = q3.add(JobKind::Delete, sp);
		q3.markStarted(q3.nextToStart()->id);
		q3.finish(h1, JobState::Failed, "x", false, {}, "y");
		const JobId h2 = q3.add(JobKind::Delete, sp);
		q3.markStarted(q3.nextToStart()->id);
		q3.finish(h2, JobState::Failed, "x", false, {}, "y");
		CHECK(q3.history().size() == 2);
	}
	{ // rows: the summary, the cancelling and commit rows (M2, L1), Retry while the app is in line
		JobSnapshot s;
		JobView c = jv(1, "A", JobState::Cancelled);
		c.cancelling = true;
		s.line = {c};
		DlRow r = buildDownloadRows(s)[0];
		CHECK(r.status == "Cancelling…" && !r.actionEnabled && r.actionWhy == "It's already stopping.");
		JobView m = jv(1, "A", JobState::Installing);
		m.inCommit = true;
		m.stageId = Stage::Committing;
		s.line = {m};
		r = buildDownloadRows(s)[0];
		CHECK(r.tone == DlRow::Tone::Warn && !r.actionWhy.empty()); // "don't turn off your console" in the warning colour
		JobView plain = jv(1, "A", JobState::Downloading);
		s.line = {plain};
		r = buildDownloadRows(s)[0];
		CHECK(r.tone == DlRow::Tone::Muted && r.actionEnabled && r.actionWhy.empty());

		JobSnapshot t;
		JobView bad = jv(4, "App", JobState::Failed);
		bad.error = "Not enough space on the SD card: about 40 MB is needed, 3 MB is free.";
		bad.summary = "not enough space";
		bad.cardMaybeChanged = false;
		bad.device = "usb";
		t.history = {bad};
		r = buildDownloadRows(t)[0];
		CHECK(r.status == "Failed: not enough space" && r.summary == "not enough space" && r.reason == bad.error && !r.cardMaybeChanged && r.device == "usb");
		CHECK(r.action == DlAction::Retry && r.actionEnabled && r.note.empty() && r.tone == DlRow::Tone::Warn);
		t.line = {jv(8, "App", JobState::Queued)}; // the same app is in line: Retry is greyed with its note
		r = buildDownloadRows(t).back(); // the line comes first
		CHECK(r.id == 4 && !r.actionEnabled && r.note == "Already in line");
		t.line = {jv(8, "Other", JobState::Queued)};
		CHECK(buildDownloadRows(t).back().actionEnabled);
		CHECK(std::string(dlActionLabel(DlAction::Cancel)) == "Cancel" && std::string(dlActionLabel(DlAction::Remove)) == "Remove" &&
		      std::string(dlActionLabel(DlAction::Retry)) == "Retry" && std::string(dlActionLabel(DlAction::None)).empty());
	}
	{ // retryAlreadyInLine: install / update retries look at Install and Update jobs of the slug, a Delete retry at Delete jobs
		JobSnapshot s;
		s.line = {jv(1, "A", JobState::Downloading), jv(2, "B", JobState::Queued, JobKind::Delete)};
		s.line[1].deleteDir = "BDir";
		CHECK(retryAlreadyInLine(s, JobKind::Install, "A", {}) && retryAlreadyInLine(s, JobKind::Update, "A", {}));
		CHECK(!retryAlreadyInLine(s, JobKind::Install, "B", {}) && !retryAlreadyInLine(s, JobKind::Install, "C", {}));
		CHECK(retryAlreadyInLine(s, JobKind::Delete, "B", {}) && !retryAlreadyInLine(s, JobKind::Delete, "A", {}));
		CHECK(retryAlreadyInLine(s, JobKind::Delete, "", "BDir") && !retryAlreadyInLine(s, JobKind::Delete, "", "Nope") && !retryAlreadyInLine(s, JobKind::Delete, "", ""));
		JobView clean = jv(3, "A", JobState::Installing, JobKind::Cleanup);
		clean.internal = true;
		JobSnapshot s2;
		s2.line = {clean};
		CHECK(!retryAlreadyInLine(s2, JobKind::Install, "A", {}));
		CHECK(!retryAlreadyInLine(s, JobKind::Install, "", {})); // no slug: never matches
	}
	{ // the failure dialog: title, the full reason, "Nothing was changed on ..." and Try again
		DlRow r;
		r.id = 3;
		r.kind = JobKind::Install;
		r.name = "Snes9x GX";
		r.result = DlResult::Failed;
		r.action = DlAction::Retry;
		r.actionEnabled = true;
		r.reason = "The download was damaged. Please try again.";
		r.cardMaybeChanged = false;
		r.device = "sd";
		FailureDialog d = failureDialog(r);
		CHECK(d.title == "Snes9x GX couldn't be installed" && d.canRetry);
		CHECK(d.message == "The download was damaged. Please try again.\n\nNothing was changed on your SD card.");
		r.kind = JobKind::Update;
		r.device = "usb";
		CHECK(failureDialog(r).title == "Snes9x GX couldn't be updated" && failureDialog(r).message.find("on your USB drive.") != std::string::npos);
		r.cardMaybeChanged = true; // the card may not be settled: never say nothing changed
		r.reason = kJournalRestartText;
		d = failureDialog(r);
		CHECK(d.message == kJournalRestartText && d.message.find("Nothing was changed") == std::string::npos);
		r.kind = JobKind::Delete;
		r.cardMaybeChanged = false;
		r.reason = deleteErrorText(DeleteError::FolderOwned, Device::Sd);
		CHECK(failureDialog(r).title == "Snes9x GX couldn't be deleted");
		CHECK(failureDialog(r).message == r.reason); // it already says "Nothing was deleted."
		r.reason = "Some files or folders couldn't be deleted. Try again.";
		CHECK(failureDialog(r).message.find("Nothing was changed on your USB drive.") != std::string::npos);
		r.actionEnabled = false; // Retry greyed (not in the catalog / already in line): no "Try again"
		CHECK(!failureDialog(r).canRetry);
		r.actionEnabled = true;
		r.name = "A very very long app name that goes on and on";
		CHECK(failureDialog(r).title.size() <= 24 + std::string(" couldn't be deleted").size() && failureDialog(r).title.find("...") != std::string::npos);
		r.reason.clear();
		CHECK(failureDialog(r).message.rfind("Something went wrong.", 0) == 0);
		r.device.clear();
		CHECK(failureDialog(r).message.find("SD card or USB drive") != std::string::npos);
	}
	{ // only the failures on the drawn page are marked seen (L2)
		std::vector<DlRow> rows(6);
		for (size_t i = 0; i < rows.size(); i++) {
			rows[i].id = (JobId)(60 - i * 10);
			rows[i].result = (i == 0 || i == 3 || i == 5) ? DlResult::Failed : DlResult::Installed;
		}
		CHECK(newestFailedInRange(rows, 0, 3) == 60);
		CHECK(newestFailedInRange(rows, 1, 3) == 0);
		CHECK(newestFailedInRange(rows, 3, 6) == 30);
		CHECK(newestFailedInRange(rows, 4, 6) == 10);
		CHECK(newestFailedInRange(rows, 0, 0) == 0 && newestFailedInRange(rows, 2, 99) == 30);
		// with the capsule: a failure on page 2 stays unseen after page 1 was drawn
		JobSnapshot s;
		s.history = {jv(60, "A", JobState::Done), jv(50, "B", JobState::Failed)};
		const std::vector<DlRow> built = buildDownloadRows(s);
		JobId seen = 0;
		seen = std::max(seen, newestFailedInRange(built, 0, 1)); // page one holds only the Done row
		CHECK(capsuleState(s, seen).failure);
		seen = std::max(seen, newestFailedInRange(built, 1, 2)); // page two drawn
		CHECK(!capsuleState(s, seen).failure);
	}
	{ // Cancel that did not take: the answer depends on what the job is (M2)
		JobQueue q;
		JobSpec sp;
		sp.slug = "a";
		const JobId id = q.add(JobKind::Install, sp);
		CHECK(q.nextToStart() && q.markStarted(id));
		CHECK(cancelRefusal(q, id, Device::Sd).find("SD card") != std::string::npos); // running, not cancelled: the commit-phase text
		q.find(id)->cell->enterCommit();
		CHECK(cancelRefusal(q, id, Device::Usb).find("USB drive") != std::string::npos && !q.cancel(id));
		CHECK(cancelRefusal(q, 999, Device::Sd).empty());          // unknown / gone: nothing to say
		JobQueue q2;
		const JobId j = q2.add(JobKind::Install, sp);
		q2.markStarted(j);
		q2.find(j)->cell->markFinished(); // the runner returned, the result is on its way
		CHECK(!q2.cancel(j));
		CHECK(cancelRefusal(q2, j, Device::Sd) == "It has already finished.");
		q2.finish(j, JobState::Done, "");
		CHECK(cancelRefusal(q2, j, Device::Sd).empty()); // in the history now: nothing to say
		JobQueue q3;
		const JobId k = q3.add(JobKind::Install, sp);
		q3.markStarted(k);
		CHECK(q3.cancel(k));
		CHECK(cancelRefusal(q3, k, Device::Sd) == "It's already stopping.");
		const JobId d = q3.add(JobKind::Delete, sp);
		(void)d;
	}
	{ // the focus rule (H1): nothing changes while a dialog or a fade is up, and a vanished action hands the focus on
		DlFocusIn in;
		in.hadActionFocus = true;
		in.actionFocused = false;
		in.anyActions = true;
		in.onTop = false; // a dialog is open: the layer-0 items hold no focus, and the screen must not grab it back
		DlFocusOut o = downloadsFocus(in);
		CHECK(!o.focusFirst && o.hadActionFocus && !o.pendingFirst);
		in.pendingFirst = true; // not even a pending "first action of the next page"
		o = downloadsFocus(in);
		CHECK(!o.focusFirst && o.pendingFirst && o.hadActionFocus);
		in.onTop = true; // the dialog closed: the lost focus goes to the first action
		in.pendingFirst = false;
		o = downloadsFocus(in);
		CHECK(o.focusFirst && !o.hadActionFocus);
		in.pointerMode = true; // never in pointer mode
		CHECK(!downloadsFocus(in).focusFirst);
		in.pointerMode = false;
		in.actionFocused = true; // still focused: nothing to do, and it is remembered
		o = downloadsFocus(in);
		CHECK(!o.focusFirst && o.hadActionFocus);
		in.actionFocused = false;
		in.hadActionFocus = false; // focus was elsewhere (Back): left alone
		CHECK(!downloadsFocus(in).focusFirst);
		in.pendingFirst = true; // Down to the next page
		o = downloadsFocus(in);
		CHECK(o.focusFirst && !o.pendingFirst);
		in.anyActions = false;
		CHECK(!downloadsFocus(in).focusFirst);
	}
	{ // L1 (round 2): the item that had focus when a dialog opened gets it back when the layer is live again, if it is still there
		DlFocusIn in;
		in.anyActions = true;
		in.hadActionFocus = true;
		// live: the memory follows the focused item (a row or a pill)
		in.focusedId = 77;
		in.actionFocused = true;
		DlFocusOut o = downloadsFocus(in);
		CHECK(o.rememberedId == 77 && !o.restoreRemembered && o.wasOnTop);
		// a dialog opens: the focus is cleared by the Ui, the memory stays 77 and nothing is restored or changed meanwhile
		in.onTop = false;
		in.wasOnTop = true;
		in.rememberedId = o.rememberedId;
		in.focusedId = 0;
		in.actionFocused = false;
		in.rememberedExists = true;
		o = downloadsFocus(in);
		CHECK(!o.restoreRemembered && !o.focusFirst && o.rememberedId == 77 && !o.wasOnTop);
		in.wasOnTop = false;
		o = downloadsFocus(in); // still open, many frames
		CHECK(!o.restoreRemembered && !o.focusFirst && o.rememberedId == 77 && !o.wasOnTop);
		// it closes: the same item gets the focus back, not the first action
		in.onTop = true;
		o = downloadsFocus(in);
		CHECK(o.restoreRemembered && !o.focusFirst && o.rememberedId == 77 && o.wasOnTop);
		// ... but not in pointer mode (the pointer decides there)
		in.pointerMode = true;
		o = downloadsFocus(in);
		CHECK(!o.restoreRemembered && !o.focusFirst);
		in.pointerMode = false;
		// the item is gone (a Cancel that finished meanwhile): the first action, as before
		in.rememberedExists = false;
		o = downloadsFocus(in);
		CHECK(!o.restoreRemembered && o.focusFirst);
		// nothing was focused when the dialog opened: nothing to restore, and the old rule decides
		in.rememberedExists = true;
		in.rememberedId = 0;
		in.hadActionFocus = false;
		o = downloadsFocus(in);
		CHECK(!o.restoreRemembered && !o.focusFirst);
		// once back, a later focus loss is NOT restored (only the frame the layer came back)
		in.wasOnTop = true;
		in.rememberedId = 77;
		in.hadActionFocus = true;
		o = downloadsFocus(in);
		CHECK(!o.restoreRemembered && o.focusFirst);
	}
	{ // M1 (round 2): a finished job's result may carry the refreshed version and size; a failed one never changes the entry
		JobQueue q;
		JobSpec sp;
		sp.slug = "a";
		sp.version = "1.0";
		sp.archiveSize = 10;
		const JobId a = q.add(JobKind::Install, sp);
		q.markStarted(a);
		CHECK(q.finish(a, JobState::Done, "", false, "adir", "", "2.0", 20));
		CHECK(q.history().size() == 1 && q.history()[0].spec.version == "2.0" && q.history()[0].spec.archiveSize == 20 && q.history()[0].dir == "adir");
		const JobId b = q.add(JobKind::Install, sp);
		q.markStarted(b);
		CHECK(q.finish(b, JobState::Done, "")); // nothing learned: the queued facts stay
		CHECK(q.history()[0].spec.version == "1.0" && q.history()[0].spec.archiveSize == 10);
		const JobId c = q.add(JobKind::Install, sp);
		q.markStarted(c);
		CHECK(q.finish(c, JobState::Failed, "x", false, "", "", "3.0", 30));
		CHECK(q.history()[0].spec.version == "1.0" && q.history()[0].spec.archiveSize == 10);
	}
}


// ---- Increments 14 and 14a: My apps rows, counts, tabs, paging, Update all, the texts ----
static ScanApp saN(const std::string& dir, const std::string& name, const std::string& version, const std::string& manifestSlug = {}) {
	ScanApp a = sa(dir, version, manifestSlug);
	a.name = name;
	return a;
}

static void testMyApps() {
	CatalogRefs refs = refsOf({{"wiimc", "1.3.0"}, {"TinyLoad", "0.2"}, {"Eject_DVD", "1.0"}, {"snes9xgx", "4.5"}, {"zeta", "2"}, {"alpha", "1"}, {"locked", "9"}, {"BounceWii", "1.0"}});
	refs[foldKey("locked")].installable = false; // an app the shop's data does not let OpenShop install: never "updatable"
	const CatalogLookup cat = [](const std::string& slug, CatalogInfo& out) {
		if (slug == "wiimc") { out.name = "WiiMC"; out.archiveSize = 20344832; return true; }
		if (slug == "TinyLoad") { out.name = "Tiny Load"; out.archiveSize = 30000; return true; }
		if (slug == "Eject_DVD") { out.name = "Eject DVD"; out.archiveSize = 0; return true; }
		if (slug == "snes9xgx") { out.name = "Snes9x GX"; out.archiveSize = 3000000; return true; }
		if (slug == "zeta") { out.name = "Zeta"; return true; }
		if (slug == "alpha") { out.name = "alpha"; return true; }
		if (slug == "locked") { out.name = "Locked"; return true; }
		return false; // BounceWii: the lookup does not know it (the name falls back to the folder)
	};
	auto build = [&](ScanResult r, const CatalogRefs& rf) {
		InstalledIndex ix;
		ix.beginScan(1);
		r.epoch = 1;
		r.device = "sd";
		r.listed = true;
		CHECK(ix.applyScan(std::move(r), 1, rf));
		return ix;
	};
	ScanResult r;
	ScanApp leftover = sa("BounceWii", "");
	leftover.hasMeta = false;
	leftover.leftoverCandidate = true; // matched by folder name, but only the user's own files are there
	r.apps = {saN("WiiMC", "wiimc", "1.2.3", "wiimc"),    // manifest, old: Update
	          saN("tinyload", "TinyLoad", "0.2"),         // hand install, current: UP TO DATE
	          saN("Eject_DVD", "Eject_DVD", ""),          // hand install without a version: Update ("unknown")
	          saN("SNES9XGX", "S", "4.0", "snes9xgx"),    // manifest, old: Update
	          saN("zeta", "Zeta", "2"),                   // current
	          saN("alpha", "alpha", "0.5"),               // old: Update, sorts before WiiMC
	          saN("locked", "Locked", "1"),               // different version but not installable: UP TO DATE
	          saN("zzz-folder", "Zed Folder", "3.0"),     // not in the catalog
	          saN("Another", "", ""),                     // not in the catalog, no name, no version
	          leftover};
	InstalledIndex ix = build(r, refs);
	const uint32_t rev0 = ix.revision();

	// counts: leftovers are not installed apps; updates are the ones the UI offers
	const MyAppsCounts c = myAppsCounts(ix);
	CHECK(c.installed == 9 && c.updates == 4 && ix.updateCount() == 4);
	CHECK(defaultTab(4) == MyAppsTab::Updates && defaultTab(0) == MyAppsTab::All && defaultTab(1) == MyAppsTab::Updates);
	CHECK(effectiveTab(std::nullopt, 3) == MyAppsTab::Updates && effectiveTab(std::nullopt, 0) == MyAppsTab::All);
	CHECK(effectiveTab(MyAppsTab::All, 3) == MyAppsTab::All && effectiveTab(MyAppsTab::Updates, 0) == MyAppsTab::Updates); // the user's pick wins

	// Updates tab: ONLY update rows, in name order (folded), with the versions and sizes
	const std::vector<MyAppsRow> up = myAppsRows(MyAppsTab::Updates, ix, cat);
	CHECK(up.size() == 4);
	for (const MyAppsRow& row : up) CHECK(row.kind == MyRowKind::Update && !row.slug.empty() && !row.available.empty());
	CHECK(up[0].name == "alpha" && up[1].name == "Eject DVD" && up[2].name == "Snes9x GX" && up[3].name == "WiiMC");
	CHECK(up[3].installed == "v1.2.3" && up[3].available == "v1.3.0" && up[3].sizeText == formatSize(20344832) && up[3].slug == "wiimc" && up[3].dir == "WiiMC");
	CHECK(up[0].installed == "v0.5" && up[0].available == "v1" && up[0].sizeText.empty()); // the lookup gave no size
	CHECK(up[1].installed.empty() && up[1].sizeText.empty() && updateLineText(up[1]) == "unknown → v1.0");
	CHECK(updateLineText(up[3]) == "v1.2.3 → v1.3.0 · " + formatSize(20344832));
	// the Updates tab has no UP TO DATE and no Not-in-catalog rows
	for (const MyAppsRow& row : up) CHECK(row.kind != MyRowKind::UpToDate && row.kind != MyRowKind::NotInCatalog);

	// All installed: updates, then UP TO DATE, then Not in catalog; each in name order; the leftover is nowhere
	const std::vector<MyAppsRow> all = myAppsRows(MyAppsTab::All, ix, cat);
	CHECK(all.size() == 9);
	std::vector<MyRowKind> kinds;
	for (const MyAppsRow& row : all) kinds.push_back(row.kind);
	CHECK(kinds == (std::vector<MyRowKind>{MyRowKind::Update, MyRowKind::Update, MyRowKind::Update, MyRowKind::Update, MyRowKind::UpToDate, MyRowKind::UpToDate,
	                                      MyRowKind::UpToDate, MyRowKind::NotInCatalog, MyRowKind::NotInCatalog}));
	CHECK(all[4].name == "Locked" && all[5].name == "Tiny Load" && all[6].name == "Zeta");
	CHECK(all[4].installed == "v1" && all[4].available.empty()); // not installable: plain "UP TO DATE", never an update
	CHECK(all[7].name == "Another" && all[7].slug.empty() && all[7].dir == "Another" && all[7].installed.empty());
	CHECK(all[8].name == "Zed Folder" && all[8].installed == "v3.0"); // meta.xml's name for a folder nobody lists
	for (const MyAppsRow& row : all) CHECK(row.dir != "BounceWii" && row.name != "BounceWii");
	// the first four rows of All are exactly the Updates rows
	for (size_t i = 0; i < 4; i++) CHECK(all[i].dir == up[i].dir && all[i].slug == up[i].slug);

	// the index's leftover: matched, not an update, not counted; Detail says Reinstall
	CHECK(ix.find("BounceWii") && ix.find("BounceWii")->leftover && !ix.find("BounceWii")->updatable);

	// names are made display-safe (control characters), cut at 60 bytes
	{
		ScanResult q;
		q.apps = {saN("evil", std::string("Bad\x01name\n") + std::string(100, 'x'), "1")};
		InstalledIndex j = build(q, CatalogRefs{});
		const std::vector<MyAppsRow> er = myAppsRows(MyAppsTab::All, j, cat);
		CHECK(er.size() == 1 && er[0].name.size() <= 60 && er[0].name.find('\x01') == std::string::npos && er[0].name.find('\n') == std::string::npos);
	}

	// an incomplete scan claims no update at all: every matched app is UP TO DATE and the Updates tab is empty
	{
		ScanResult q = r;
		q.foldersTruncated = true;
		InstalledIndex j = build(q, refs);
		CHECK(!j.ownershipKnown() && myAppsCounts(j).updates == 0 && myAppsRows(MyAppsTab::Updates, j, cat).empty());
		CHECK(myAppsRows(MyAppsTab::All, j, cat).size() == 9);
	}
	// the catalog lookup failing for a matched slug falls back to the installed name, then the folder
	{
		ScanResult q;
		q.apps = {saN("wiimc", "Meta Name", "1.2.3", "wiimc"), saN("TinyLoad", "", "0.1")};
		InstalledIndex j = build(q, refs);
		const std::vector<MyAppsRow> fr = myAppsRows(MyAppsTab::All, j, [](const std::string&, CatalogInfo&) { return false; });
		CHECK(fr.size() == 2 && fr[0].name == "Meta Name" && fr[1].name == "TinyLoad" && fr[0].sizeText.empty());
		CHECK(myAppsRows(MyAppsTab::All, j, nullptr).size() == 2); // no lookup at all
	}

	// subtitle and labels
	CHECK(myAppsSubtitle(ix, true, Device::Sd) == "9 installed on SD card · 4 updates");
	CHECK(myAppsSubtitle(ix, true, Device::Usb) == "9 installed on USB drive · 4 updates");
	CHECK(tabLabel(MyAppsTab::Updates, c) == "Updates (4)" && tabLabel(MyAppsTab::All, c) == "All installed (9)");
	{
		ScanResult q;
		q.apps = {saN("wiimc", "wiimc", "1.2.3", "wiimc"), saN("TinyLoad", "TinyLoad", "0.2")};
		InstalledIndex one = build(q, refs);
		CHECK(myAppsSubtitle(one, true, Device::Sd) == "2 installed on SD card · 1 update");
		ScanResult q2;
		q2.apps = {saN("TinyLoad", "TinyLoad", "0.2")};
		InstalledIndex none = build(q2, refs);
		CHECK(myAppsSubtitle(none, true, Device::Sd) == "1 installed on SD card");
		InstalledIndex empty = build(ScanResult(), refs);
		CHECK(myAppsSubtitle(empty, true, Device::Usb) == "0 installed on USB drive");
		InstalledIndex scanning;
		scanning.beginScan(1);
		CHECK(myAppsSubtitle(scanning, true, Device::Sd) == "Checking your SD card…");
		CHECK(myAppsSubtitle(scanning, false, Device::None) == "No SD card or USB drive");
		CHECK(myAppsRows(MyAppsTab::All, scanning, cat).empty());
	}

	// the revision moves with every change the rows depend on (the screen rebuilds only then)
	{
		InstalledIndex j = build(r, refs);
		uint32_t v = j.revision();
		j.rematch(refs);
		CHECK(j.revision() != v);
		v = j.revision();
		j.jobInstalled("wiimc", "WiiMC", "1.3.0", refs);
		CHECK(j.revision() != v && myAppsRows(MyAppsTab::Updates, j, cat).size() == 3 && myAppsCounts(j).updates == 3);
		v = j.revision();
		j.jobDeleted("snes9xgx", "", "", refs);
		CHECK(j.revision() != v && myAppsCounts(j).installed == 8);
		v = j.revision();
		j.clear();
		CHECK(j.revision() != v);
		(void)rev0;
	}

	// ---- paging ----
	{
		auto mk = [](size_t n, MyRowKind k) {
			std::vector<MyAppsRow> v(n);
			for (size_t i = 0; i < n; i++) { v[i].kind = k; v[i].dir = "d" + std::to_string(i); }
			return v;
		};
		const float avail = 310; // 480 - 64 - 4 - (56 + 6 + 32 + 8)
		// M4 Increment 9: Large text makes the rows 66 tall, so a page holds four.
		textsize::setScale(textsize::kLargeScale);
		CHECK(rowH() == 66 && headH() == 27);
		CHECK((pageStarts(mk(9, MyRowKind::Update), avail, false) == std::vector<size_t>{0, 4, 8}));
		CHECK(pageStarts(mk(4, MyRowKind::Update), avail, true) == std::vector<size_t>{0});
		textsize::setScale(1.0f);
		CHECK(pageStarts({}, avail, true) == std::vector<size_t>{0});
		std::vector<MyAppsRow> five = mk(5, MyRowKind::Update);
		CHECK(pageStarts(five, avail, false) == std::vector<size_t>{0});                   // five rows fill the page exactly
		CHECK((pageStarts(mk(6, MyRowKind::Update), avail, false) == std::vector<size_t>{0, 5}));
		CHECK((pageStarts(mk(11, MyRowKind::Update), avail, false) == std::vector<size_t>{0, 5, 10}));
		CHECK(pageStarts(five, avail, true).size() == 2);                                  // with the section label the fifth row goes over
		std::vector<MyAppsRow> mixed = mk(3, MyRowKind::Update);
		for (MyAppsRow& x : mk(2, MyRowKind::UpToDate)) mixed.push_back(x);
		for (MyAppsRow& x : mk(2, MyRowKind::NotInCatalog)) mixed.push_back(x);
		// page 1: UPDATES label + 3 rows (22 + 3*63 = 211), then the UP TO DATE label (4 + 22) and its first row (58) end at 295; the second up-to-date row
		// goes to page 2, which repeats the label; the Not-in-catalog section follows on page 2
		CHECK((pageStarts(mixed, avail, true) == std::vector<size_t>{0, 4}));
		// every row is on exactly one page, in order, and no page is taller than `avail`
		for (size_t n : {0u, 1u, 4u, 5u, 6u, 17u, 100u}) {
			const std::vector<MyAppsRow> v = mk(n, MyRowKind::UpToDate);
			const std::vector<size_t> st = pageStarts(v, avail, true);
			CHECK(!st.empty() && st[0] == 0);
			for (size_t i = 1; i < st.size(); i++) CHECK(st[i] > st[i - 1] && st[i] < v.size());
			for (size_t i = 0; i < st.size() && n > 0; i++) {
				const size_t end = i + 1 < st.size() ? st[i + 1] : v.size();
				CHECK(kHeadH + (float)(end - st[i]) * kRowH + (float)(end - st[i] - 1) * kRowGap <= avail + 0.01f || end - st[i] == 1);
			}
		}
	}
	CHECK(std::string(sectionTitle(MyRowKind::Update)) == "UPDATES" && std::string(sectionTitle(MyRowKind::UpToDate)) == "UP TO DATE" &&
	      std::string(sectionTitle(MyRowKind::NotInCatalog)) == "NOT IN THE OPEN SHOP CHANNEL CATALOG");

	// ---- Update all: the targets skip apps that already have a job in line, and everything that is not an update row ----
	{
		const std::vector<MyAppsRow> allRows = myAppsRows(MyAppsTab::All, ix, cat); // includes UP TO DATE and Not-in-catalog rows: never targets
		JobSnapshot snap;
		CHECK((updateAllTargets(allRows, snap) == std::vector<std::string>{"alpha", "Eject_DVD", "snes9xgx", "wiimc"})); // row order
		CHECK(updateAllTargets(up, snap) == updateAllTargets(allRows, snap));
		snap.line.push_back(jv(1, "Eject_DVD", JobState::Downloading, JobKind::Update));
		snap.line.push_back(jv(2, "wiimc", JobState::Queued, JobKind::Install)); // an Install of it counts too
		JobView internal = jv(3, "alpha", JobState::Queued, JobKind::Scan);
		internal.internal = true;
		snap.line.push_back(internal);                                            // an internal job never blocks
		snap.line.push_back(jv(4, "snes9xgx", JobState::Queued, JobKind::Delete)); // an app being deleted is not updated
		CHECK((updateAllTargets(allRows, snap) == std::vector<std::string>{"alpha"}));
		snap.line.push_back(jv(5, "alpha", JobState::Queued, JobKind::Update));
		CHECK(updateAllTargets(allRows, snap).empty()); // everything is in line: the button is gone
		JobSnapshot hist; // finished and failed jobs do not block
		hist.history.push_back(jv(9, "alpha", JobState::Failed, JobKind::Update));
		CHECK(updateAllTargets(allRows, hist).size() == 4);
	}
	CHECK(updateAllLabel(3) == "Update all (3)" && updateAllLabel(12) == "Update all (12)");

	// ---- review 2026-12-05 M1: a Delete job is matched to a row by folder alone ----
	{
		MyAppsRow nr;
		nr.kind = MyRowKind::NotInCatalog;
		nr.dir = "Old_App";
		JobSnapshot sn;
		CHECK(!rowDeleteInLine(nr, sn));
		JobView del = jv(1, "oldapp-manifest-slug", JobState::Installing, JobKind::Delete); // a record-bearing row: the job carries the manifest's slug
		del.deleteDir = "old_app";
		sn.line.push_back(del);
		CHECK(rowDeleteInLine(nr, sn)); // folded
		nr.dir = "Other";
		CHECK(!rowDeleteInLine(nr, sn));
		nr.dir = "Old_App";
		sn.line[0].internal = true;
		CHECK(!rowDeleteInLine(nr, sn));
		sn.line[0].internal = false;
		sn.line[0].kind = JobKind::Update;
		CHECK(!rowDeleteInLine(nr, sn));
		// deleteInLine: by slug or by folder, Delete jobs only
		JobSnapshot s2;
		JobView d2 = jv(2, "Wiimc", JobState::Queued, JobKind::Delete);
		d2.deleteDir = "WiiMC";
		s2.line.push_back(d2);
		s2.line.push_back(jv(3, "other", JobState::Queued, JobKind::Install));
		CHECK(deleteInLine(s2, "wiimc", {}) && deleteInLine(s2, {}, "wiimc") && deleteInLine(s2, "x", "WIIMC"));
		CHECK(!deleteInLine(s2, "other", {}) && !deleteInLine(s2, {}, {}) && !deleteInLine(s2, "nope", "nope"));
		CHECK(std::string(deleteErrorText(DeleteError::AlreadyDeleting, Device::Sd)) == "This app is already being deleted.");
	}

	// ---- review 2026-12-05 L2: the batch decision after the question ----
	{
		auto now = [](const std::string& slug) {
			BatchNow n;
			n.name = "App " + slug;
			n.inCatalog = slug != "gone";
			n.updatable = slug != "uptodate";
			n.leftover = slug == "left";
			n.inLine = slug == "busy";
			n.flags = slug == "flagged" ? kFlagNand : 0;
			return n;
		};
		const std::vector<BatchEntry> items = {{"ok", 0}, {"flagged", 0}, {"gone", 0}, {"uptodate", 0}, {"left", 0}, {"busy", 0}, {"ok", 0}, {"OK", 0}, {"seen", 0}};
		const BatchPlan p = planUpdateAll(true, false, items, now);
		CHECK(p.outcome == BatchOutcome::Run && p.steps.size() == items.size());
		CHECK(p.steps[0].verdict == BatchVerdict::Queue && p.steps[0].name == "App ok");
		CHECK(p.steps[1].verdict == BatchVerdict::FlagChanged); // gained a flag the user did not see: skipped
		CHECK(p.steps[2].verdict == BatchVerdict::Gone && p.steps[3].verdict == BatchVerdict::NotUpdate && p.steps[4].verdict == BatchVerdict::NotUpdate);
		CHECK(p.steps[5].verdict == BatchVerdict::InLine);
		CHECK(p.steps[6].verdict == BatchVerdict::Duplicate && p.steps[7].verdict == BatchVerdict::Duplicate); // deduped, folded
		CHECK(p.steps[8].verdict == BatchVerdict::Queue);
		// a flag the user DID see is fine
		CHECK(planUpdateAll(true, false, {{"flagged", kFlagNand}}, now).steps[0].verdict == BatchVerdict::Queue);
		CHECK(planUpdateAll(true, false, {{"flagged", kFlagDeprecated}}, now).steps[0].verdict == BatchVerdict::FlagChanged);
		// the device changed, or Cancel: nothing at all
		const BatchPlan dc = planUpdateAll(true, true, items, now);
		CHECK(dc.outcome == BatchOutcome::DeviceChanged && dc.steps.empty());
		const BatchPlan cn = planUpdateAll(false, false, items, now);
		CHECK(cn.outcome == BatchOutcome::Cancelled && cn.steps.empty());
		CHECK(planUpdateAll(false, true, items, now).outcome == BatchOutcome::Cancelled);
		CHECK(planUpdateAll(true, false, {}, now).steps.empty());
		for (BatchVerdict v : {BatchVerdict::Gone, BatchVerdict::NotUpdate, BatchVerdict::InLine, BatchVerdict::FlagChanged}) CHECK(cleanWording(batchVerdictReason(v)) && !batchVerdictReason(v).empty());
		CHECK(batchVerdictReason(BatchVerdict::Queue).empty() && batchVerdictReason(BatchVerdict::Duplicate).empty());
	}

	// ---- review 2026-12-05 L3: a one-app batch does not say "One of them" ----
	{
		const ConfirmText t1 = updateAllConfirmText(1, {{"Mock", kFlagNand}}, Device::Sd);
		CHECK(t1.message.find("This app needs your OK first:") == 0 && t1.message.find("One of them") == std::string::npos);
		CHECK(updateAllConfirmText(3, {{"A", kFlagNand}, {"B", kFlagNand}, {"C", kFlagDeprecated}}, Device::Sd).message.find("All 3 need your OK first:") == 0);
		CHECK(updateAllConfirmText(2, {{"A", kFlagNand}, {"B", kFlagNand}}, Device::Sd).message.find("All 2 need") == 0);
		CHECK(cleanWording(t1.message));
	}

	// ---- shownName strips invisible direction / zero-width characters ----
	{
		CHECK(shownName("Wii\xE2\x80\xAE" "Mc") == "WiiMc");                       // U+202E right-to-left override
		CHECK(shownName("a\xE2\x80\xAA" "b\xE2\x80\xAB" "c\xE2\x80\xAC" "d\xE2\x80\xAD" "e") == "abcde"); // U+202A..U+202D
		CHECK(shownName("a\xE2\x81\xA6" "b\xE2\x81\xA7" "c\xE2\x81\xA8" "d\xE2\x81\xA9" "e") == "abcde"); // U+2066..U+2069
		CHECK(shownName("a\xE2\x80\x8B" "b\xE2\x80\x8C" "c\xE2\x80\x8D" "d\xE2\x80\x8E" "e\xE2\x80\x8F" "f") == "abcdef"); // U+200B..U+200F
		CHECK(shownName("\xEF\xBB\xBF" "Name") == "Name");                          // U+FEFF
		CHECK(shownName("caf\xC3\xA9 \xE2\x80\x93 x\xE2\x80\x94y \xE2\x81\xA5") == "caf\xC3\xA9 \xE2\x80\x93 x\xE2\x80\x94y \xE2\x81\xA5"); // neighbours stay (U+2013, 2014, 2065)
		CHECK(shownName("tab\x01x") == "tab?x");
		CHECK(shownName("\xE2\x80") == "\xE2\x80"); // a truncated sequence is left as it is
	}

	// ---- the combined confirmation and the batch refusal text ----
	{
		const ConfirmText one = updateAllConfirmText(4, {{"Mock: Writes to NAND", kFlagNand}}, Device::Sd);
		CHECK(one.title == "Update 4 apps?" && one.confirmLabel == "Update all" && one.footnote == "Installs to: SD card");
		CHECK(one.message.find("One of them needs your OK first:") == 0 && one.message.find("Mock: Writes to NAND · changes system memory") != std::string::npos);
		CHECK(one.warning.find("system memory") != std::string::npos && one.message.find("deprecated") == std::string::npos);
		const ConfirmText many = updateAllConfirmText(9, {{"A", kFlagNand}, {"B", kFlagDeprecated}, {"C", kFlagNand | kFlagDeprecated}, {"D", kFlagDeprecated}, {"E", kFlagDeprecated}, {"F", kFlagDeprecated}, {"G", kFlagNand}}, Device::Usb);
		CHECK(many.title == "Update 9 apps?" && many.footnote == "Installs to: USB drive");
		CHECK(many.message.find("7 of them need your OK first:") == 0 && many.message.find("and 2 more") != std::string::npos && many.message.find("\nF") == std::string::npos);
		CHECK(many.message.find("C · changes system memory, deprecated") != std::string::npos && many.message.find("B · deprecated") != std::string::npos);
		CHECK(many.warning.find("These apps can change") == 0 && many.message.find("Deprecated apps may be out of date") != std::string::npos);
		CHECK(updateAllConfirmText(1, {{"X", kFlagDeprecated}}, Device::Sd).title == "Update 1 app?");
		CHECK(updateAllConfirmText(1, {{"X", kFlagDeprecated}}, Device::Sd).warning.empty()); // no NAND, no warning paragraph
		// a very long name is cut
		const ConfirmText lng = updateAllConfirmText(2, {{std::string(200, 'n'), kFlagNand}}, Device::Sd);
		CHECK(lng.message.size() < 140);
		for (const std::string& t : {one.title, one.message, one.warning, one.footnote, many.message, many.warning}) CHECK(cleanWording(t));

		CHECK(updateAllFailureTitle(1) == "Couldn't queue 1 update" && updateAllFailureTitle(3) == "Couldn't queue 3 updates");
		CHECK(updateAllFailureText({}).empty());
		CHECK(updateAllFailureText({{"WiiMC", "The Wii isn't online."}}) == "The Wii isn't online.\n\nWiiMC wasn't queued.");
		CHECK(updateAllFailureText({{"WiiMC", "No space."}, {"CavEX", "No space."}}) == "No space.\n\nWiiMC, CavEX weren't queued.");
		CHECK(updateAllFailureText({{"WiiMC", "No space."}, {"CavEX", "Offline."}}) == "WiiMC: No space.\nCavEX: Offline.");
		std::vector<UpdateFailure> many7;
		for (int i = 0; i < 7; i++) many7.push_back({"App" + std::to_string(i), "No space."});
		CHECK(updateAllFailureText(many7) == "No space.\n\nApp0, App1, App2, App3, App4 and 2 more weren't queued.");
		many7[6].reason = "Other.";
		CHECK(updateAllFailureText(many7).find("and 2 more.") != std::string::npos);
		CHECK(cleanWording(updateAllFailureText(many7)) && cleanWording(updateAllFailureTitle(4)));
	}

	// ---- Increment 14a: the "Not in catalog" Delete dialog ----
	{
		DeleteDialogInput in;
		in.appName = "Fake app 1";
		in.deviceIdText = "sd";
		in.device = Device::Sd;
		in.hasManifest = false;
		in.dirs = {"fakeapp-0001"};
		in.inCatalog = false;
		in.notInCatalogFolder = true;
		in.versionText = "v1.1";
		const DeleteConfirmText t = deleteConfirmText(in);
		CHECK(t.title == "Delete folder?" && t.confirmLabel == "Delete folder");
		CHECK(t.lead == "Fake app 1 wasn't installed with OpenShop.");
		CHECK(t.message.find("sd:/apps/fakeapp-0001") != std::string::npos && t.message.find("The whole") != std::string::npos && t.message.find("Version found: v1.1") != std::string::npos);
		in.versionText.clear();
		CHECK(deleteConfirmText(in).message.find("Version found") == std::string::npos);
		in.notInCatalogFolder = false; // a hand install of a catalog app keeps its title
		const DeleteConfirmText h = deleteConfirmText(in);
		CHECK(h.title == "Delete Fake app 1?" && h.confirmLabel == "Delete");
		in.notInCatalogFolder = true;
		in.hasManifest = true; // an app with a record never gets the folder wording
		CHECK(deleteConfirmText(in).title == "Delete Fake app 1?");
		in.hasManifest = false;
		in.leftover = true;
		CHECK(deleteConfirmText(in).title == "Delete Fake app 1?");
		in.leftover = false;
		in.unreadableRecords = {"apps/OpenShop/installed/x.json"}; // damaged: the damaged wording wins
		CHECK(deleteConfirmText(in).title == "Delete Fake app 1?");
		CHECK(cleanWording(t.title + t.lead + t.message + t.confirmLabel));
	}
}

// ---- Increment 15: console support warnings ----
static void testConsoleSupport() {
	using consolerules::Support;
	const std::vector<std::string> all = {"wii", "vwii", "wii_mini"};
	// parsing: the three ids, any case and spacing, and the dev spellings
	Console c = Console::Wii;
	CHECK(consolerules::parse("vwii", c) && c == Console::VWii);
	CHECK(consolerules::parse(" WII_MINI ", c) && c == Console::WiiMini);
	CHECK(consolerules::parse("Wii-Mini", c) && c == Console::WiiMini);
	CHECK(consolerules::parse("mini", c) && c == Console::WiiMini);
	CHECK(consolerules::parse("Wii", c) && c == Console::Wii);
	c = Console::VWii;
	CHECK(!consolerules::parse("", c) && !consolerules::parse("wiiu", c) && !consolerules::parse("gamecube", c) && !consolerules::parse("wii mini 2", c) && c == Console::VWii);
	CHECK(std::string(consoleId(Console::Wii)) == "wii" && std::string(consoleId(Console::VWii)) == "vwii" && std::string(consoleId(Console::WiiMini)) == "wii_mini");

	// matching against supported_platforms
	for (Console k : {Console::Wii, Console::VWii, Console::WiiMini}) {
		CHECK(consolerules::supportOf(all, k) == Support::Yes && !consolerules::unsupported(all, k));
		CHECK(consolerules::supportOf({}, k) == Support::Unknown && !consolerules::unsupported({}, k)); // missing -> never a warning
		CHECK(!consolerules::unsupported({"gamecube"}, k) && !consolerules::unsupported({"", " "}, k)); // only values we don't know -> never a warning
	}
	CHECK(consolerules::unsupported({"wii"}, Console::VWii) && consolerules::unsupported({"wii"}, Console::WiiMini) && !consolerules::unsupported({"wii"}, Console::Wii));
	CHECK(consolerules::unsupported({"wii", "vwii"}, Console::WiiMini) && !consolerules::unsupported({"wii", "vwii"}, Console::VWii));
	CHECK(consolerules::unsupported({"wii", "wii_mini"}, Console::VWii) && !consolerules::unsupported({"wii_mini", "wii"}, Console::WiiMini));
	CHECK(consolerules::unsupported({"vwii"}, Console::Wii) && consolerules::unsupported({"wii_mini"}, Console::Wii)); // the 7 catalog apps made for the others only
	CHECK(!consolerules::unsupported({"VWII"}, Console::VWii) && !consolerules::unsupported({" wii_mini "}, Console::WiiMini) && !consolerules::unsupported({"Wii-Mini"}, Console::WiiMini));
	CHECK(!consolerules::unsupported({"gamecube", "wii"}, Console::Wii) && consolerules::unsupported({"gamecube", "wii"}, Console::VWii)); // a known value next to an unknown one counts
	CHECK(!consolerules::unsupported({"mini"}, Console::WiiMini) && !consolerules::unsupported({"mini"}, Console::Wii)); // only the catalog's exact ids are known

	// the flag: catalog flags plus the console, one mask
	AppEntry a;
	a.platforms = {"wii"};
	CHECK(confirmFlags(a, Console::Wii) == 0 && confirmFlags(a, Console::VWii) == kFlagConsole && confirmFlags(a, Console::WiiMini) == kFlagConsole);
	CHECK(confirmFlags(a) == 0); // the catalog-only form never adds it
	a.flags = {"WRITES_TO_NAND", "DEPRECATED"};
	CHECK(confirmFlags(a, Console::VWii) == (kFlagNand | kFlagDeprecated | kFlagConsole) && confirmFlags(a, Console::Wii) == (kFlagNand | kFlagDeprecated));
	a.platforms.clear();
	CHECK(confirmFlags(a, Console::WiiMini) == (kFlagNand | kFlagDeprecated)); // unknown -> no console flag

	// the single dialog's text
	const std::string vw = "This app isn't made for your Wii U (vWii). It may not start, or may not work properly.";
	CHECK(consoleWarningText(Console::VWii) == vw);
	CHECK(consoleWarningText(Console::WiiMini) == "This app isn't made for your Wii mini. It may not start, or may not work properly.");
	CHECK(consoleWarningText(Console::Wii) == "This app isn't made for your Wii. It may not start, or may not work properly.");
	ConfirmText t = flagConfirmText(kFlagConsole, "Foo", Device::Sd, false, Console::VWii);
	CHECK(t.title == "Install Foo?" && t.message == vw && t.warning.empty() && t.confirmLabel == "Install anyway" && t.footnote == "Installs to: SD card");
	t = flagConfirmText(kFlagConsole, "Foo", Device::Usb, true, Console::WiiMini);
	CHECK(t.title == "Update Foo?" && t.confirmLabel == "Update anyway" && t.footnote == "Installs to: USB drive");
	const char* kNand = "This app can change your console's system memory. Using it incorrectly can make your Wii stop working.";
	t = flagConfirmText(kFlagNand | kFlagDeprecated | kFlagConsole, "Foo", Device::Sd, false, Console::VWii); // ONE dialog with all three
	CHECK(t.warning == kNand && t.message == "This app is marked as deprecated. It may be out of date or no longer work.\n\n" + vw && t.confirmLabel == "Install anyway");
	t = flagConfirmText(kFlagNand | kFlagConsole, "Foo", Device::Sd, false, Console::VWii);
	CHECK(t.warning == kNand && t.message == vw);
	t = flagConfirmText(kFlagNand, "Foo", Device::Sd, false, Console::VWii); // no console flag: the console never leaks in
	CHECK(t.message.empty() && t.confirmLabel == "Install");
	for (Console k : {Console::Wii, Console::VWii, Console::WiiMini}) CHECK(cleanWording(consoleWarningText(k)) && cleanWording(flagConfirmText(kFlagConsole, "Foo", Device::Sd, false, k).message));

	// the Update all batch's combined question
	ConfirmText u = updateAllConfirmText(3, {{"Foo", kFlagConsole}}, Device::Sd, Console::WiiMini);
	CHECK(u.title == "Update 3 apps?" && u.confirmLabel == "Update anyway" && u.warning.empty());
	CHECK(u.message.find("One of them needs your OK first:\nFoo · not made for this console") == 0);
	CHECK(u.message.find("This app isn't made for your Wii mini. It may not start, or may not work properly.") != std::string::npos);
	u = updateAllConfirmText(2, {{"A", kFlagConsole}, {"B", kFlagNand | kFlagConsole}}, Device::Usb, Console::VWii);
	CHECK(u.message.find("All 2 need your OK first:\nA · not made for this console\nB · changes system memory, not made for this console") == 0);
	CHECK(u.message.find("Apps that aren't made for your Wii U (vWii) may not start, or may not work properly.") != std::string::npos && !u.warning.empty() && u.footnote == "Installs to: USB drive");
	u = updateAllConfirmText(2, {{"A", kFlagNand | kFlagDeprecated | kFlagConsole}}, Device::Sd, Console::VWii);
	CHECK(u.message.find("A · changes system memory, deprecated, not made for this console") != std::string::npos && u.confirmLabel == "Update anyway");
	CHECK(updateAllConfirmText(2, {{"A", kFlagNand}}, Device::Sd, Console::VWii).confirmLabel == "Update all"); // no console flag, no "anyway"
	CHECK(cleanWording(u.message) && cleanWording(u.warning));
	{ // the batch plan: a console flag the user did not see is a changed entry, one they saw is confirmed as shown
		auto now = [](const std::string&) {
			BatchNow n;
			n.inCatalog = n.updatable = true;
			n.name = "X";
			n.flags = kFlagConsole;
			return n;
		};
		CHECK(planUpdateAll(true, false, {{"x", kFlagConsole}}, now).steps[0].verdict == BatchVerdict::Queue);
		CHECK(planUpdateAll(true, false, {{"x", 0}}, now).steps[0].verdict == BatchVerdict::FlagChanged);
	}

	// Detail's primary pill
	PrimaryInput in;
	in.archiveSize = 11u << 20;
	in.uncompressedSize = 34u << 20;
	in.device = Device::Sd;
	CHECK(primaryView(in).label == "Download");
	in.unsupportedConsole = true;
	PrimaryView v = primaryView(in);
	CHECK(v.kind == PrimaryKind::Download && v.label == "Download anyway" && v.enabled);
	in.index = PrimaryInput::Index::UpdateAvailable; // an Update keeps its own wording; the dialog carries the console line
	in.installedVersion = "1.0";
	in.catalogVersion = "1.1";
	CHECK(primaryView(in).kind == PrimaryKind::Update && primaryView(in).label == "Update to v1.1" && !primaryView(in).anyway);
	in.index = PrimaryInput::Index::None;
	in.unsupportedConsole = false;
	CHECK(!primaryView(in).anyway && primaryView(in).label == "Download");
	CHECK(v.anyway); // "Download anyway" is flagged by a field, not recognised from its text

	// override values: any case, spaces and dashes, "mini"; anything else is refused and leaves the console alone
	for (const char* ok : {"WII", "Wii", "vWii", "VWII", " vwii ", "WII_MINI", "Wii-Mini", "wii mini", "MINI", "wiimini"}) CHECK(consolerules::parse(ok, c));
	c = Console::VWii;
	for (const char* bad : {"", " ", "wiiu", "wii u", "vwi", "wii_mini2", "wii/mini", "1", "wii\nvwii", "wii;"}) CHECK(!consolerules::parse(bad, c) && c == Console::VWii);
	// the override gate: a release Wii build ignores it; the PC build and a DEBUGTOOLS Wii build honour it
	CHECK(!consolerules::honourOverride(/*wiiBuild*/ true, /*debugTools*/ false));
	CHECK(consolerules::honourOverride(true, true));
	CHECK(consolerules::honourOverride(false, false) && consolerules::honourOverride(false, true));

	// the dev override: devstart console=, the environment beats it, and bad values are kept as typed for the log line
	DevOptions o;
	DevOptions::parseFile("console=vwii\n", o);
	CHECK(o.console == "vwii" && o.active().find("console=vwii") != std::string::npos);
	DevOptions p;
	CHECK(p.console.empty() && p.active().find("console") == std::string::npos);
	const std::string dir = tmpDir();
	writeFileAtomic(dir + "/devstart", "console=wii\n");
	setenv("OPENSHOP_CONSOLE", " wii_mini ", 1);
	DevOptions e = DevOptions::load(dir);
	CHECK(e.console == "wii_mini" && consolerules::parse(e.console, c) && c == Console::WiiMini);
	unsetenv("OPENSHOP_CONSOLE");
	CHECK(DevOptions::load(dir).console == "wii");
	removeTree(dir + "/devstart", dir, {"/tmp"});
	removeDirIfEmpty(dir);
}


int main() {
	testMd5Vectors();
	testMd5Chunked();
	testLibzipLinked();
	testResolver();
	testAppsDeviceStorage();
	testAppsDeviceSetting();
	testAppsDeviceMatrix();
	testAppsDeviceSaveFailed();
	testAppsDeviceDevOptions();
	testRefreshDevOptions();
	testAppsDeviceMore();
	testEntryNames();
	testUnicodeHardening();
	testReviewerNames();
	testFoldAndRoots();
	testFixtureSweep();
	testSlugPaths();
	testVersions();
	testMetaXml();
	testManifestRoundTrip();
	testManifestCorrupt();
	testManifestPathFlags();
	testManifestQueries();
	testMergeForUpdate();
	testRecordWrites();
	testJournal();
	testJournalCorrupt();
	testJournalCrash();
	testManifestUnicodeFold();
	testManifestCapsAndShapes();
	testManifestSaveValidation();
	testManifestDeviceAndFlags();
	testJournalBindings();
	testJournalConsistency();
	testJournalSizeAndFlush();
	testRecordCuts();
	testJobQueue();
	testJobQueueHistoryAndCounts();
	testDevJobOptions();
	testPreflight();
	testMd5Sink();
	testMessages();
	testProgressText();
	testPickFromSnapshot();
	testConfirmTexts();
	testConsoleSupport();
	testConfirmFlow();
	testInstallDevOption();
	testScanDevice();
	testScanEdges();
	testDeleteFactsAndRefresh();
	testReplaceJournal();
	testReplaceOwners();
	testAfterReplaceIndex();
	testReplaceFileOnlyIndex();
	testReplaceTexts();
	testReview2();
	testInstalledIndex();
	testIndexPrimaryViews();
	testIndexReviewFixes();
	testCapsuleState();
	testDownloadRows();
	testDownloadsReview();
	testMyApps();
	return checkReport("install_test");
}
