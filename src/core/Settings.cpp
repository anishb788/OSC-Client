// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Settings.h"

#include <cstdio>
#include <cstdlib>

#include "core/Log.h"

namespace {
constexpr size_t kMaxBytes = 64 * 1024;

std::optional<bool> readBool(const Ini& d, const char* key, bool def) {
	auto v = d.get(key);
	if (!v) return std::nullopt;
	auto b = parseSettingBool(*v);
	if (!b) LOG("Settings: %s=%s is not a valid on/off value, using the default (%s)", key, v->c_str(), def ? "on" : "off");
	return b;
}

// A volume step: a whole number from 0 to 10.
std::optional<int> readStep(const Ini& d, const char* key) {
	auto v = d.get(key);
	if (!v) return std::nullopt;
	const std::string t = ini::trim(*v);
	if (!t.empty() && t.size() <= 2 && t.find_first_not_of("0123456789") == std::string::npos) {
		const int n = std::atoi(t.c_str());
		if (n <= musiclib::kVolumeSteps) return n;
	}
	LOG("Settings: %s=%s is not a volume from 0 to %d, using the default (%d)", key, v->c_str(), musiclib::kVolumeSteps, musiclib::kVolumeSteps);
	return std::nullopt;
}

std::optional<musiclib::PlayMode> readPlayMode(const Ini& d) {
	auto v = d.get("playMode");
	if (!v) return std::nullopt;
	auto m = musiclib::parsePlayMode(*v);
	if (!m) LOG("Settings: playMode=%s is not one, inorder or shuffle, using the default (inorder)", v->c_str());
	return m;
}

// textSize: "normal" or "large" in any case; true = large.
std::optional<bool> readTextSize(const Ini& d) {
	auto v = d.get("textSize");
	if (!v) return std::nullopt;
	const std::string t = ini::lower(ini::trim(*v));
	if (t == "large") return true;
	if (t == "normal") return false;
	LOG("Settings: textSize=%s is not normal or large, using the default (normal)", v->c_str());
	return std::nullopt;
}

// "sd" or "usb" in any case, as the lower-case text to store; empty if it is neither.
std::string deviceOf(const Ini& d) {
	auto v = d.get("appsDevice");
	if (!v) return "";
	std::string t = ini::lower(ini::trim(*v));
	return t == "sd" || t == "usb" ? t : "";
}
std::string legacyDevice(const std::string& text) { return deviceOf(Ini::parse(text)); }
} // namespace

std::optional<bool> parseSettingBool(const std::string& v) {
	const std::string t = ini::lower(ini::trim(v));
	if (t == "1" || t == "true" || t == "on" || t == "yes") return true;
	if (t == "0" || t == "false" || t == "off" || t == "no") return false;
	return std::nullopt;
}

Settings Settings::load(const std::string& dataDir, const FileOps& ops) {
	Settings s;
	s.ops_ = ops;
	s.path_ = dataDir + "/settings.ini";
	std::string text;
	ReadStatus st = ops.read ? ops.read(s.path_.c_str(), text, kMaxBytes) : readFileCapped(s.path_, text, kMaxBytes);
	if (st == ReadStatus::Missing) {
		// A cut between the two renames of a save leaves no settings.ini but the old one as settings.ini.bak. A leftover .tmp is never trusted.
		const std::string bak = s.path_ + ".bak";
		const ReadStatus bs = ops.read ? ops.read(bak.c_str(), text, kMaxBytes) : readFileCapped(bak, text, kMaxBytes);
		if (bs == ReadStatus::Ok) {
			LOG("Settings: %s is missing; loaded the backup %s (the next save restores settings.ini)", s.path_.c_str(), bak.c_str());
			st = ReadStatus::Ok;
			s.restore_ = true;
		} else {
			text.clear();
		}
	}
	if (st == ReadStatus::Missing) {
		LOG("Settings: %s not found, using the defaults (nothing written)", s.path_.c_str());
	} else if (st != ReadStatus::Ok) {
		LOG("Settings: %s %s, using the defaults and leaving the file alone", s.path_.c_str(), st == ReadStatus::TooLarge ? "is too big" : "could not be read");
		s.neverWrite_ = true;
	} else {
		s.doc_ = Ini::parse(text);
		if (s.doc_.ignoredLines()) LOG("Settings: ignored %zu line(s) without a key=value in %s", s.doc_.ignoredLines(), s.path_.c_str());
		if (auto v = s.doc_.get("version")) {
			char* end = nullptr;
			long n = std::strtol(v->c_str(), &end, 10);
			if (v->empty() || *end != '\0' || n < 1 || n > 1000000) LOG("Settings: version=%s is not a version number, reading it as version %d", v->c_str(), kVersion);
			else if (n > kVersion) {
				LOG("Settings: the file is version %ld, newer than this app (%d); reading what is known and keeping the rest", n, kVersion);
				s.version = (int)n;
			} else s.version = (int)n;
		}
		if (auto b = readBool(s.doc_, "musicOn", true)) s.musicOn = *b;
		if (auto n = readStep(s.doc_, "musicVolume")) s.musicVolume = *n;
		if (auto n = readStep(s.doc_, "sfxVolume")) s.sfxVolume = *n;
		s.musicTrack = s.doc_.get("musicTrack").value_or("");
		if (auto m = readPlayMode(s.doc_)) s.playMode = *m;
		if (auto b = readBool(s.doc_, "checkDownloads", true)) s.checkDownloads = *b;
		if (auto b = readBool(s.doc_, "showDeprecated", true)) s.showDeprecated = *b;
		if (auto b = readBool(s.doc_, "showUnsupported", true)) s.showUnsupported = *b;
		if (auto b = readBool(s.doc_, "debugOverlay", false)) s.debugOverlay = *b;
		if (auto b = readTextSize(s.doc_)) s.largeText = *b;
		LOG("Settings: loaded %s (version %d, musicOn=%s, checkDownloads=%s, showDeprecated=%s, showUnsupported=%s, debugOverlay=%s)", s.path_.c_str(), s.version, s.musicOn ? "on" : "off",
		    s.checkDownloads ? "on" : "off", s.showDeprecated ? "on" : "off", s.showUnsupported ? "on" : "off", s.debugOverlay ? "on" : "off");
		LOG("Settings: musicVolume=%d, sfxVolume=%d, playMode=%s, musicTrack=%s, textSize=%s", s.musicVolume, s.sfxVolume, musiclib::playModeName(s.playMode),
		    s.musicTrack.empty() ? "(none)" : s.musicTrack.c_str(), s.largeText ? "large" : "normal");
	}
	s.saved_ = s.doc_.serialize();

	// The M3 file. Its value is copied only when settings.ini has none; the file goes away only after settings.ini holds it.
	const std::string legacy = dataDir + "/appsdevice.ini";
	std::string ltext;
	const ReadStatus ls = ops.read ? ops.read(legacy.c_str(), ltext, 4096) : readFileCapped(legacy, ltext, 4096);
	if (ls == ReadStatus::Ok || ls == ReadStatus::TooLarge) {
		const std::string dev = ls == ReadStatus::Ok ? legacyDevice(ltext) : "";
		const bool have = !deviceOf(s.doc_).empty(); // an appsDevice that is not sd/usb counts as absent
		if (have || dev.empty()) {
			LOG("Settings: %s %s; removing it", legacy.c_str(), have ? "is not needed (settings.ini has appsDevice)" : "holds no usable appsDevice");
		} else {
			s.doc_.set("appsDevice", dev);
			LOG("Settings: moved appsDevice=%s from %s into settings.ini", dev.c_str(), legacy.c_str());
			s.migrated_ = true;
		}
		bool removable = true;
		if (s.migrated_) removable = s.save(); // settings.ini is current before the old file goes
		if (removable) {
			if ((ops.remove ? ops.remove(legacy.c_str()) : std::remove(legacy.c_str())) != 0) LOG("Settings: could not remove %s", legacy.c_str());
		} else {
			LOG("Settings: could not write settings.ini; keeping %s for the next start", legacy.c_str());
		}
	}
	return s;
}

void Settings::resetToDefaults() {
	const Settings d;
	musicOn = d.musicOn;
	musicVolume = d.musicVolume;
	sfxVolume = d.sfxVolume;
	musicTrack = d.musicTrack;
	playMode = d.playMode;
	checkDownloads = d.checkDownloads;
	showDeprecated = d.showDeprecated;
	showUnsupported = d.showUnsupported;
	debugOverlay = d.debugOverlay;
	largeText = d.largeText;
}

void Settings::applyFields(Ini& d) const {
	// A switch is written when it differs from what the file says (or the default when the file has no such key), so the spelling a user
	// typed stays and an untouched launch writes nothing.
	auto write = [&d](const char* key, bool value, bool def = true) {
		if (readBool(d, key, def).value_or(def) != value) d.set(key, value ? "1" : "0");
	};
	write("musicOn", musicOn);
	write("checkDownloads", checkDownloads);
	write("showDeprecated", showDeprecated);
	write("showUnsupported", showUnsupported);
	write("debugOverlay", debugOverlay, false);
	if (readTextSize(d).value_or(false) != largeText) d.set("textSize", largeText ? "large" : "normal");
	// The music keys follow the same rule.
	auto writeStep = [&d](const char* key, int value) {
		if (readStep(d, key).value_or(musiclib::kVolumeSteps) != value) d.set(key, std::to_string(value));
	};
	writeStep("musicVolume", musicVolume);
	writeStep("sfxVolume", sfxVolume);
	if (d.get("musicTrack").value_or("") != musicTrack) d.set("musicTrack", musicTrack);
	if (readPlayMode(d).value_or(musiclib::PlayMode::InOrder) != playMode) d.set("playMode", musiclib::playModeName(playMode));
}

bool Settings::save() {
	if (neverWrite_) {
		LOG("Settings: not saving; %s could not be read at start-up", path_.c_str());
		return false;
	}
	Ini next = doc_;
	applyFields(next);
	std::string text = next.serialize();
	if (text == saved_ && !restore_) {
		doc_ = next;
		return true; // nothing changed since the file was read or written
	}
	// A real change: make sure the file names its version (first line).
	auto v = next.get("version");
	if (!v || v->empty()) next.setFirst("version", std::to_string(kVersion));
	text = next.serialize();
	if (!writeFileAtomic(path_, text, ops_, false, true)) {
		LOG("Settings: ERROR writing %s", path_.c_str());
		doc_ = next; // keep the change in memory so the next save writes it
		return false;
	}
	doc_ = next;
	saved_ = text;
	if (restore_) {
		restore_ = false;
		const std::string bak = path_ + ".bak";
		if (ops_.remove) ops_.remove(bak.c_str()); else std::remove(bak.c_str()); // the stale backup has done its job
	}
	LOG("Settings: saved %s", path_.c_str());
	return true;
}
