// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/output/miniaudio_ids.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace flipsid {
namespace {

// WASAPI endpoint IDs are UTF-16 ("{0.0.0.00000000}.{GUID}"); keep them readable in the
// settings file.
std::string utf16ToUtf8(const ma_wchar_win32* text, std::size_t capacity)
{
    std::string out;
    for (std::size_t i = 0; i < capacity && text[i] != 0; ++i) {
        std::uint32_t code = static_cast<std::uint16_t>(text[i]);
        if (code >= 0xD800 && code <= 0xDBFF && i + 1 < capacity) {
            const std::uint32_t low = static_cast<std::uint16_t>(text[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }
    return out;
}

std::string hexBytes(const void* data, std::size_t size)
{
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        char byte[3];
        std::snprintf(byte, sizeof(byte), "%02x", static_cast<const unsigned char*>(data)[i]);
        out += byte;
    }
    return out;
}

} // namespace

std::string_view miniaudioBackendTag(ma_backend backend)
{
    switch (backend) {
    case ma_backend_wasapi: return "wasapi";
    case ma_backend_dsound: return "dsound";
    case ma_backend_winmm: return "winmm";
    case ma_backend_coreaudio: return "coreaudio";
    case ma_backend_sndio: return "sndio";
    case ma_backend_audio4: return "audio4";
    case ma_backend_oss: return "oss";
    case ma_backend_pulseaudio: return "pulseaudio";
    case ma_backend_alsa: return "alsa";
    case ma_backend_jack: return "jack";
    case ma_backend_aaudio: return "aaudio";
    case ma_backend_opensl: return "opensl";
    case ma_backend_webaudio: return "webaudio";
    case ma_backend_custom: return "custom";
    case ma_backend_null: return "null";
    }
    return "unknown";
}

std::string miniaudioString(const char* text, std::size_t capacity)
{
    const void* end = std::memchr(text, '\0', capacity);
    return {text, end ? static_cast<std::size_t>(static_cast<const char*>(end) - text) : capacity};
}

std::string miniaudioDeviceId(ma_backend backend, const ma_device_id& id)
{
    std::string native;
    switch (backend) {
    case ma_backend_wasapi: native = utf16ToUtf8(id.wasapi, std::size(id.wasapi)); break;
    case ma_backend_dsound: native = hexBytes(id.dsound, sizeof(id.dsound)); break;
    case ma_backend_winmm: native = std::to_string(id.winmm); break;
    case ma_backend_coreaudio: native = miniaudioString(id.coreaudio, sizeof(id.coreaudio)); break;
    case ma_backend_sndio: native = miniaudioString(id.sndio, sizeof(id.sndio)); break;
    case ma_backend_audio4: native = miniaudioString(id.audio4, sizeof(id.audio4)); break;
    case ma_backend_oss: native = miniaudioString(id.oss, sizeof(id.oss)); break;
    case ma_backend_pulseaudio: native = miniaudioString(id.pulse, sizeof(id.pulse)); break;
    case ma_backend_alsa: native = miniaudioString(id.alsa, sizeof(id.alsa)); break;
    case ma_backend_jack: native = std::to_string(id.jack); break;
    case ma_backend_aaudio: native = std::to_string(id.aaudio); break;
    case ma_backend_opensl: native = std::to_string(id.opensl); break;
    case ma_backend_webaudio: native = miniaudioString(id.webaudio, sizeof(id.webaudio)); break;
    case ma_backend_null: native = std::to_string(id.nullbackend); break;
    case ma_backend_custom: native = hexBytes(&id, sizeof(id)); break;
    }
    std::string encoded{miniaudioBackendTag(backend)};
    encoded += ':';
    encoded += native;
    return encoded;
}

} // namespace flipsid
