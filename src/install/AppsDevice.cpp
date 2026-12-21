// SPDX-License-Identifier: GPL-3.0-or-later
#include "install/AppsDevice.h"

#include <cctype>

#include "core/Log.h"

namespace install {

namespace {
std::string trimLower(const std::string& s) { return ini::lower(ini::trim(s)); }
} // namespace

const char* deviceLabel(Device d) { return d == Device::Sd ? "SD card" : d == Device::Usb ? "USB drive" : "no device"; }
const char* deviceId(Device d) { return d == Device::Sd ? "sd" : d == Device::Usb ? "usb" : "none"; }

std::optional<Device> parseDeviceId(const std::string& s) {
	std::string t = trimLower(s);
	if (t == "sd") return Device::Sd;
	if (t == "usb") return Device::Usb;
	return std::nullopt;
}

Resolution resolveAppsDevice(Device saved, bool sd, bool usb) {
	if (saved == Device::Usb) {
		if (usb) return {Device::Usb, Fallback::None};
		if (sd) return {Device::Sd, Fallback::UsbMissing};
		return {Device::None, Fallback::None};
	}
	if (sd) return {Device::Sd, Fallback::None};
	if (usb) return {Device::Usb, Fallback::NoSd};
	return {Device::None, Fallback::None};
}

Device savedDeviceFrom(const std::optional<std::string>& value) {
	auto d = value ? parseDeviceId(*value) : std::nullopt;
	if (!d) {
		LOG("Apps device storage: %s, using sd (nothing written)",
		    value ? ("settings.ini has the unknown value '" + trimLower(*value) + "'").c_str() : "settings.ini has no appsDevice line");
		return Device::Sd;
	}
	LOG("Apps device storage: loaded appsDevice=%s from settings.ini", deviceId(*d));
	return *d;
}

void AppsDeviceSetting::apply(Device d) {
	if (d != resolved_) ++epoch_;
	resolved_ = d;
	root_ = d == Device::Sd ? mounts_.sdRoot : d == Device::Usb ? mounts_.usbRoot : std::string();
}

void AppsDeviceSetting::init(Settings& store, const Mounts& mounts, std::optional<Device> devOverride, SaveFn save) {
	store_ = &store;
	save_ = std::move(save);
	mounts_ = mounts;
	saved_ = persisted_ = savedDeviceFrom(store.raw("appsDevice"));
	Resolution r = resolveAppsDevice(saved_, mounts.sd, mounts.usb);
	overridden_ = false;
	std::string note;
	if (devOverride && (*devOverride == Device::Sd || *devOverride == Device::Usb)) {
		bool mounted = *devOverride == Device::Sd ? mounts.sd : mounts.usb;
		if (mounted) {
			r = {*devOverride, Fallback::None};
			overridden_ = true;
			note = std::string("; dev override ") + deviceId(*devOverride) + ", never saved";
		} else {
			note = std::string("; dev override ") + deviceId(*devOverride) + " ignored, " +
			       (*devOverride == Device::Sd ? "no SD card" : "no USB drive") + " mounted";
		}
	}
	fallback_ = r.fallback;
	apply(r.device);
	std::string why;
	if (r.fallback == Fallback::UsbMissing) why = "; no USB drive at start-up, using the SD card for this session";
	else if (r.fallback == Fallback::NoSd) why = "; no SD card at start-up, using the USB drive";
	else if (r.device == Device::None) why = "; no SD card or USB drive found";
	LOG("Apps device: %s (saved: %s%s%s) root=%s", deviceLabel(resolved_), deviceId(saved_), why.c_str(), note.c_str(),
	    root_.empty() ? "(none)" : root_.c_str());
}

AppsDeviceSetting::SetResult AppsDeviceSetting::set(Device dev, std::string* reason, bool persist) {
	auto refuse = [&](const char* why) {
		if (reason) *reason = why;
		LOG("Apps device: switch to %s refused: %s", deviceLabel(dev), why);
		return SetResult::Refused;
	};
	if (dev != Device::Sd && dev != Device::Usb) return refuse("Unknown device");
	if (busy_ && busy_()) return refuse("Finish or cancel downloads first");
	if (!(dev == Device::Sd ? mounts_.sd : mounts_.usb)) return refuse(dev == Device::Sd ? "No SD card found" : "No USB drive found");
	if (!persist) {
		if (dev == resolved_) return SetResult::Switched;
		overridden_ = true; // a session-only switch, like the appsdevice= dev option
		apply(dev);
		LOG("Apps device: switched to %s for this session only (not saved) root=%s", deviceLabel(resolved_), root_.c_str());
		return SetResult::Switched;
	}
	if (dev == resolved_ && dev == saved_ && dev == persisted_) {
		LOG("Apps device: already %s (nothing to do)", deviceLabel(dev));
		return SetResult::Switched;
	}
	bool saved = false;
	if (store_) {
		store_->setRaw("appsDevice", deviceId(dev));
		saved = save_ ? save_() : store_->save();
	}
	if (saved) persisted_ = dev;
	else LOG("Apps device: could not save the choice; using the %s for this session only", deviceLabel(dev));
	saved_ = dev;
	fallback_ = Fallback::None;
	overridden_ = false;
	apply(dev);
	LOG("Apps device: switched to %s (saved: %s%s) root=%s", deviceLabel(resolved_), deviceId(saved_),
	    saved ? "" : ", NOT stored", root_.c_str());
	return saved ? SetResult::Switched : SetResult::SwitchedNotSaved;
}

} // namespace install
