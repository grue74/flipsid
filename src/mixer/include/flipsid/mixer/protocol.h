// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What flipSID says to a digital mixer to move one input channel's fader, so a fade-out
// also fades real SID chips (a HardSID or an Ultimate playing into that channel). Pure
// formatting and parsing, no sockets: mixer_controller.h sends it.
//
// Behringer X Air (XR12, XR16, XR18, MR18): OSC over UDP, port 10024. The fader is
// "/ch/NN/mix/fader" (NN two digits, 01..16) with one float 0.0-1.0; the same address with
// no arguments asks for it, and the mixer answers to the sender's address and port. The
// float maps to dB by the X32's fader law (xairFaderToDb()), which X Air Edit shows too.
// Sources: Behringer's "X AIR OSC" document (fw 1.11) and the X32 OSC protocol paper by
// Patrick-Gilles Maillot, as quoted on behringer.world and in forums; the port and the law
// on an XR18 are **unverified** here (no mixer to try).
//
// Yamaha QL1/QL5 (and CL): Yamaha publishes OSC specs ("/yosc:req/set/<param>/<X>/<Y>",
// UDP 49900, levels as int32 in 0.01 dB, -32768 = -inf) only for the DM3, DM7, DME7 and
// RIVAGE PM; none was found for CL/QL. What CL/QL are known to take is Yamaha's text
// Remote Control Protocol over TCP 49280 ("set MIXER:Current/InCh/Fader/Level 0 0 -1000",
// "get ..." answered "OK get ... -1000"; channel 0-based), which Bitfocus Companion's
// yamaha-rcp module and the yamaha-rcp-osc-bridge use with QL consoles. So YamahaQl speaks
// that, and YamahaOsc is the yosc form for a console that does have OSC (a friend of the
// user says the QL1 does: **unverified**). The yosc channel index here is 1-based with
// Y = 1, following the DM7 spec's "Ch 61 -> /Level/61"; **unverified** for any console.

#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::mixer {

enum class MixerKind : std::uint8_t {
    XAir,      // Behringer X Air: OSC over UDP 10024
    YamahaQl,  // Yamaha QL/CL: Remote Control Protocol (text) over TCP 49280
    YamahaOsc, // Yamaha "yosc" OSC over UDP 49900 (DM3/DM7/RIVAGE; QL unverified)
};

// "xair", "yamaha-ql", "yamaha-osc": the settings file's names.
std::string_view kindName(MixerKind kind);
std::optional<MixerKind> kindFromName(std::string_view name);
// "Behringer X Air", "Yamaha QL (RCP)", "Yamaha (OSC)": for the UI.
std::string_view kindLabel(MixerKind kind);
std::uint16_t defaultPort(MixerKind kind);

// One mixer channel that a fade moves.
struct MixerConfig {
    std::string id;
    std::string name;
    MixerKind kind = MixerKind::XAir;
    bool active = true;
    std::string host;
    std::uint16_t port = 0;    // 0: defaultPort(kind)
    std::uint32_t channel = 1; // the input channel, 1-based as on the mixer
    // The level the fader goes back to when the next song starts. nullopt: the level the
    // fader had just before the fade, read from the mixer, so the user's own setting stays.
    std::optional<float> levelDb;

    std::uint16_t effectivePort() const { return port != 0 ? port : defaultPort(kind); }
    bool operator==(const MixerConfig&) const = default;
};

inline constexpr float minusInfinityDb = -std::numeric_limits<float>::infinity();

// The X32/X Air fader law: 0.0-1.0 to -inf..+10 dB in four straight pieces (0.5 is
// -10 dB, 0.75 is 0 dB). 0 is -inf; below -90 dB is 0.
float xairFaderToDb(float fader);
float xairDbToFader(float db);

// Yamaha's level unit: 0.01 dB in an int, -32768 for -inf, at most +10 dB (1000). Its
// faders go down to -138 dB (-13800); anything lower is -inf.
std::int32_t yamahaLevelFromDb(float db);
float dbFromYamahaLevel(std::int32_t level);

// OSC 1.0 packets: the address and the type tags each NUL-terminated and padded to 4
// bytes, then the arguments big-endian.
std::string oscMessage(std::string_view address, float value);
std::string oscMessage(std::string_view address, std::int32_t value);
// The address with no arguments (type tag string ","): a query on X Air.
std::string oscMessage(std::string_view address);

struct OscReply {
    std::string address;
    std::optional<float> f;        // the first argument, when it's a float
    std::optional<std::int32_t> i; // or an int
};
// nullopt for a packet that isn't a well-formed OSC message (a bundle, truncated).
std::optional<OscReply> parseOsc(std::string_view packet);

// "/ch/03/mix/fader".
std::string xairFaderAddress(std::uint32_t channel);
// "/yosc:req/set/MIXER:Current/InCh/Fader/Level/3/1" (get: "/yosc:req/get/...").
std::string yamahaOscFaderAddress(bool set, std::uint32_t channel);

// Yamaha RCP lines, '\n'-terminated: "set MIXER:Current/InCh/Fader/Level 2 0 -1000\n" and
// "get MIXER:Current/InCh/Fader/Level 2 0\n" for channel 3.
std::string rcpSetFader(std::uint32_t channel, std::int32_t level);
std::string rcpGetFader(std::uint32_t channel);
// The level in an answer to rcpGetFader(channel): "OK get MIXER:Current/InCh/Fader/Level
// 2 0 -1000" gives -1000. nullopt for any other line (another channel, NOTIFY, ERROR).
std::optional<std::int32_t> parseRcpFader(std::string_view line, std::uint32_t channel);

// Where a fade is: the fader's dB at `remaining` of `total` milliseconds left, falling from
// fromDb by the player's square law (gain (remaining/total)^2, i.e. 40 log10 of the
// fraction), -inf at the end.
float fadeLevelDb(float fromDb, double remaining, double total);

} // namespace flipsid::mixer
