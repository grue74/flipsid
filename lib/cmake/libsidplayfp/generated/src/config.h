// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

/*
 * config.h for libsidplayfp, hand-written for flipSID in place of what `configure` makes
 * from src/config.h.in. One file serves every target (Windows MSVC and MinGW, macOS
 * arm64 + x86_64 universal, Linux), so everything that depends on the compiler or CPU
 * is detected here, per compilation, instead of fixed at configure time. A universal
 * macOS build compiles each file once per architecture and gets the right answer for
 * each slice.
 *
 * update_generated.sh keeps the version strings current. When config.h.in changes
 * between releases, it stops and asks for this file to be reviewed.
 *
 * Every config.h.in macro, and what we do with it:
 *
 *   Macro                          Value             Why
 *   -----------------------------  ----------------  --------------------------------------
 *   HAVE_CXX11 ... HAVE_CXX23      only the one for  sidcxx11.h derives the lower ones and
 *                                  the standard in   picks [[likely]], std::make_unique and
 *                                  use               std::optional from them. configure
 *                                                    also defines only the highest; a
 *                                                    second one would clash with
 *                                                    sidcxx11.h's own definitions.
 *   WORDS_BIGENDIAN                from compiler     sidendian.h. Every target we ship is
 *                                  macros            little-endian; detected anyway so a
 *                                                    big-endian port can't silently break.
 *   HAVE_STRCASECMP,               1, except on      stringutils.h. On _WIN32 (MSVC and
 *   HAVE_STRNCASECMP               _WIN32            MinGW) it uses _stricmp/_strnicmp
 *                                                    before looking at these.
 *   PACKAGE, PACKAGE_NAME,         name, version,    SidInfoImpl.h and residfp-emu.cpp put
 *   PACKAGE_VERSION, VERSION,      URL as configure  them in the info and credit strings.
 *   PACKAGE_STRING, PACKAGE_URL,
 *   PACKAGE_TARNAME,
 *   PACKAGE_BUGREPORT
 *   HAVE_RESIDFP                   1                 We build the residfp builder. No source
 *                                                    reads it; kept to match configure.
 *   SIZEOF_SHORT, SIZEOF_INT       not defined       Unused. configure only rejects short
 *                                                    != 2 and int < 4 bytes, which the
 *                                                    static_asserts at the end check.
 *   HAVE_INT8_T ... HAVE_UINT32_T  not defined       Unused; configure only requires them.
 *   HAVE_<header>_H, STDC_HEADERS  not defined       Unused by the library (upstream's demo
 *                                                    program checks a few).
 *   HAVE_EXSID, HAVE_USBSID,       not defined       The exSID and USBSID-Pico hardware
 *   HAVE_FTD2XX, HAVE_FTDI,                          builders and their drivers aren't
 *   HAVE_LIBUSB                                      built.
 *   EXSID_THREADED, HAVE_PTHREAD_H not defined       Only those hardware builders use them.
 *   HAVE_PTHREAD_PRIO_INHERIT,
 *   PTHREAD_CREATE_JOINABLE
 *   VICE_TESTSUITE                 not defined       VICE test-suite mode in c64cpu.h.
 *   SHLIBEXT, LT_OBJDIR            not defined       libtool; we link statically.
 *   AC_APPLE_UNIVERSAL_BUILD       not defined       autoconf's universal-build helper for
 *                                                    WORDS_BIGENDIAN, covered above.
 *
 * Other configure outputs: HAVE_BUILTIN_EXPECT only goes into the sidlite builder's
 * sl_defs.h, which we don't build. NDEBUG is defined by the wrapper in every build
 * type, Debug included, as configure does unless --enable-debug (the reason is in
 * lib/cmake/libsidplayfp/CMakeLists.txt).
 */

#ifndef FLIPSID_SIDPLAYFP_CONFIG_H
#define FLIPSID_SIDPLAYFP_CONFIG_H

/* The C++ standard in use. MSVC reports 199711L in __cplusplus unless /Zc:__cplusplus. */
#if defined(_MSVC_LANG) && _MSVC_LANG > __cplusplus
#  define FLIPSID_SIDPLAYFP_CPLUSPLUS _MSVC_LANG
#else
#  define FLIPSID_SIDPLAYFP_CPLUSPLUS __cplusplus
#endif

#if FLIPSID_SIDPLAYFP_CPLUSPLUS >= 202302L
#  define HAVE_CXX23 1
#elif FLIPSID_SIDPLAYFP_CPLUSPLUS >= 202002L
#  define HAVE_CXX20 1
#elif FLIPSID_SIDPLAYFP_CPLUSPLUS >= 201703L
#  define HAVE_CXX17 1
#elif FLIPSID_SIDPLAYFP_CPLUSPLUS >= 201402L
#  define HAVE_CXX14 1
#elif FLIPSID_SIDPLAYFP_CPLUSPLUS >= 201103L
#  define HAVE_CXX11 1
#endif

/* Byte order, per compilation (see the table above). */
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__)
#  if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#    define WORDS_BIGENDIAN 1
#  endif
#elif defined(__BIG_ENDIAN__)
#  define WORDS_BIGENDIAN 1
#endif

/* Case-insensitive compare. */
#if !defined(_WIN32)
#  define HAVE_STRCASECMP 1
#  define HAVE_STRNCASECMP 1
#endif

#define HAVE_RESIDFP 1

#define PACKAGE "libsidplayfp"
#define PACKAGE_BUGREPORT ""
#define PACKAGE_NAME "libsidplayfp"
#define PACKAGE_STRING "libsidplayfp 3.1.1"
#define PACKAGE_TARNAME "libsidplayfp"
#define PACKAGE_URL "https://github.com/libsidplayfp/libsidplayfp/"
#define PACKAGE_VERSION "3.1.1"
#define VERSION "3.1.1"

/* What configure refuses to build without. */
#ifdef __cplusplus
static_assert(sizeof(short) == 2, "libsidplayfp needs a 16-bit short");
static_assert(sizeof(int) >= 4, "libsidplayfp needs an int of at least 32 bits");
#endif

#endif /* FLIPSID_SIDPLAYFP_CONFIG_H */
