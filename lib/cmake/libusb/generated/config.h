// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

/* config.h for libusb 1.0.30, written by hand for flipSID (lib/cmake/libusb).
 *
 * Upstream's configure writes one config.h per host. This one picks the platform per
 * compilation instead, because the universal macOS build compiles arm64 and x86_64 in a
 * single configure; nothing here may depend on the architecture.
 *
 * Derived from configure.ac, Xcode/config.h and msvc/config.h in the clone. Check it
 * against those three when the pin moves.
 *
 * Left undefined on purpose:
 *   ENABLE_LOGGING, ENABLE_DEBUG_LOGGING, USE_SYSTEM_LOGGING_FACILITY, HAVE_SYSLOG
 *       configure --disable-log: no messages and no format strings in the binary.
 *   HAVE_LIBUDEV
 *       configure --disable-udev: Linux hotplug comes from netlink, with no libudev.
 */

#ifndef FLIPSID_LIBUSB_CONFIG_H
#define FLIPSID_LIBUSB_CONFIG_H

/* The library is only ever linked statically into our own executables, so nothing
 * needs exporting (upstream: default visibility, for its shared library). */
#define DEFAULT_VISIBILITY /**/

#if defined(_MSC_VER)
#define PRINTF_FORMAT(a, b) /**/
#else
#define PRINTF_FORMAT(a, b) __attribute__ ((__format__ (__printf__, a, b)))
#endif

#if defined(__APPLE__)

/* Xcode/config.h, plus what configure finds on macOS. */
#define PLATFORM_POSIX 1
#define _GNU_SOURCE 1
#define HAVE_NFDS_T 1
#define HAVE_SYS_TIME_H 1
/* macOS 10.6 and later; we need 11. */
#define HAVE_PTHREAD_THREADID_NP 1
/* configure checks for this header; it came with the macOS 10.11 SDK (unverified which
 * exact SDK), so ask the compiler instead of assuming. */
#if defined(__has_include)
#if __has_include(<IOKit/usb/IOUSBHostFamilyDefinitions.h>)
#define HAVE_IOKIT_USB_IOUSBHOSTFAMILYDEFINITIONS_H 1
#endif
#endif
/* Not defined, as configure doesn't on Darwin: HAVE_PIPE2 (macOS has no pipe2),
 * HAVE_CLOCK_GETTIME and HAVE_PTHREAD_CONDATTR_SETCLOCK (the Darwin backend has its own
 * clock code, and configure skips both checks there). */

#elif defined(_WIN32)

/* msvc/config.h, and configure.ac's windows branch for MinGW. Not built or run on
 * Windows yet (unverified). _WIN32_WINNT, _CRT_SECURE_NO_WARNINGS and
 * LIBUSB_WINDOWS_HOTPLUG come from the CMake target, as upstream's project files pass
 * them on the command line. */
#define PLATFORM_WINDOWS 1

#if defined(_MSC_VER)
#if (_MSC_VER < 1900)
#error "libusb: Visual Studio 2015 or later is required."
#endif
/* The UCRT's <time.h> has struct timespec; stops threads_windows.h defining its own. */
#define _TIMESPEC_DEFINED 1
#else
/* MinGW-w64: configure's AC_CHECK_TYPES([struct timespec]). */
#define HAVE_STRUCT_TIMESPEC 1
#endif

#elif defined(__linux__)

/* What configure --disable-udev --disable-log finds on glibc 2.29 and later (our
 * minimum, DESIGN §2.2). Not built on Linux yet (unverified). */
#define PLATFORM_POSIX 1
#define _GNU_SOURCE 1
#define HAVE_NFDS_T 1
#define HAVE_SYS_TIME_H 1
#define HAVE_PIPE2 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_PTHREAD_CONDATTR_SETCLOCK 1
#define HAVE_PTHREAD_SETNAME_NP 1
#define HAVE_EVENTFD 1
#define HAVE_TIMERFD 1
/* linux_netlink.c */
#define HAVE_ASM_TYPES_H 1

#else
#error "libusb: flipSID's config.h has no settings for this platform."
#endif

#endif /* FLIPSID_LIBUSB_CONFIG_H */
