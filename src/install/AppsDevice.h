#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// The "Show apps on" device (M3 Increment 2b): which storage device's apps OpenShop shows and installs to. Plain C++ and
// stdio only, so the host tests (install_test) link it with FileUtil.cpp and nothing else.
//
// STORAGE (M4 Increment 3a): the saved choice is the line "appsDevice=sd|usb" in settings.ini, held by core/Settings (which also
// moved M3's old <dataDir>/appsdevice.ini into it). This file reads the value from a Settings and saves through it as soon as
// the choice changes.
#include <functional>
#include <optional>
#include <string>

#include "core/Settings.h"

namespace install {

enum class Device { None, Sd, Usb };
enum class Fallback { None, UsbMissing, NoSd };

// The one place that spells the device names (moved behind Messages in Increment 8). Platform's StorageRoot::id / label are
// built from these two functions (not the other way round: this file links into the host tests without Platform), and App
// matches storage roots with deviceId().
const char* deviceLabel(Device d); // "SD card", "USB drive", "no device"
const char* deviceId(Device d);    // "sd", "usb", "none"
std::optional<Device> parseDeviceId(const std::string& s); // "sd" / "usb" only (case-insensitive, trimmed)

struct Resolution {
	Device device = Device::None;
	Fallback fallback = Fallback::None;
};
// `saved` is Sd or Usb. Mount state is read once at start-up, so the result is fixed for the session.
//   saved sd,  SD mounted            -> Sd
//   saved usb, USB mounted           -> Usb
//   saved usb, no USB, SD mounted    -> Sd, UsbMissing (the saved value is NOT changed)
//   no SD, USB mounted               -> Usb, NoSd (whatever was saved; the Wii mini)
//   neither                          -> None
Resolution resolveAppsDevice(Device saved, bool sdMounted, bool usbMounted);

// ---- storage ----------------------------------------------------------------------------------------------------------
// The saved choice from the raw text of the appsDevice key. A missing or unknown value gives Sd (logged, nothing written);
// "sd" / "usb" are matched ignoring case and blanks.
Device savedDeviceFrom(const std::optional<std::string>& value);

// ---- the setting ------------------------------------------------------------------------------------------------------
class AppsDeviceSetting {
public:
	struct Mounts {
		bool sd = false, usb = false;
		std::string sdRoot, usbRoot;
	};
	using BusyFn = std::function<bool()>;
	// Switched: now on the device and the choice is stored. SwitchedNotSaved: now on the device for this session, but the
	// save failed (the UI says "Couldn't remember this choice"); calling set() again retries the save. Refused: nothing
	// changed, `reason` says why.
	enum class SetResult { Switched, SwitchedNotSaved, Refused };

	// THREADING: set(), root() and every other member are main-thread only.

	// Takes the saved value from `store` ("appsDevice"), resolves it and logs one line. `store` must outlive this object. A change
	// is stored with `store.setRaw` and then `save` (default: store.save()); App passes its own saveSettings so the other settings
	// are written in the same file write. `devOverride` (dev option appsdevice=) forces the session
	// device if that device is mounted; it is never saved.
	using SaveFn = std::function<bool()>;
	void init(Settings& store, const Mounts& mounts, std::optional<Device> devOverride = std::nullopt, SaveFn save = {});

	Device saved() const { return saved_; }       // the stored choice (Sd or Usb)
	Device resolved() const { return resolved_; } // what is in use this session
	Fallback fallback() const { return fallback_; }
	bool overridden() const { return overridden_; }
	// Mount state read at start-up (M4 Increment 28: the Settings row offers only a device that is mounted).
	bool sdMounted() const { return mounts_.sd; }
	bool usbMounted() const { return mounts_.usb; }
	// The last switch could not be written to settings.ini (it holds for this session only); the next successful set() clears it.
	bool saveFailed() const { return persisted_ != saved_; }
	// App::saveSettings() reports each write of settings.ini here: after a successful one the stored value is whatever the store
	// holds now, so a failed switch is no longer "not remembered" once a later save (Back from Settings, exit) has written it.
	void noteSaved(bool ok) {
		if (ok && store_) persisted_ = parseDeviceId(store_->raw("appsDevice").value_or("")).value_or(Device::Sd);
	}
	// The resolved device's root, BY VALUE (set() reassigns it, so a reference would dangle). Empty for None: check
	// hasAppsDevice() and never concatenate onto an empty root ("" + "/apps/x" would be a path on the filesystem root).
	// Jobs copy the root into their JobSpec at queue time (Increments 8/9) and never re-read it later.
	std::string root() const { return root_; }
	bool hasAppsDevice() const { return resolved_ != Device::None; }
	// Bumped whenever the resolved device changes (init counts). Increment 11's scan and queued jobs remember the epoch
	// they started under and drop their result when it has moved on.
	unsigned epoch() const { return epoch_; }

	// Increment 7 plugs in `[]{ return Jobs::busy(); }` (any queued or running job). With no predicate set the setting
	// is never busy; App installs a logging placeholder at init so the wiring point is explicit.
	void setBusy(BusyFn f) { busy_ = std::move(f); }

	// Saves the choice, then switches to it (see SetResult). Refuses while busy, for an unknown device, or when the device
	// is not mounted. Choosing the device already in use and already stored changes nothing and writes nothing. A failed
	// save is logged and the switch still happens for this session. Increment 11 adds the re-scan.
	// In the UsbMissing fallback (saved usb, session on the SD card) set(Sd) overwrites the saved usb with sd: that is the
	// user's explicit choice. M4's row shows resolved(), not saved().
	// `persist` false (the dev option appsdeviceswap=1): switch for this session only, write nothing and leave saved() alone.
	SetResult set(Device dev, std::string* reason = nullptr, bool persist = true);

private:
	Settings* store_ = nullptr;
	SaveFn save_;
	Mounts mounts_;
	BusyFn busy_;
	Device saved_ = Device::Sd, resolved_ = Device::None;
	Device persisted_ = Device::Sd; // what the store holds on disk (Sd when missing or garbage); differs from saved_ after a failed save
	unsigned epoch_ = 0;
	Fallback fallback_ = Fallback::None;
	bool overridden_ = false;
	std::string root_;
	void apply(Device d);
};

} // namespace install
