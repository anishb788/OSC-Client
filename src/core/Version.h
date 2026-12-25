#pragma once

// OPENSHOP_VERSION and OPENSHOP_APP_NAME are defined by the build (app.mk, from the VERSION file and APP_NAME).
#ifdef __INTELLISENSE__ // editors do not see the build's defines
#ifndef OPENSHOP_VERSION
#define OPENSHOP_VERSION "0"
#endif
#ifndef OPENSHOP_APP_NAME
#define OPENSHOP_APP_NAME "OpenShop"
#endif
#endif

inline constexpr const char* kAppName = OPENSHOP_APP_NAME;

// Unix time of the build, or SOURCE_DATE_EPOCH (src/core/BuildInfo.cpp).
extern const long long kBuildTime;

// User-Agent sent with every HTTP request (Open Shop Channel asks clients to identify themselves).
// `./dev` renders hbc/meta.xml.in with VERSION into the meta.xml it installs and packages.
inline constexpr const char* userAgent() {
#ifdef __wii__
	return "OpenShop/" OPENSHOP_VERSION " (Nintendo Wii; Open Shop Channel client)";
#else
	return "OpenShop/" OPENSHOP_VERSION " (Linux; Open Shop Channel client)";
#endif
}
