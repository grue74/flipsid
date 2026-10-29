// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// miniaudio's device IDs and names as the strings flipSID keeps, for playback (AudioOutput)
// and capture (flipsid::recording) alike, so one device has the same ID in both. Includes
// miniaudio.h: only for modules that link ext::miniaudio themselves.

#pragma once

#include <miniaudio.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace flipsid {

// Tags that stay the same across miniaudio versions, unlike ma_get_backend_name().
std::string_view miniaudioBackendTag(ma_backend backend);

// "<backend>:<native id>". The prefix keeps an ID saved under one backend from matching a
// device of another (e.g. when PulseAudio is missing and ALSA takes over).
std::string miniaudioDeviceId(ma_backend backend, const ma_device_id& id);

// A fixed-size char array that may lack its terminating NUL (device names).
std::string miniaudioString(const char* text, std::size_t capacity);

} // namespace flipsid
