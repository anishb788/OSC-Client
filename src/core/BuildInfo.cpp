// SPDX-License-Identifier: GPL-3.0-or-later
// The one object that holds the build time (see app.mk), so a new timestamp recompiles nothing else.
#include "core/Version.h"

extern const long long kBuildTime = OPENSHOP_BUILD_TIME;
