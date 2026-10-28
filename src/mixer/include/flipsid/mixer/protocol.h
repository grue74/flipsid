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

#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::mixer {

// One kind so far: Yamaha's QL was dropped before it was tried (user decision 2026-10-28).
enum class MixerKind : std::uint8_t {
    XAir, // Behringer X Air: OSC over UDP 10024
};

// "xair": the settings file's name.
std::string_view kindName(MixerKind kind);
std::optional<MixerKind> kindFromName(std::string_view name);
// "Behringer X Air": for the UI.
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
    // The user moves the fader (from flipSID or the mixer): no fades on it. Switching it
    // either way forgets a fade's level to go back to, so with levelDb unset the level the
    // user left is the next fade's start (user decision 2026-10-28).
    bool manual = false;

    std::uint16_t effectivePort() const { return port != 0 ? port : defaultPort(kind); }
    bool operator==(const MixerConfig&) const = default;
};

inline constexpr float minusInfinityDb = -std::numeric_limits<float>::infinity();

// The X32/X Air fader law: 0.0-1.0 to -inf..+10 dB in four straight pieces (0.5 is
// -10 dB, 0.75 is 0 dB). 0 is -inf; below -90 dB is 0.
float xairFaderToDb(float fader);
float xairDbToFader(float db);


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

// "/ch/03/mix/on": an int, 1 on, 0 muted. flipSID never sets it by itself; the row's Mute
// button does, and the status bar warns while it's muted.
std::string xairMuteAddress(std::uint32_t channel);
// "/ch/03/mix/fader".
std::string xairFaderAddress(std::uint32_t channel);

// Where a fade is: the fader's dB at `remaining` of `total` milliseconds left, falling from
// fromDb by the player's square law (gain (remaining/total)^2, i.e. 40 log10 of the
// fraction), -inf at the end.
float fadeLevelDb(float fromDb, double remaining, double total);

} // namespace flipsid::mixer
