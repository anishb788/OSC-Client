// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// OPENSHOP_INSTALLER_TESTHOOKS: 1 only in the test binaries (OPENSHOP_TESTS, which Makefile.pc defines for them) and in builds with the
// dev hooks (OPENSHOP_DEVHOOKS). The install pipeline's members that exist to inject faults (Installer::Config's "Tests" members,
// ZipOptions::testWriteFn) are compiled out at 0, so a release build cannot be pointed at them.
#if (defined(OPENSHOP_TESTS) && OPENSHOP_TESTS) || (defined(OPENSHOP_DEVHOOKS) && OPENSHOP_DEVHOOKS)
#define OPENSHOP_INSTALLER_TESTHOOKS 1
#else
#define OPENSHOP_INSTALLER_TESTHOOKS 0
#endif
