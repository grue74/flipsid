// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/mixer/protocol.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace flipsid::mixer {

namespace {

constexpr std::string_view rcpFaderParam = "MIXER:Current/InCh/Fader/Level";

void appendPadded(std::string& out, std::string_view text)
{
    out += text;
    out += '\0';
    while (out.size() % 4 != 0) {
        out += '\0';
    }
}

void appendBigEndian(std::string& out, std::uint32_t value)
{
    out += static_cast<char>(value >> 24);
    out += static_cast<char>(value >> 16);
    out += static_cast<char>(value >> 8);
    out += static_cast<char>(value);
}

// A padded OSC string at `at`; advances `at` past its padding. nullopt when it runs off the
// end or has no NUL.
std::optional<std::string_view> readPadded(std::string_view packet, std::size_t& at)
{
    const std::size_t end = packet.find('\0', at);
    if (end == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view text = packet.substr(at, end - at);
    const std::size_t next = (end + 4) & ~std::size_t{3};
    if (next > packet.size()) {
        return std::nullopt;
    }
    at = next;
    return text;
}

std::uint32_t readBigEndian(std::string_view packet, std::size_t at)
{
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(packet[at + i])); };
    return byte(0) << 24 | byte(1) << 16 | byte(2) << 8 | byte(3);
}

} // namespace

std::string_view kindName(MixerKind kind)
{
    switch (kind) {
    case MixerKind::XAir: return "xair";
    case MixerKind::YamahaQl: return "yamaha-ql";
    case MixerKind::YamahaOsc: return "yamaha-osc";
    }
    return "xair";
}

std::optional<MixerKind> kindFromName(std::string_view name)
{
    for (const MixerKind kind : {MixerKind::XAir, MixerKind::YamahaQl, MixerKind::YamahaOsc}) {
        if (kindName(kind) == name) {
            return kind;
        }
    }
    return std::nullopt;
}

std::string_view kindLabel(MixerKind kind)
{
    switch (kind) {
    case MixerKind::XAir: return "Behringer X Air";
    case MixerKind::YamahaQl: return "Yamaha QL (RCP)";
    case MixerKind::YamahaOsc: return "Yamaha (OSC)";
    }
    return "Behringer X Air";
}

std::uint16_t defaultPort(MixerKind kind)
{
    switch (kind) {
    case MixerKind::XAir: return 10024;
    case MixerKind::YamahaQl: return 49280;
    case MixerKind::YamahaOsc: return 49900;
    }
    return 10024;
}

float xairFaderToDb(float fader)
{
    if (!(fader > 0.0f)) {
        return minusInfinityDb;
    }
    fader = std::min(fader, 1.0f);
    if (fader >= 0.5f) {
        return fader * 40.0f - 30.0f;
    }
    if (fader >= 0.25f) {
        return fader * 80.0f - 50.0f;
    }
    if (fader >= 0.0625f) {
        return fader * 160.0f - 70.0f;
    }
    return fader * 480.0f - 90.0f;
}

float xairDbToFader(float db)
{
    if (!(db > -90.0f)) { // -inf and NaN too
        return 0.0f;
    }
    if (db >= -10.0f) {
        return std::min((db + 30.0f) / 40.0f, 1.0f);
    }
    if (db >= -30.0f) {
        return (db + 50.0f) / 80.0f;
    }
    if (db >= -60.0f) {
        return (db + 70.0f) / 160.0f;
    }
    return (db + 90.0f) / 480.0f;
}

std::int32_t yamahaLevelFromDb(float db)
{
    if (!(db >= -138.0f)) {
        return -32768;
    }
    return static_cast<std::int32_t>(std::lround(std::min(db, 10.0f) * 100.0f));
}

float dbFromYamahaLevel(std::int32_t level)
{
    if (level <= -32768) {
        return minusInfinityDb;
    }
    return static_cast<float>(level) / 100.0f;
}

std::string oscMessage(std::string_view address, float value)
{
    std::string out;
    appendPadded(out, address);
    appendPadded(out, ",f");
    appendBigEndian(out, std::bit_cast<std::uint32_t>(value));
    return out;
}

std::string oscMessage(std::string_view address, std::int32_t value)
{
    std::string out;
    appendPadded(out, address);
    appendPadded(out, ",i");
    appendBigEndian(out, static_cast<std::uint32_t>(value));
    return out;
}

std::string oscMessage(std::string_view address)
{
    std::string out;
    appendPadded(out, address);
    appendPadded(out, ",");
    return out;
}

std::optional<OscReply> parseOsc(std::string_view packet)
{
    if (packet.empty() || packet[0] != '/' || packet.size() % 4 != 0) {
        return std::nullopt;
    }
    std::size_t at = 0;
    const auto address = readPadded(packet, at);
    if (!address) {
        return std::nullopt;
    }
    OscReply reply;
    reply.address = std::string(*address);
    if (at == packet.size()) {
        return reply; // no type tags: an old-style message without arguments
    }
    const auto tags = readPadded(packet, at);
    if (!tags || tags->empty() || (*tags)[0] != ',') {
        return std::nullopt;
    }
    if (tags->size() >= 2 && at + 4 <= packet.size()) {
        const std::uint32_t raw = readBigEndian(packet, at);
        if ((*tags)[1] == 'f') {
            reply.f = std::bit_cast<float>(raw);
        } else if ((*tags)[1] == 'i') {
            reply.i = static_cast<std::int32_t>(raw);
        }
    }
    return reply;
}

std::string xairFaderAddress(std::uint32_t channel)
{
    char text[32];
    std::snprintf(text, sizeof(text), "/ch/%02u/mix/fader", static_cast<unsigned>(channel));
    return text;
}

std::string yamahaOscFaderAddress(bool set, std::uint32_t channel)
{
    return std::string(set ? "/yosc:req/set/" : "/yosc:req/get/") + std::string(rcpFaderParam) + "/" +
           std::to_string(channel) + "/1";
}

std::string rcpSetFader(std::uint32_t channel, std::int32_t level)
{
    return "set " + std::string(rcpFaderParam) + " " + std::to_string(channel - 1) + " 0 " +
           std::to_string(level) + "\n";
}

std::string rcpGetFader(std::uint32_t channel)
{
    return "get " + std::string(rcpFaderParam) + " " + std::to_string(channel - 1) + " 0\n";
}

std::optional<std::int32_t> parseRcpFader(std::string_view line, std::uint32_t channel)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.remove_suffix(1);
    }
    const std::string prefix = "OK get " + std::string(rcpFaderParam) + " " + std::to_string(channel - 1) + " 0 ";
    if (line.substr(0, prefix.size()) != prefix) {
        return std::nullopt;
    }
    std::string_view value = line.substr(prefix.size());
    // Some firmware adds the value's text after the number ("-1000 \"-10.00\""): the
    // number is what counts.
    value = value.substr(0, value.find(' '));
    std::int32_t level = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), level);
    if (error != std::errc{} || end != value.data() + value.size()) {
        return std::nullopt;
    }
    return level;
}

float fadeLevelDb(float fromDb, double remaining, double total)
{
    if (!(total > 0.0) || !(remaining > 0.0)) {
        return minusInfinityDb;
    }
    if (remaining >= total) {
        return fromDb;
    }
    return fromDb + static_cast<float>(40.0 * std::log10(remaining / total));
}

} // namespace flipsid::mixer
