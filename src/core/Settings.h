#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// <dataDir>/settings.ini (M4 Increment 3a): the saved choices, as a plain struct plus the Ini document it came from, so keys this
// version does not know (and comments) survive a save. Plain C++ and stdio, so the host tests link it with FileUtil.cpp and Ini.cpp.
//
// Version 1 keys: version, musicOn, musicVolume, sfxVolume, musicTrack, playMode, checkDownloads, showDeprecated, showUnsupported, debugOverlay, textSize. "appsDevice" ("Show apps on", M3) is held as raw text in the document and interpreted by
// install::AppsDeviceSetting. A later field is one typed member, one read line in load() and one write line in applyFields().
//
// WRITING: save() writes only when the text differs from what was loaded or last saved, so a launch that changes nothing writes
// nothing. It is called on every way out (App::saveSettings) and when "Show apps on" changes, never per frame.
//
// MIGRATION: M3 kept "Show apps on" in <dataDir>/appsdevice.ini. load() copies its appsDevice value into the document when
// settings.ini has none, writes settings.ini, and only then removes appsdevice.ini.
#include <optional>
#include <string>

#include "core/FileUtil.h"
#include "core/Ini.h"
#include "core/MusicLibrary.h"

class Settings {
public:
	static constexpr int kVersion = 1;

	int version = kVersion; // what the file said (or the current version when it said nothing)
	bool musicOn = true;
	int musicVolume = musiclib::kVolumeSteps; // 0..10 (M4 5); a missing key means 10
	int sfxVolume = musiclib::kVolumeSteps;   // 0..10
	std::string musicTrack;                   // the chosen track as a path under the data folder ("bgm.mp3", "music/x.ogg"); empty = none chosen
	musiclib::PlayMode playMode = musiclib::PlayMode::InOrder; // "one", "inorder" or "shuffle"
	bool checkDownloads = true; // "Check downloads" (M4 28a): compare each download's MD5 with the listing's. A missing key means on
	bool showDeprecated = true;  // "Show deprecated apps" (M4 27): off hides them from browsing
	bool showUnsupported = true; // "Show apps for other consoles" (M4 27): off hides them from browsing
	bool debugOverlay = false;    // "Debug overlay" (M4 2): the on-screen overlay. A missing key means off
	bool largeText = false;       // "Text size" (M4 9): textSize=normal or large; read once at start-up. A missing key means Normal

	// Reads <dataDir>/settings.ini (missing, garbage and bad values give defaults, logged) and runs the migration. `ops` are kept
	// for save() (tests inject failures).
	static Settings load(const std::string& dataDir, const FileOps& ops = {});

	// Writes settings.ini if anything changed since load() or the last save. True if the file is current afterwards (including
	// "nothing to write"); false if a needed write failed (the next call tries again).
	bool save();

	// "Reset to defaults" (M4 6): every known choice back to its default, in memory (the next save() writes it). "appsDevice" ("Show apps on"),
	// the version and keys this version does not know are left alone.
	void resetToDefaults();

	// Raw text of a key this module does not interpret (nullopt if absent), and a way to set one (written by the next save()).
	std::optional<std::string> raw(const std::string& key) const { return doc_.get(key); }
	void setRaw(const std::string& key, const std::string& value) { doc_.set(key, value); }

	const std::string& path() const { return path_; }
	bool migratedLegacy() const { return migrated_; }

private:
	Ini doc_;
	FileOps ops_;
	std::string path_;
	std::string saved_;     // the text the file holds (as serialized), compared against to skip a no-op write
	bool neverWrite_ = false; // the file exists but could not be read or is too big: overwriting it would lose it
	bool migrated_ = false;
	bool restore_ = false;    // loaded from settings.ini.bak (settings.ini was missing): the next save() must write settings.ini
	void applyFields(Ini& d) const;
};

// "1/0/true/false/on/off/yes/no" (any case); nullopt for anything else.
std::optional<bool> parseSettingBool(const std::string& v);
