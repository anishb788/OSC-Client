#include "core/DevOptions.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
// "yes", "no" or a comma list of them ("yes,no": the 1st Replace question gets yes, the 2nd no; the last one answers every question after it). Anything else = "" (off).
std::string cleanReplaceAnswer(const std::string& v) {
	size_t at = 0;
	for (;;) {
		const size_t c = v.find(',', at);
		const std::string t = v.substr(at, c == std::string::npos ? c : c - at);
		if (t != "yes" && t != "no") return std::string();
		if (c == std::string::npos) return v;
		at = c + 1;
	}
}

std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

bool truthy(const std::string& v) {
	return !v.empty() && v != "0" && v != "false" && v != "no" && v != "off";
}

// The API base without trailing slashes ("<base>/information" is requested).
std::string cleanApiBase(std::string v) {
	while (!v.empty() && v.back() == '/') v.pop_back();
	return v;
}

// A non-negative integer, or -1 (use the default) for anything else.
int parseNonNegative(const std::string& v) {
	if (v.empty() || v.size() > 7) return -1;
	int n = 0;
	for (char c : v) {
		if (c < '0' || c > '9') return -1;
		n = n * 10 + (c - '0');
	}
	return n;
}

// An exit trigger delay in ms (Increment 16): -1 (off) for anything that is not a number, capped at an hour.
int parseTrigger(const std::string& v) {
	const int n = parseNonNegative(v);
	return n < 0 ? -1 : std::min(n, 3600000);
}

// exitcancel=<at>,<hold>: two delays as parseTrigger takes them; anything else leaves both off.
void parseExitCancel(const std::string& v, DevOptions& o) {
	const size_t comma = v.find(',');
	const int at = comma == std::string::npos ? -1 : parseTrigger(v.substr(0, comma));
	const int hold = comma == std::string::npos ? -1 : parseTrigger(v.substr(comma + 1));
	o.exitCancelAtMs = at >= 0 && hold >= 0 ? at : -1;
	o.exitCancelHoldMs = at >= 0 && hold >= 0 ? hold : 0;
}

// tilt=<degrees>: a finite number, -360..360; anything else leaves it off.
void parseTilt(const std::string& v, DevOptions& o) {
	char* end = nullptr;
	const float deg = std::strtof(v.c_str(), &end);
	o.tiltSet = !v.empty() && end == v.c_str() + v.size() && std::isfinite(deg) && std::fabs(deg) <= 360.0f;
	o.tiltDeg = o.tiltSet ? deg : 0.0f;
}

// The condition the exit triggers wait for: "" (the main loop start) for anything unknown.
std::string parseTriggerAt(const std::string& v) {
	for (const char* ok : {"job", "download", "extract", "commit", "question", "delete"})
		if (v == ok) return v;
	return {};
}

// SDL_mixer's buffer size in sample frames: 256 .. 8192 in powers of two, 0 (the default) for anything else.
int parseAudioBuf(const std::string& v) {
	const int n = parseNonNegative(v);
	return n >= 256 && n <= 8192 && (n & (n - 1)) == 0 ? n : 0;
}

// exitwatch: "2" = write at every tick, any other truthy value = 1 (write only while stuck), else off.
int parseExitWatch(const std::string& v) { return v == "2" ? 2 : (truthy(v) ? 1 : 0); }

// Plain stdio and getenv (no SDL or platform layer) so the host tests can link this file on its own.
bool readSmallFile(const std::string& path, std::string& out) {
	std::FILE* f = std::fopen(path.c_str(), "rb");
	if (!f) return false;
	char buf[512];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && out.size() < 4096) out.append(buf, n);
	std::fclose(f);
	return true;
}
} // namespace

void DevOptions::parseFail(const std::string& val, DevOptions& o) {
	o.failStartup = o.failRefresh = false;
	if (val == "refresh") o.failRefresh = true;
	else if (val == "both") o.failStartup = o.failRefresh = true;
	else if (val == "none") return;
	else o.failStartup = truthy(val); // "startup", "1" and any other truthy value
}

void DevOptions::parseFile(const std::string& text, DevOptions& o) {
	size_t pos = 0;
	while (pos <= text.size()) {
		size_t end = text.find('\n', pos);
		if (end == std::string::npos) end = text.size();
		std::string line = trim(text.substr(pos, end - pos));
		pos = end + 1;
		if (line.empty() || line[0] == '#') continue;
		size_t eq = line.find('=');
		if (eq == std::string::npos) { o.screen = line; continue; } // bare screen name
		std::string key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
		if (key == "screen") o.screen = val;
		else if (key == "mock") o.mock = truthy(val);
		else if (key == "offline") o.offline = truthy(val);
		else if (key == "refresh") o.refresh = truthy(val);
		else if (key == "fail") parseFail(val, o);
		else if (key == "mockdelay") o.mockDelayMs = parseNonNegative(val);
		else if (key == "mockdrop") o.mockDrop = trim(val);
		else if (key == "mockbump") o.mockBump = trim(val);
		else if (key == "ratelimit") o.rateLimitSec = parseNonNegative(val);
		else if (key == "cachettl") o.cacheTtlSec = parseNonNegative(val);
		else if (key == "autorefresh") o.autoRefreshMs = parseNonNegative(val);
		else if (key == "autorefreshany") o.autoRefreshAny = truthy(val);
		else if (key == "api") o.apiBase = cleanApiBase(val);
		else if (key == "icons") o.iconBase = cleanApiBase(val);
		else if (key == "topbar") o.topbarAll = val == "all";
		else if (key == "testtext") o.testText = val;
		else if (key == "lang") o.lang = val;
		else if (key == "animdemo") o.animDemo = truthy(val);
		else if (key == "batteries") o.batteries = val;
		else if (key == "sfxdemo") o.sfxDemo = truthy(val);
		else if (key == "perf") o.perf = truthy(val);
		else if (key == "heapprobe") o.heapProbe = truthy(val);
		else if (key == "stackprobe") o.stackProbe = truthy(val);
		else if (key == "commitprobe") o.commitProbe = val;
		else if (key == "commitprobe_files") o.commitProbeFiles = parseNonNegative(val);
		else if (key == "commitprobe_stack") o.commitProbeStackKb = parseNonNegative(val);
		else if (key == "claimprobe") o.claimProbe = truthy(val);
		else if (key == "nettest") o.nettest = val;
		else if (key == "nettestbg") o.nettestBg = val;
		else if (key == "nettestquit") o.nettestQuit = truthy(val);
		else if (key == "appsdevice") o.appsDevice = val;
		else if (key == "appsdeviceswap") o.appsDeviceSwap = truthy(val);
		else if (key == "console") o.console = val;
		else if (key == "devjobs") o.devJobs = std::clamp(parseNonNegative(val), 0, kMaxDevJobs);
		else if (key == "devjobms") o.devJobMs = parseNonNegative(val);
		else if (key == "devjobfail") o.devJobFail = truthy(val);
		else if (key == "devjobfailfirst") o.devJobFailFirst = truthy(val);
		else if (key == "devjobask") o.devJobAsk = truthy(val);
		else if (key == "replaceanswer") o.replaceAnswer = cleanReplaceAnswer(val);
		else if (key == "devjobcommit") o.devJobCommit = truthy(val);
		else if (key == "devjobslug") o.devJobSlug = val;
		else if (key == "devjobfailkind") o.devJobFailKind = val;
		else if (key == "devtoast") o.devToast = val;
		else if (key == "install") o.installSlug = val;
		else if (key == "tilt") parseTilt(val, o);
		else if (key == "badmd5") o.testBadMd5 = truthy(val);
		else if (key == "undeclared") o.undeclared = val;
		else if (key == "stalemd5") o.staleMd5 = val;
		else if (key == "delete") o.deleteSlug = val;
		else if (key == "updateall") o.updateAll = truthy(val);
		else if (key == "deletestepms") o.deleteStepMs = std::clamp(parseNonNegative(val), 0, 60000);
		else if (key == "deleteabort") o.deleteAbortAfter = std::clamp(parseNonNegative(val), 0, 100000);
		else if (key == "quitafter") o.quitAfterMs = parseTrigger(val);
		else if (key == "closeafter") o.closeAfterMs = parseTrigger(val);
		else if (key == "resetafter") o.resetAfterMs = parseTrigger(val);
		else if (key == "poweroffafter") o.powerOffAfterMs = parseTrigger(val);
		else if (key == "exitcancel") parseExitCancel(val, o);
		else if (key == "triggerat") o.triggerAt = parseTriggerAt(val);
		else if (key == "commitdelayms") o.commitDelayMs = std::clamp(parseNonNegative(val), 0, 120000);
		else if (key == "commitwaitms") o.commitWaitMs = std::clamp(parseNonNegative(val), 0, 120000);
		else if (key == "stepms") o.stepMs = std::clamp(parseNonNegative(val), 0, 1000);
		else if (key == "audiobuf") o.audioBuf = parseAudioBuf(val);
		else if (key == "musicram") o.musicRam = truthy(val);
		else if (key == "musicdemo") o.musicDemo = val;
		else if (key == "bgmpath") o.bgmPath = val;
		else if (key == "logpath") o.logPath = val;
		else if (key == "logmem") o.logMem = truthy(val);
		else if (key == "exitwatch") o.exitWatch = parseExitWatch(val);
		else if (key == "exittest") o.exitTest = truthy(val);
		else if (key == "exitprobehold") o.exitProbeHold = std::clamp(parseNonNegative(val), 0, 60000);
	}
}

DevOptions DevOptions::load(const std::string& dataDir) {
	DevOptions o;
	std::string text;
	if (readSmallFile(dataDir + "/devstart", text)) parseFile(text, o);
	if (const char* v = std::getenv("OPENSHOP_START"); v && *v) o.screen = v;
	if (const char* v = std::getenv("OPENSHOP_MOCK"); v && *v) o.mock = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_OFFLINE"); v && *v) o.offline = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_REFRESH"); v && *v) o.refresh = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_FAIL"); v && *v) parseFail(v, o);
	if (const char* v = std::getenv("OPENSHOP_MOCKDELAY"); v && *v) o.mockDelayMs = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_MOCKDROP"); v && *v) o.mockDrop = trim(v);
	if (const char* v = std::getenv("OPENSHOP_MOCKBUMP"); v && *v) o.mockBump = trim(v);
	if (const char* v = std::getenv("OPENSHOP_RATELIMIT"); v && *v) o.rateLimitSec = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_CACHETTL"); v && *v) o.cacheTtlSec = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_AUTOREFRESH"); v && *v) o.autoRefreshMs = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_AUTOREFRESHANY"); v && *v) o.autoRefreshAny = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_API"); v && *v) o.apiBase = cleanApiBase(v);
	if (const char* v = std::getenv("OPENSHOP_ICONS"); v && *v) o.iconBase = cleanApiBase(v);
	if (const char* v = std::getenv("OPENSHOP_TOPBAR"); v && *v) o.topbarAll = std::string(v) == "all";
	if (const char* v = std::getenv("OPENSHOP_TEST_TEXT"); v && *v) o.testText = trim(v);
	if (const char* v = std::getenv("OPENSHOP_ANIM_DEMO"); v && *v) o.animDemo = truthy(trim(v));
	if (const char* v = std::getenv("OPENSHOP_BATTERIES"); v && *v) o.batteries = trim(v);
	if (const char* v = std::getenv("OPENSHOP_SFXDEMO"); v && *v) o.sfxDemo = truthy(trim(v));
	if (const char* v = std::getenv("OPENSHOP_PERF"); v && *v) o.perf = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_HEAPPROBE"); v && *v) o.heapProbe = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_STACKPROBE"); v && *v) o.stackProbe = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_COMMITPROBE"); v && *v) o.commitProbe = trim(v);
	if (const char* v = std::getenv("OPENSHOP_COMMITPROBE_FILES"); v && *v) o.commitProbeFiles = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_COMMITPROBE_STACK"); v && *v) o.commitProbeStackKb = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_CLAIMPROBE"); v && *v) o.claimProbe = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_NETTEST"); v && *v) o.nettest = v;
	if (const char* v = std::getenv("OPENSHOP_NETTESTBG"); v && *v) o.nettestBg = v;
	if (const char* v = std::getenv("OPENSHOP_NETTESTQUIT"); v && *v) o.nettestQuit = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_APPS_DEVICE"); v && *v) o.appsDevice = trim(v);
	if (const char* v = std::getenv("OPENSHOP_APPS_DEVICE_SWAP"); v && *v) o.appsDeviceSwap = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_CONSOLE"); v && *v) o.console = trim(v);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBS"); v && *v) o.devJobs = std::clamp(parseNonNegative(v), 0, kMaxDevJobs);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBMS"); v && *v) o.devJobMs = parseNonNegative(v);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBFAIL"); v && *v) o.devJobFail = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBFAILFIRST"); v && *v) o.devJobFailFirst = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBASK"); v && *v) o.devJobAsk = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_REPLACE_ANSWER"); v && *v) o.replaceAnswer = cleanReplaceAnswer(trim(v));
	if (const char* v = std::getenv("OPENSHOP_DEVJOBCOMMIT"); v && *v) o.devJobCommit = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBSLUG"); v && *v) o.devJobSlug = trim(v);
	if (const char* v = std::getenv("OPENSHOP_DEVJOBFAILKIND"); v && *v) o.devJobFailKind = trim(v);
	if (const char* v = std::getenv("OPENSHOP_DEVTOAST"); v && *v) o.devToast = trim(v);
	if (const char* v = std::getenv("OPENSHOP_DEV_INSTALL"); v && *v) o.installSlug = trim(v);
	if (const char* v = std::getenv("OPENSHOP_TILT"); v && *v) parseTilt(trim(v), o);
	if (const char* v = std::getenv("OPENSHOP_TEST_BAD_MD5"); v && *v) o.testBadMd5 = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_UNDECLARED"); v && *v) o.undeclared = trim(v);
	if (const char* v = std::getenv("OPENSHOP_STALEMD5"); v && *v) o.staleMd5 = trim(v);
	if (const char* v = std::getenv("OPENSHOP_DEV_DELETE"); v && *v) o.deleteSlug = trim(v);
	if (const char* v = std::getenv("OPENSHOP_DEV_UPDATEALL"); v && *v) o.updateAll = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_DELETE_STEP_MS"); v && *v) o.deleteStepMs = std::clamp(parseNonNegative(v), 0, 60000);
	if (const char* v = std::getenv("OPENSHOP_DELETE_ABORT"); v && *v) o.deleteAbortAfter = std::clamp(parseNonNegative(v), 0, 100000);
	if (const char* v = std::getenv("OPENSHOP_QUIT_AFTER"); v && *v) o.quitAfterMs = parseTrigger(v);
	if (const char* v = std::getenv("OPENSHOP_CLOSE_AFTER"); v && *v) o.closeAfterMs = parseTrigger(v);
	if (const char* v = std::getenv("OPENSHOP_RESET_AFTER"); v && *v) o.resetAfterMs = parseTrigger(v);
	if (const char* v = std::getenv("OPENSHOP_POWEROFF_AFTER"); v && *v) o.powerOffAfterMs = parseTrigger(v);
	if (const char* v = std::getenv("OPENSHOP_TRIGGER_AT"); v && *v) o.triggerAt = parseTriggerAt(v);
	if (const char* v = std::getenv("OPENSHOP_COMMIT_DELAY_MS"); v && *v) o.commitDelayMs = std::clamp(parseNonNegative(v), 0, 120000);
	if (const char* v = std::getenv("OPENSHOP_COMMIT_WAIT_MS"); v && *v) o.commitWaitMs = std::clamp(parseNonNegative(v), 0, 120000);
	if (const char* v = std::getenv("OPENSHOP_STEP_MS"); v && *v) o.stepMs = std::clamp(parseNonNegative(v), 0, 1000);
	if (const char* v = std::getenv("OPENSHOP_AUDIO_BUF"); v && *v) o.audioBuf = parseAudioBuf(v);
	if (const char* v = std::getenv("OPENSHOP_MUSIC_RAM"); v && *v) o.musicRam = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_MUSIC_DEMO"); v && *v) o.musicDemo = trim(v);
	if (const char* v = std::getenv("OPENSHOP_BGM_PATH"); v && *v) o.bgmPath = trim(v);
	if (const char* v = std::getenv("OPENSHOP_LOG_PATH"); v && *v) o.logPath = trim(v);
	if (const char* v = std::getenv("OPENSHOP_LOG_MEM"); v && *v) o.logMem = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_EXIT_WATCH"); v && *v) o.exitWatch = parseExitWatch(v);
	if (const char* v = std::getenv("OPENSHOP_EXIT_TEST"); v && *v) o.exitTest = truthy(v);
	if (const char* v = std::getenv("OPENSHOP_EXIT_PROBE_HOLD"); v && *v) o.exitProbeHold = std::clamp(parseNonNegative(v), 0, 60000);
	return o;
}

std::string DevOptions::describe() const {
	const char* failText = failStartup && failRefresh ? "both" : failStartup ? "startup" : failRefresh ? "refresh" : "none";
	return "screen=" + (screen.empty() ? std::string("(none)") : screen) + " mock=" + (mock ? "1" : "0") +
	       " offline=" + (offline ? "1" : "0") + " refresh=" + (refresh ? "1" : "0") + " fail=" + failText +
	       " topbar=" + (topbarAll ? "all" : "default") + " mockdelay=" + std::to_string(mockDelayMs) +
	       (mockDrop.empty() ? std::string() : " mockdrop=" + mockDrop) + (mockBump.empty() ? std::string() : " mockbump=" + mockBump) + " ratelimit=" + std::to_string(rateLimitSec) + " perf=" + (perf ? "1" : "0") +
	       (cacheTtlSec < 0 ? std::string() : " cachettl=" + std::to_string(cacheTtlSec)) +
	       (apiBase.empty() ? std::string() : " api=" + apiBase) +
	       (iconBase.empty() ? std::string() : " icons=" + iconBase) +
	       (autoRefreshMs < 0 ? std::string() : " autorefresh=" + std::to_string(autoRefreshMs) + (autoRefreshAny ? " autorefreshany=1" : "")) +
	       (heapProbe ? std::string(" heapprobe=1") : std::string()) + (stackProbe ? std::string(" stackprobe=1") : std::string()) +
	       (commitProbe.empty() ? std::string() : " commitprobe=" + commitProbe) +
	       (commitProbeFiles < 0 ? std::string() : " commitprobe_files=" + std::to_string(commitProbeFiles)) +
	       (commitProbeStackKb < 0 ? std::string() : " commitprobe_stack=" + std::to_string(commitProbeStackKb)) +
	       (claimProbe ? std::string(" claimprobe=1") : std::string()) +
	       (appsDevice.empty() ? std::string() : " appsdevice=" + appsDevice) + (appsDeviceSwap ? std::string(" appsdeviceswap=1") : std::string()) +
	       (console.empty() ? std::string() : " console=" + console) +
	       (devJobs > 0 ? " devjobs=" + std::to_string(devJobs) + (devJobMs >= 0 ? " devjobms=" + std::to_string(devJobMs) : std::string()) +
	                          (devJobFail ? " devjobfail=1" : "") + (devJobFailFirst ? " devjobfailfirst=1" : "") + (devJobAsk ? " devjobask=1" : "") + (devJobCommit ? " devjobcommit=1" : "") +
	                          (devJobSlug.empty() ? "" : " devjobslug=" + devJobSlug) +
	                          (devJobFailKind.empty() ? "" : " devjobfailkind=" + devJobFailKind)
	                    : std::string()) +
	       (replaceAnswer.empty() ? std::string() : " replaceanswer=" + replaceAnswer) +
	       (devToast.empty() ? std::string() : " devtoast=" + devToast) +
	       (testText.empty() ? std::string() : " testtext=" + testText) + (lang.empty() ? std::string() : " lang=" + lang) + (animDemo ? " animdemo=1" : "") + (batteries.empty() ? std::string() : " batteries=" + batteries) + (sfxDemo ? " sfxdemo=1" : "") +
	       (tiltSet ? " tilt=" + std::to_string((int)std::lround(tiltDeg)) : std::string()) +
	       (installSlug.empty() ? std::string() : " install=" + installSlug) + (testBadMd5 ? " badmd5=1" : "") +
	       (undeclared.empty() ? std::string() : " undeclared=" + undeclared) + (staleMd5.empty() ? std::string() : " stalemd5=" + staleMd5) + (deleteSlug.empty() ? std::string() : " delete=" + deleteSlug) + (updateAll ? " updateall=1" : "") +
	       (deleteStepMs > 0 ? " deletestepms=" + std::to_string(deleteStepMs) : std::string()) +
	       (deleteAbortAfter > 0 ? " deleteabort=" + std::to_string(deleteAbortAfter) : std::string()) +
	       (quitAfterMs >= 0 ? " quitafter=" + std::to_string(quitAfterMs) : std::string()) + (closeAfterMs >= 0 ? " closeafter=" + std::to_string(closeAfterMs) : std::string()) +
	       (resetAfterMs >= 0 ? " resetafter=" + std::to_string(resetAfterMs) : std::string()) + (powerOffAfterMs >= 0 ? " poweroffafter=" + std::to_string(powerOffAfterMs) : std::string()) +
	       (exitCancelAtMs >= 0 ? " exitcancel=" + std::to_string(exitCancelAtMs) + "," + std::to_string(exitCancelHoldMs) : std::string()) +
	       (triggerAt.empty() ? std::string() : " triggerat=" + triggerAt) + (commitDelayMs > 0 ? " commitdelayms=" + std::to_string(commitDelayMs) : std::string()) + (commitWaitMs > 0 ? " commitwaitms=" + std::to_string(commitWaitMs) : std::string()) + (stepMs > 0 ? " stepms=" + std::to_string(stepMs) : std::string()) + (audioBuf > 0 ? " audiobuf=" + std::to_string(audioBuf) : std::string()) + (!musicRam ? " musicram=0" : "") + (musicDemo.empty() ? std::string() : " musicdemo=" + musicDemo) + (exitWatch > 0 ? " exitwatch=" + std::to_string(exitWatch) : std::string()) + (exitTest ? " exittest=1" : "") + (exitProbeHold > 0 ? " exitprobehold=" + std::to_string(exitProbeHold) : std::string()) +
	       (nettest.empty() && nettestBg.empty() ? std::string() : " nettest=" + nettest + " nettestbg=" + nettestBg + " nettestquit=" + (nettestQuit ? "1" : "0"));
}

std::string DevOptions::active() const {
	std::string out;
	auto add = [&out](const std::string& s) { out += (out.empty() ? "" : " ") + s; };
	// "home" is the normal start, so it does not count.
	if (!screen.empty() && screen != "home") add("screen=" + screen);
	if (mock) add("mock=1");
	if (offline) add("offline=1");
	if (refresh) add("refresh=1");
	if (failStartup || failRefresh) add(std::string("fail=") + (failStartup && failRefresh ? "both" : failStartup ? "startup" : "refresh"));
	if (topbarAll) add("topbar=all");
	if (mockDelayMs >= 0) add("mockdelay=" + std::to_string(mockDelayMs));
	if (!mockDrop.empty()) add("mockdrop=" + mockDrop);
	if (!mockBump.empty()) add("mockbump=" + mockBump);
	if (rateLimitSec >= 0) add("ratelimit=" + std::to_string(rateLimitSec));
	if (cacheTtlSec >= 0) add("cachettl=" + std::to_string(cacheTtlSec));
	if (!apiBase.empty()) add("api=" + apiBase);
	if (!iconBase.empty()) add("icons=" + iconBase);
	if (autoRefreshMs >= 0) add("autorefresh=" + std::to_string(autoRefreshMs));
	if (autoRefreshMs >= 0 && autoRefreshAny) add("autorefreshany=1");
	if (!testText.empty()) add("testtext=" + testText);
	if (!lang.empty()) add("lang=" + lang);
	if (animDemo) add("animdemo=1");
	if (!batteries.empty()) add("batteries=" + batteries);
	if (sfxDemo) add("sfxdemo=1");
	if (perf) add("perf=1");
	if (tiltSet) add("tilt=" + std::to_string((int)std::lround(tiltDeg)));
	if (heapProbe) add("heapprobe=1");
	if (stackProbe) add("stackprobe=1");
	if (!commitProbe.empty()) add("commitprobe=" + commitProbe);
	if (commitProbeFiles >= 0) add("commitprobe_files=" + std::to_string(commitProbeFiles));
	if (commitProbeStackKb >= 0) add("commitprobe_stack=" + std::to_string(commitProbeStackKb));
	if (claimProbe) add("claimprobe=1");
	if (!appsDevice.empty()) add("appsdevice=" + appsDevice);
	if (appsDeviceSwap) add("appsdeviceswap=1");
	if (!console.empty()) add("console=" + console);
	if (devJobs > 0) add("devjobs=" + std::to_string(devJobs));
	if (devJobs > 0 && devJobMs >= 0) add("devjobms=" + std::to_string(devJobMs));
	if (devJobs > 0 && devJobFail) add("devjobfail=1");
	if (devJobs > 0 && devJobFailFirst) add("devjobfailfirst=1");
	if (devJobs > 0 && devJobAsk) add("devjobask=1");
	if (devJobs > 0 && devJobCommit) add("devjobcommit=1");
	if (devJobs > 0 && !devJobSlug.empty()) add("devjobslug=" + devJobSlug);
	if (!installSlug.empty()) add("install=" + installSlug);
	if (devJobs > 0 && !devJobFailKind.empty()) add("devjobfailkind=" + devJobFailKind);
	if (!replaceAnswer.empty()) add("replaceanswer=" + replaceAnswer);
	if (!devToast.empty()) add("devtoast=" + devToast);
	if (!undeclared.empty()) add("undeclared=" + undeclared);
	if (!staleMd5.empty()) add("stalemd5=" + staleMd5);
	if (!deleteSlug.empty()) add("delete=" + deleteSlug);
	if (updateAll) add("updateall=1");
	if (deleteStepMs > 0) add("deletestepms=" + std::to_string(deleteStepMs));
	if (deleteAbortAfter > 0) add("deleteabort=" + std::to_string(deleteAbortAfter));
	if (quitAfterMs >= 0) add("quitafter=" + std::to_string(quitAfterMs));
	if (closeAfterMs >= 0) add("closeafter=" + std::to_string(closeAfterMs));
	if (resetAfterMs >= 0) add("resetafter=" + std::to_string(resetAfterMs));
	if (powerOffAfterMs >= 0) add("poweroffafter=" + std::to_string(powerOffAfterMs));
	if (exitCancelAtMs >= 0) add("exitcancel=" + std::to_string(exitCancelAtMs) + "," + std::to_string(exitCancelHoldMs));
	if (!triggerAt.empty()) add("triggerat=" + triggerAt);
	if (commitDelayMs > 0) add("commitdelayms=" + std::to_string(commitDelayMs));
	if (commitWaitMs > 0) add("commitwaitms=" + std::to_string(commitWaitMs));
	if (stepMs > 0) add("stepms=" + std::to_string(stepMs));
	if (audioBuf > 0) add("audiobuf=" + std::to_string(audioBuf));
	if (!musicRam) add("musicram=0");
	if (!musicDemo.empty()) add("musicdemo=" + musicDemo);
	if (!bgmPath.empty()) add("bgmpath=" + bgmPath);
	if (!logPath.empty()) add("logpath=" + logPath);
	if (logMem) add("logmem=1");
	if (exitWatch > 0) add("exitwatch=" + std::to_string(exitWatch));
	if (exitTest) add("exittest=1");
	if (exitProbeHold > 0) add("exitprobehold=" + std::to_string(exitProbeHold));
	if (testBadMd5) add("badmd5=1"); // it also applies to Detail's Download and Try again, so it counts without install=
	if (!nettest.empty() || !nettestBg.empty() || nettestQuit) add("nettest=" + nettest + " nettestbg=" + nettestBg);
	return out;
}
