// SPDX-License-Identifier: GPL-3.0-or-later
// M4 Increment 3a: the ini layer (core/Ini) and settings.ini (core/Settings): parsing rules, bad values per key, round trips, the
// no-write rule, failed writes, and the migration of M3's appsdevice.ini.
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "Check.h"
#include "core/FileUtil.h"
#include "core/Ini.h"
#include "core/Settings.h"

namespace fs = std::filesystem;

struct Dir {
	std::string path;
	Dir() {
		char tmpl[] = "/tmp/openshop-settings-XXXXXX";
		if (!mkdtemp(tmpl)) {
			std::fprintf(stderr, "FATAL: mkdtemp failed\n");
			std::exit(1);
		}
		path = tmpl;
	}
	~Dir() { std::error_code ec; fs::remove_all(path, ec); }
	std::string ini() const { return path + "/settings.ini"; }
	std::string legacy() const { return path + "/appsdevice.ini"; }
};

static std::string slurp(const std::string& p) {
	std::string s;
	readFileCapped(p, s, 65536);
	return s;
}
static bool there(const std::string& p) { std::error_code ec; return fs::exists(p, ec); }

static void testIni() {
	Ini e = Ini::parse("");
	CHECK(e.empty() && e.serialize().empty() && !e.get("a"));
	Ini d = Ini::parse("\xEF\xBB\xBF# c\r\n; d\r\n\r\nA = 1 \r\nb=two\nA=3\nnoeq\n=x\nlast=y");
	CHECK(d.get("a") == "3" && d.get("B") == "two" && d.get("last") == "y"); // case-insensitive, last wins, unterminated line
	CHECK(d.ignoredLines() == 2 && !d.get("noeq"));
	CHECK(d.serialize() == "# c\n; d\n\nA=1\nb=two\nA=3\nnoeq\n=x\nlast=y\n"); // LF, BOM dropped, nothing else lost
	d.set("a", "9"); // the last A, in place, spelling kept
	d.set("new", "n");
	CHECK(d.serialize() == "# c\n; d\n\nA=1\nb=two\nA=9\nnoeq\n=x\nlast=y\nnew=n\n");
	Ini f = Ini::parse("# top\nx=1\n");
	f.setFirst("version", "1");
	CHECK(f.serialize() == "version=1\n# top\nx=1\n");
	f.setFirst("x", "2"); // an existing key is changed in place
	CHECK(f.serialize() == "version=1\n# top\nx=2\n");
	// A round trip of an untouched document is stable.
	Ini g = Ini::parse(d.serialize());
	CHECK(g.serialize() == d.serialize());
}

static void testBool() {
	for (const char* t : {"1", "true", "TRUE", "on", " On ", "yes"}) CHECK(parseSettingBool(t) == true);
	for (const char* t : {"0", "false", "False", "off", "no"}) CHECK(parseSettingBool(t) == false);
	for (const char* t : {"", "2", "maybe", "tru", "-1"}) CHECK(!parseSettingBool(t));
}

static void testDefaultsAndNoWrite() {
	Dir d;
	Settings s = Settings::load(d.path);
	CHECK(s.musicOn && s.version == 1 && !s.migratedLegacy());
	CHECK(s.save() && !there(d.ini())); // nothing changed: no file
	s.musicOn = false;
	CHECK(s.save() && slurp(d.ini()) == "version=1\nmusicOn=0\n");
	Settings t = Settings::load(d.path);
	CHECK(!t.musicOn);
	CHECK(t.save());
	CHECK(slurp(d.ini()) == "version=1\nmusicOn=0\n");
	t.musicOn = true;
	CHECK(t.save() && slurp(d.ini()) == "version=1\nmusicOn=1\n");
	// A launch that changes nothing leaves the file byte for byte (and its mtime alone: no tmp file appears either).
	writeFileAtomic(d.ini(), "# hand written\r\nMusicOn = Off\r\n");
	Settings u = Settings::load(d.path);
	CHECK(!u.musicOn && u.save());
	CHECK(slurp(d.ini()) == "# hand written\r\nMusicOn = Off\r\n" && !there(d.ini() + ".tmp"));
	u.musicOn = true; // changes it: the key keeps its spelling, a version line is added first, comments survive
	CHECK(u.save() && slurp(d.ini()) == "version=1\n# hand written\nMusicOn=1\n");
}

// "Check downloads" (M4 28a): on by default, every spelling of a switch, garbage gives on, and a save keeps what this version does not know.
static void testCheckDownloads() {
	Dir d;
	Settings s = Settings::load(d.path);
	CHECK(s.checkDownloads && s.save() && !there(d.ini()));
	writeFileAtomic(d.ini(), "version=1\nmusicOn=1\n"); // a file from before the key: on
	CHECK(Settings::load(d.path).checkDownloads);
	for (const char* v : {"0", "off", "OFF", "false", "no"}) {
		writeFileAtomic(d.ini(), std::string("checkDownloads=") + v + "\n");
		CHECK(!Settings::load(d.path).checkDownloads);
	}
	for (const char* v : {"1", "on", "On", "true", "yes", "maybe", "", "2"}) { // the last three are garbage
		writeFileAtomic(d.ini(), std::string("checkDownloads=") + v + "\n");
		Settings t = Settings::load(d.path);
		CHECK(t.checkDownloads && t.save() && slurp(d.ini()) == std::string("checkDownloads=") + v + "\n"); // untouched
	}
	writeFileAtomic(d.ini(), "version=1\n# note\nfoo=bar\nmusicOn=1\n");
	Settings t = Settings::load(d.path);
	t.checkDownloads = false;
	CHECK(t.save() && slurp(d.ini()) == "version=1\n# note\nfoo=bar\nmusicOn=1\ncheckDownloads=0\n");
	Settings u = Settings::load(d.path);
	CHECK(!u.checkDownloads);
	u.checkDownloads = true;
	CHECK(u.save() && slurp(d.ini()) == "version=1\n# note\nfoo=bar\nmusicOn=1\ncheckDownloads=1\n");
}

// M4 Increment 2: debugOverlay, off unless the file says otherwise.
static void testDebugOverlayKey() {
	Dir d;
	Settings s = Settings::load(d.path);
	CHECK(!s.debugOverlay && s.save() && !there(d.ini()));
	s.debugOverlay = true;
	CHECK(s.save() && slurp(d.ini()) == "version=1\ndebugOverlay=1\n");
	Settings t = Settings::load(d.path);
	CHECK(t.debugOverlay);
	t.debugOverlay = false;
	CHECK(t.save() && slurp(d.ini()) == "version=1\ndebugOverlay=0\n");
	for (const char* v : {"0", "off", "no", "maybe"}) {
		writeFileAtomic(d.ini(), std::string("debugOverlay=") + v + "\n");
		Settings u = Settings::load(d.path);
		CHECK(!u.debugOverlay && u.save() && slurp(d.ini()) == std::string("debugOverlay=") + v + "\n"); // untouched
	}
	writeFileAtomic(d.ini(), "debugOverlay=on\n");
	CHECK(Settings::load(d.path).debugOverlay);
}

// M4 Increment 9: textSize, Normal unless the file says large. The choice survives a restart, which is when App::init applies it.
static void testTextSizeKey() {
	Dir d;
	Settings s = Settings::load(d.path);
	CHECK(!s.largeText && s.save() && !there(d.ini()));
	s.largeText = true;
	CHECK(s.save() && slurp(d.ini()) == "version=1\ntextSize=large\n");
	Settings t = Settings::load(d.path);
	CHECK(t.largeText);
	t.largeText = false;
	CHECK(t.save() && slurp(d.ini()) == "version=1\ntextSize=normal\n");
	CHECK(!Settings::load(d.path).largeText);
	for (const char* v : {"normal", "Normal", "huge", "1", ""}) {
		writeFileAtomic(d.ini(), std::string("textSize=") + v + "\n");
		Settings u = Settings::load(d.path);
		CHECK(!u.largeText && u.save() && slurp(d.ini()) == std::string("textSize=") + v + "\n"); // untouched
	}
	writeFileAtomic(d.ini(), "textSize=LARGE\n");
	Settings u = Settings::load(d.path);
	CHECK(u.largeText && u.save() && slurp(d.ini()) == "textSize=LARGE\n");
	u.resetToDefaults();
	CHECK(!u.largeText && u.save() && !Settings::load(d.path).largeText);
}

// The audio keys (M4 5): defaults write nothing, good values round-trip, bad ones give the default and stay as written.
static void testAudioKeys() {
	Dir d;
	Settings s = Settings::load(d.path);
	CHECK(s.musicVolume == 10 && s.sfxVolume == 10 && s.musicTrack.empty() && s.playMode == musiclib::PlayMode::InOrder);
	CHECK(s.save() && !there(d.ini()));
	s.musicVolume = 0;
	s.sfxVolume = 7;
	s.musicTrack = "music/A song #2 = x.ogg";
	s.playMode = musiclib::PlayMode::Shuffle;
	CHECK(s.save() && slurp(d.ini()) == "version=1\nmusicVolume=0\nsfxVolume=7\nmusicTrack=music/A song #2 = x.ogg\nplayMode=shuffle\n");
	Settings t = Settings::load(d.path);
	CHECK(t.musicVolume == 0 && t.sfxVolume == 7 && t.musicTrack == "music/A song #2 = x.ogg" && t.playMode == musiclib::PlayMode::Shuffle);
	CHECK(t.musicOn && t.save());
	t.musicVolume = 10; // back to the default: the key is rewritten, not dropped
	t.playMode = musiclib::PlayMode::One;
	CHECK(t.save() && slurp(d.ini()) == "version=1\nmusicVolume=10\nsfxVolume=7\nmusicTrack=music/A song #2 = x.ogg\nplayMode=one\n");

	for (const char* v : {"11", "-1", "5.5", "loud", "", "100"}) {
		const std::string text = std::string("musicVolume=") + v + "\nsfxVolume=" + v + "\n";
		writeFileAtomic(d.ini(), text);
		Settings u = Settings::load(d.path);
		CHECK(u.musicVolume == 10 && u.sfxVolume == 10 && u.save() && slurp(d.ini()) == text); // untouched
	}
	writeFileAtomic(d.ini(), "MusicVolume = 3\nsfxvolume=0\nPlayMode= InOrder \n");
	Settings u = Settings::load(d.path);
	CHECK(u.musicVolume == 3 && u.sfxVolume == 0 && u.playMode == musiclib::PlayMode::InOrder && u.save());
	CHECK(slurp(d.ini()) == "MusicVolume = 3\nsfxvolume=0\nPlayMode= InOrder \n");
	writeFileAtomic(d.ini(), "playMode=loop\n");
	Settings w = Settings::load(d.path);
	CHECK(w.playMode == musiclib::PlayMode::InOrder && w.save() && slurp(d.ini()) == "playMode=loop\n");
}

// The two Catalog keys (M4 27): the same rules as checkDownloads, each on its own.
static void testCatalogKeys() {
	Dir d;
	Settings s = Settings::load(d.path);
	CHECK(s.showDeprecated && s.showUnsupported && s.save() && !there(d.ini()));
	writeFileAtomic(d.ini(), "version=1\nmusicOn=1\n"); // a file from before the keys: on
	s = Settings::load(d.path);
	CHECK(s.showDeprecated && s.showUnsupported);
	for (const char* v : {"0", "off", "OFF", "false", "no"}) {
		writeFileAtomic(d.ini(), std::string("showDeprecated=") + v + "\n");
		Settings t = Settings::load(d.path);
		CHECK(!t.showDeprecated && t.showUnsupported);
		writeFileAtomic(d.ini(), std::string("showUnsupported=") + v + "\n");
		t = Settings::load(d.path);
		CHECK(t.showDeprecated && !t.showUnsupported);
	}
	for (const char* v : {"1", "on", "true", "yes", "maybe", "", "2"}) { // the last three are garbage
		const std::string text = std::string("showDeprecated=") + v + "\nshowUnsupported=" + v + "\n";
		writeFileAtomic(d.ini(), text);
		Settings t = Settings::load(d.path);
		CHECK(t.showDeprecated && t.showUnsupported && t.save() && slurp(d.ini()) == text); // untouched
	}
	writeFileAtomic(d.ini(), "version=1\n# note\nfoo=bar\nmusicOn=1\n");
	Settings t = Settings::load(d.path);
	t.showDeprecated = false;
	t.showUnsupported = false;
	CHECK(t.save() && slurp(d.ini()) == "version=1\n# note\nfoo=bar\nmusicOn=1\nshowDeprecated=0\nshowUnsupported=0\n");
	Settings u = Settings::load(d.path);
	CHECK(!u.showDeprecated && !u.showUnsupported);
	u.showDeprecated = true;
	CHECK(u.save() && slurp(d.ini()) == "version=1\n# note\nfoo=bar\nmusicOn=1\nshowDeprecated=1\nshowUnsupported=0\n");
}

// App.cpp is not linked into any test, so this reads its source: queueing must copy the "Check downloads" setting into the job (JobSpec::checkMd5
// defaults to on, so a lost assignment would silently ignore the switch). Comments and layout do not matter.
static std::string codeOnly(const std::string& src) {
	std::string out;
	for (size_t i = 0; i < src.size(); i++) {
		const char c = src[i];
		if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
			while (i < src.size() && src[i] != '\n') i++;
			out += '\n';
		} else if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
			const size_t end = src.find("*/", i + 2);
			i = end == std::string::npos ? src.size() : end + 1;
		} else if (c == '"' || c == '\'') { // a literal is copied whole: "http://..." is not a comment
			out += c;
			for (i++; i < src.size() && src[i] != c; i++) {
				if (src[i] == '\\' && i + 1 < src.size()) out += src[i++];
				out += src[i];
			}
			out += c;
		} else {
			out += c;
		}
	}
	return out;
}

static void testQueueCopiesCheckDownloads() {
	std::string src;
	CHECK(readFileCapped("src/App.cpp", src, 4u << 20) == ReadStatus::Ok); // the tests run from the repository root
	const std::string code = codeOnly(src);
	const size_t begin = code.find("App::queueInstallImpl(const AppEntry");
	CHECK(begin != std::string::npos);
	if (begin == std::string::npos) return;
	std::string body;
	for (char c : code.substr(begin, code.find("\n}", begin) - begin))
		if (c != ' ' && c != '\t' && c != '\r' && c != '\n') body += c;
	CHECK(body.find("spec.checkMd5=settings_.checkDownloads;") != std::string::npos);
}

// An installed catalog starts unfiltered, so installCatalog must apply the filter; Settings applies it when it is left.
static void testBrowseFilterIsApplied() {
	auto bodyOf = [](const char* file, const char* from, const char* to) {
		std::string src;
		CHECK(readFileCapped(file, src, 4u << 20) == ReadStatus::Ok);
		const std::string code = codeOnly(src);
		const size_t begin = code.find(from);
		CHECK(begin != std::string::npos);
		if (begin == std::string::npos) return std::string();
		std::string body;
		for (char c : code.substr(begin, code.find(to, begin) - begin))
			if (c != ' ' && c != '\t' && c != '\r' && c != '\n') body += c;
		return body;
	};
	CHECK(bodyOf("src/App.cpp", "bool App::installCatalog(", "\n}").find("c.followView(catalog_);catalog_=std::move(c);applyBrowseFilter();") != std::string::npos);
	// Neither App.cpp nor SettingsScreen.cpp is linked into a test: each setting must reach its own half of the filter and its own row.
	CHECK(bodyOf("src/App.cpp", "void App::applyBrowseFilter()", "\n}")
	          .find("catalog_.setFilter({settings_.showDeprecated,settings_.showUnsupported,platform::console()});") != std::string::npos);
	CHECK(bodyOf("src/App.cpp", "void App::setShowDeprecated(", "\n}").find("settings_.showDeprecated=on;") != std::string::npos);
	CHECK(bodyOf("src/App.cpp", "void App::setShowUnsupported(", "\n}").find("settings_.showUnsupported=on;") != std::string::npos);
	const std::string rows = bodyOf("src/screens/SettingsScreen.cpp", "rows_.push_back(makeShowDeprecatedRow(", "rows_.push_back(makeHelpRow(");
	CHECK(rows.find("makeShowDeprecatedRow({[&app]{returnapp.settings().showDeprecated;},[&app](boolon){app.setShowDeprecated(on);},}));") != std::string::npos);
	CHECK(rows.find("makeShowUnsupportedRow({[&app]{returnapp.settings().showUnsupported;},[&app](boolon){app.setShowUnsupported(on);},}));") != std::string::npos);
	CHECK(bodyOf("src/screens/SettingsScreen.cpp", "if (backButton(ui)", "app.pop();").find("app.applyBrowseFilter();") != std::string::npos);
}

static void testBadFiles() {
	Dir d;
	// Garbage: defaults, and the garbage survives a real save.
	writeFileAtomic(d.ini(), "\x01\x02 garbage\nmusicOn\n");
	Settings g = Settings::load(d.path);
	CHECK(g.musicOn && g.save() && slurp(d.ini()) == "\x01\x02 garbage\nmusicOn\n");
	g.musicOn = false;
	CHECK(g.save() && slurp(d.ini()) == "version=1\n\x01\x02 garbage\nmusicOn\nmusicOn=0\n");
	// Truncated in the middle of a key.
	writeFileAtomic(d.ini(), "version=1\nmusic");
	Settings t = Settings::load(d.path);
	CHECK(t.musicOn && t.version == 1);
	// Bad values: per key, default for that key only.
	writeFileAtomic(d.ini(), "version=abc\nmusicOn=maybe\nfoo=bar\n");
	Settings b = Settings::load(d.path);
	CHECK(b.musicOn && b.version == 1);
	CHECK(b.save() && slurp(d.ini()) == "version=abc\nmusicOn=maybe\nfoo=bar\n"); // untouched
	for (const char* v : {"0", "false", "off", "no", "OFF"}) {
		writeFileAtomic(d.ini(), std::string("musicOn=") + v + "\n");
		CHECK(!Settings::load(d.path).musicOn);
	}
	for (const char* v : {"1", "true", "on", "yes"}) {
		writeFileAtomic(d.ini(), std::string("musicOn=") + v + "\n");
		CHECK(Settings::load(d.path).musicOn);
	}
	// A newer version is read best-effort and the unknown keys stay.
	writeFileAtomic(d.ini(), "version=7\nmusicOn=0\nfuture=1\n");
	Settings n = Settings::load(d.path);
	CHECK(n.version == 7 && !n.musicOn);
	n.musicOn = true;
	CHECK(n.save() && slurp(d.ini()) == "version=7\nmusicOn=1\nfuture=1\n");
	// Repeated key: the last one wins.
	writeFileAtomic(d.ini(), "musicOn=0\nmusicOn=1\n");
	CHECK(Settings::load(d.path).musicOn);
	// BOM and CRLF.
	writeFileAtomic(d.ini(), "\xEF\xBB\xBF" "musicOn=0\r\n");
	CHECK(!Settings::load(d.path).musicOn);
	// Empty file.
	writeFileAtomic(d.ini(), "");
	Settings em = Settings::load(d.path);
	CHECK(em.musicOn && em.save() && slurp(d.ini()).empty());
	// Unreadable (too big): defaults, and the file is never overwritten.
	writeFileAtomic(d.ini(), std::string(70000, 'x'));
	Settings big = Settings::load(d.path);
	big.musicOn = false;
	CHECK(big.musicOn == false && !big.save() && fs::file_size(d.ini()) == 70000);
}

static void testUnknownKeysSurvive() {
	Dir d;
	writeFileAtomic(d.ini(), "version=1\n# note\nfoo=bar\nmusicOn=1\nappsDevice=usb\n");
	Settings s = Settings::load(d.path);
	s.musicOn = false;
	CHECK(s.raw("appsDevice") == "usb" && s.raw("foo") == "bar" && !s.raw("nope"));
	CHECK(s.save() && slurp(d.ini()) == "version=1\n# note\nfoo=bar\nmusicOn=0\nappsDevice=usb\n");
	s.setRaw("appsDevice", "sd");
	CHECK(s.save() && slurp(d.ini()) == "version=1\n# note\nfoo=bar\nmusicOn=0\nappsDevice=sd\n");
}

static void testFailedWrite() {
	Dir d;
	FileOps bad;
	bad.rename = [](const char*, const char*) { return -1; };
	Settings s = Settings::load(d.path, bad);
	s.musicOn = false;
	CHECK(!s.save() && !there(d.ini()) && !there(d.ini() + ".tmp"));
	Settings t = Settings::load(d.path); // the same change, working ops
	t.musicOn = false;
	CHECK(t.save() && slurp(d.ini()) == "version=1\nmusicOn=0\n");
	// The same object retries on the next save().
	static int fails = 100;
	FileOps flaky;
	flaky.rename = [](const char* a, const char* b) { return fails-- > 0 ? -1 : ::rename(a, b); };
	Settings u = Settings::load(d.path, flaky);
	u.musicOn = true;
	CHECK(!u.save() && slurp(d.ini()) == "version=1\nmusicOn=0\n");
	fails = 0;
	CHECK(u.save() && slurp(d.ini()) == "version=1\nmusicOn=1\n");
}

static void testMigration() {
	Dir d;
	// The planted appsdevice.ini ends up in settings.ini, and the small file is gone.
	writeFileAtomic(d.legacy(), "appsDevice=usb\n");
	Settings s = Settings::load(d.path);
	CHECK(s.migratedLegacy() && s.raw("appsDevice") == "usb");
	CHECK(slurp(d.ini()) == "version=1\nappsDevice=usb\n" && !there(d.legacy()));
	CHECK(s.musicOn);
	// With an existing settings.ini the key is added and the other keys stay.
	writeFileAtomic(d.ini(), "version=1\nmusicOn=0\nfoo=bar\n");
	writeFileAtomic(d.legacy(), "# old\r\nAppsDevice = SD \r\n");
	Settings t = Settings::load(d.path);
	CHECK(t.migratedLegacy() && !t.musicOn);
	CHECK(slurp(d.ini()) == "version=1\nmusicOn=0\nfoo=bar\nappsDevice=sd\n" && !there(d.legacy()));
	// settings.ini already has the key: it wins, the old file is just removed.
	writeFileAtomic(d.ini(), "appsDevice=usb\n");
	writeFileAtomic(d.legacy(), "appsDevice=sd\n");
	Settings u = Settings::load(d.path);
	CHECK(!u.migratedLegacy() && u.raw("appsDevice") == "usb" && !there(d.legacy()) && slurp(d.ini()) == "appsDevice=usb\n");
	// A garbage old file adds nothing and goes away.
	fs::remove(d.ini());
	writeFileAtomic(d.legacy(), "appsDevice=floppy\n");
	Settings v = Settings::load(d.path);
	CHECK(!v.migratedLegacy() && !v.raw("appsDevice") && !there(d.legacy()) && !there(d.ini()));
	// A failed write keeps the old file for the next start.
	writeFileAtomic(d.legacy(), "appsDevice=usb\n");
	FileOps bad;
	bad.rename = [](const char*, const char*) { return -1; };
	Settings w = Settings::load(d.path, bad);
	CHECK(w.raw("appsDevice") == "usb" && there(d.legacy()) && !there(d.ini()));
	Settings x = Settings::load(d.path);
	CHECK(x.raw("appsDevice") == "usb" && !there(d.legacy()) && slurp(d.ini()) == "version=1\nappsDevice=usb\n");
	// Nothing to migrate: nothing is written.
	Dir e;
	Settings y = Settings::load(e.path);
	CHECK(!y.migratedLegacy() && y.save() && !there(e.ini()));
}

// A power cut between the two renames of a save leaves no settings.ini, the old one as settings.ini.bak, and maybe a .tmp.
static void testCutBetweenRenames() {
	Dir d;
	// Planted state: the .bak holds the old values; the .tmp is never trusted.
	writeFileAtomic(d.path + "/settings.ini.bak", "version=1\nmusicOn=0\nappsDevice=usb\n");
	writeFileAtomic(d.path + "/settings.ini.tmp", "version=1\nmusicOn=1\n");
	Settings s = Settings::load(d.path);
	CHECK(!s.musicOn && s.raw("appsDevice") == "usb" && !there(d.ini()));
	CHECK(s.save()); // nothing changed, but settings.ini must come back
	CHECK(slurp(d.ini()) == "version=1\nmusicOn=0\nappsDevice=usb\n" && !there(d.path + "/settings.ini.bak"));
	Settings again = Settings::load(d.path);
	CHECK(!again.musicOn && again.raw("appsDevice") == "usb");

	// A real cut: the plain rename fails, the old file is parked, then the next two renames fail (power gone).
	Dir e;
	writeFileAtomic(e.ini(), "version=1\nmusicOn=1\n");
	static int calls = 0;
	calls = 0;
	FileOps cut;
	cut.rename = [](const char* a, const char* b) { int n = ++calls; return n == 2 ? ::rename(a, b) : -1; };
	Settings w = Settings::load(e.path, cut);
	w.musicOn = false;
	CHECK(!w.save() && !there(e.ini()) && there(e.path + "/settings.ini.bak"));
	Settings r = Settings::load(e.path); // the old values come back
	CHECK(r.musicOn);
	r.musicOn = false; // and the next real change is written to settings.ini
	CHECK(r.save() && slurp(e.ini()) == "version=1\nmusicOn=0\n");

	// A .tmp alone is not trusted; with settings.ini present the .bak is ignored.
	Dir f;
	writeFileAtomic(f.path + "/settings.ini.tmp", "musicOn=0\n");
	CHECK(Settings::load(f.path).musicOn);
	writeFileAtomic(f.ini(), "musicOn=1\n");
	writeFileAtomic(f.path + "/settings.ini.bak", "musicOn=0\n");
	CHECK(Settings::load(f.path).musicOn);
}

// S3: an appsDevice in settings.ini that is not sd/usb does not block the legacy value.
static void testMigrationBadExisting() {
	Dir d;
	writeFileAtomic(d.ini(), "version=1\nappsDevice=floppy\n");
	writeFileAtomic(d.legacy(), "appsDevice=usb\n");
	Settings s = Settings::load(d.path);
	CHECK(s.migratedLegacy() && s.raw("appsDevice") == "usb" && !there(d.legacy()) && slurp(d.ini()) == "version=1\nappsDevice=usb\n");
	writeFileAtomic(d.ini(), "appsDevice=\n"); // empty counts as absent too
	writeFileAtomic(d.legacy(), "appsDevice=sd\n");
	Settings t = Settings::load(d.path);
	CHECK(t.migratedLegacy() && t.raw("appsDevice") == "sd");
	// A bad value in both: nothing is invented, the old file goes.
	writeFileAtomic(d.ini(), "appsDevice=floppy\n");
	writeFileAtomic(d.legacy(), "appsDevice=tape\n");
	Settings u = Settings::load(d.path);
	CHECK(!u.migratedLegacy() && u.raw("appsDevice") == "floppy" && !there(d.legacy()));
}

// M4 Increment 6: Reset to defaults puts every known choice back, and leaves "Show apps on" and unknown keys and comments as they were.
static void testReset() {
	Dir d;
	const std::string before = "version=1\n# mine\nmusicOn=0\nmusicVolume=3\nsfxVolume=0\nmusicTrack=music/a.ogg\nplayMode=shuffle\ncheckDownloads=0\n"
	                           "showDeprecated=0\nshowUnsupported=0\ndebugOverlay=1\nappsDevice=usb\nfuture=keep me\n";
	{ std::ofstream(d.ini(), std::ios::binary) << before; }
	Settings s = Settings::load(d.path);
	CHECK(!s.musicOn && s.musicVolume == 3 && !s.checkDownloads && s.debugOverlay);
	s.resetToDefaults();
	CHECK(s.musicOn && s.musicVolume == 10 && s.sfxVolume == 10 && s.musicTrack.empty() && s.playMode == musiclib::PlayMode::InOrder);
	CHECK(s.checkDownloads && s.showDeprecated && s.showUnsupported && !s.debugOverlay);
	CHECK(s.raw("appsDevice") == "usb" && s.raw("future") == "keep me");
	CHECK(s.save());
	const std::string after = slurp(d.ini());
	CHECK(after.find("# mine\n") != std::string::npos && after.find("appsDevice=usb\n") != std::string::npos && after.find("future=keep me\n") != std::string::npos);
	Settings t = Settings::load(d.path);
	CHECK(t.musicOn && t.musicVolume == 10 && t.sfxVolume == 10 && t.musicTrack.empty() && t.playMode == musiclib::PlayMode::InOrder);
	CHECK(t.checkDownloads && t.showDeprecated && t.showUnsupported && !t.debugOverlay && t.raw("appsDevice") == "usb");
	// With nothing to reset, nothing is written.
	Dir e;
	Settings u = Settings::load(e.path);
	u.resetToDefaults();
	CHECK(u.save() && !there(e.ini()));
}

int main() {
	testReset();
	testDebugOverlayKey();
	testTextSizeKey();
	testAudioKeys();
	testIni();
	testBool();
	testDefaultsAndNoWrite();
	testCheckDownloads();
	testCatalogKeys();
	testQueueCopiesCheckDownloads();
	testBrowseFilterIsApplied();
	testBadFiles();
	testUnknownKeysSurvive();
	testFailedWrite();
	testMigration();
	testCutBetweenRenames();
	testMigrationBadExisting();
	return checkReport("settings_test");
}
