# SPDX-License-Identifier: GPL-3.0-or-later
# The app's name, version and build time, shared by Makefile and Makefile.pc (./dev reads APP_NAME and VERSION itself).
# A version bump is an edit of the VERSION file next to this one.
# WARNING: changing APP_NAME does NOT rename the app, and doing it now gives a half-renamed app. Only the built file names, the window title,
# the exit question, the Settings version line and the Credits header follow it. The data folder apps/OpenShop, the install records and the
# protection rules (Rules.cpp isOwnRoot, RecordIo.cpp, Journal.cpp, Commit.cpp, InstalledIndex.cpp, Platform.cpp's fallback path) and the rest
# of the text people read do not. A real rename is a separate piece of work, not yet planned.
# APP_NAME is letters, digits, '.', '_' and '-' only: it is a file name and a C string.
APP_NAME := OpenShop

APP_MK_DIR := $(dir $(lastword $(MAKEFILE_LIST)))
APP_VERSION := $(shell tr -d '\r' 2>/dev/null < '$(APP_MK_DIR)VERSION')
ifneq ($(shell printf '%s' '$(APP_VERSION)' | grep -Ec '^[0-9A-Za-z.+-]+$$'),1)
$(error VERSION must hold one version number, such as 1.2.3 or 1.2.3-rc1)
endif
ifneq ($(shell printf '%s' '$(APP_NAME)' | grep -Ec '^[A-Za-z0-9_.-]+$$'),1)
$(error APP_NAME may hold only letters, digits, '.', '_' and '-')
endif
# The PC binary's name.
PC_NAME := $(shell printf '%s' '$(APP_NAME)' | tr '[:upper:]' '[:lower:]')

# For every compile (app and tests). Both Makefiles' flag stamps include these, so a change rebuilds what uses them.
APP_DEFS := -DOPENSHOP_APP_NAME=\"$(APP_NAME)\" -DOPENSHOP_VERSION=\"$(APP_VERSION)\"

# Build time, a Unix timestamp: SOURCE_DATE_EPOCH when set (reproducible builds), else now. Only src/core/BuildInfo.cpp gets it; that object is
# recompiled when any other object is, or when SOURCE_DATE_EPOCH changes, so a build with nothing to do stays that way.
ifneq ($(SOURCE_DATE_EPOCH),)
ifneq ($(shell printf '%s' '$(SOURCE_DATE_EPOCH)' | grep -Ec '^(0|[1-9][0-9]*)$$'),1)
$(error SOURCE_DATE_EPOCH must be a whole number of seconds, without a leading zero)
endif
BUILD_TIME := $(SOURCE_DATE_EPOCH)
else
BUILD_TIME := $(shell date +%s)
endif
