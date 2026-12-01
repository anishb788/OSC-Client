// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// OPENSHOP_INSTALLER_TESTHOOKS: 1 only in the test binaries (OPENSHOP_TESTS, which Makefile.pc defines for them), in builds with the
// dev hooks (OPENSHOP_DEVHOOKS) and in DEBUGTOOLS builds (OPENSHOP_DEBUGTOOLS; Increment 10's undeclared= dev option lives there; ./dev
// builds that variant by itself and a release is never one). The install pipeline's members that exist to inject faults (Installer::Config's "Tests" members,
// ZipOptions::testWriteFn) are compiled out at 0, so a release build cannot be pointed at them.
#if (defined(OPENSHOP_TESTS) && OPENSHOP_TESTS) || (defined(OPENSHOP_DEVHOOKS) && OPENSHOP_DEVHOOKS) || defined(OPENSHOP_DEBUGTOOLS)
#define OPENSHOP_INSTALLER_TESTHOOKS 1
#else
#define OPENSHOP_INSTALLER_TESTHOOKS 0
#endif
