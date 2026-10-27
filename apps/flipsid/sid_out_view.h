// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What a HardSID entry's row on the Output tab says (DESIGN §7.3, "The Output tab as
// built"): its state, the facts line, the socket plan and the last test, and the values
// of its Debug window, as text made from the entry and the SID-out service's status. No
// UI type is here, so the tests read the texts without a window.

#pragma once

#include <flipsid/settings/settings.h>
#include <flipsid/sidout/sid_out_service.h>
#include <flipsid/ui/library_view.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// The entry's part in the one-unit-at-a-time rule (chooseSidOut()).
enum class UsbSidRole : std::uint8_t {
    Off,      // not ticked
    Driven,   // the first ticked entry: the service plays through it
    Waiting   // ticked too, but another entry has the unit
};

// What a clock measurement says in the editor (DESIGN §7.3, "Pitch and calibration as
// built"): its progress while it runs, then the figure with its bound, or why there is none.
struct UsbSidCalibrationText {
    std::string text;      // empty: this entry has no measurement to show
    bool running = false;
    bool failed = false;   // the text goes in the error colour
    float progress = 0.0f; // 0-1 while it runs
    // The offset to store, in ppm: only for a finished run whose bound is good enough.
    std::optional<std::int32_t> offer;
    bool operator==(const UsbSidCalibrationText&) const = default;
};

struct UsbSidRowText {
    std::string state;                  // "Ready", "Playing", ...; empty when there is none
    bool problem = false;               // the state goes in the error colour
    std::string facts;                  // "HardSID 4U, USB 0-1.2, sockets 6581 6581 - -"
    std::string message;                // why it failed or is in use
    std::vector<std::string> warnings;
    std::string plan;                   // the tune's chips and their sockets
    std::string test;                   // the last test of this entry, or the one running
    // The same for the row, after its state: "Test: the unit answers", gone
    // usbSidTestNoteTime after the result came. Empty for a measurement, whose text has
    // a line of its own.
    std::string testNote;
    bool testFailed = false;
    bool testRunning = false;
    // The system refused to open the unit, at the open or the test: the row offers the
    // setup help (#419).
    bool setupHelp = false;
    // With setupHelp: a sound card has the USB bandwidth the unit needs (Windows), so the
    // help is the dropout page's.
    bool bandwidthHelp = false;
    bool playing = false;               // the unit plays a tune: no socket test
    UsbSidCalibrationText calibration;  // the last test of this entry, when it was a measurement
    bool operator==(const UsbSidRowText&) const = default;
};

// The entry's item on the status bar (DESIGN §5, §7.3 "The status bar and the SID switch
// as built"): "6581 on 4U socket 1" while a tune plays on its unit, else its state.
struct UsbSidStatusItem {
    std::string text;      // empty: no item (the entry isn't ticked)
    std::string tooltip;
    bool warning = false;  // a SID plays on the other model or isn't played; no unit
    bool problem = false;  // failed, or in use: the error colour
    // The tune plays on the unit. While a tune plays, only then is the item on the status
    // bar, which says where the tune plays, not what is ticked (user decision,
    // 2026-10-11); with nothing playing, every ticked entry's is (2026-10-12).
    bool plays = false;
    bool operator==(const UsbSidStatusItem&) const = default;
};

// A row of the item's menu, and a button of the row's "Play on" (#334).
struct UsbSidPlayOnChoice {
    std::uint8_t playOn = 0;  // UsbSidDeviceSettings::playOn: 0 automatic, 1-4 a socket
    std::string label;        // "Automatic", "Socket 1: 6581, R4AR 3789"
    std::string button;       // "Auto", "6581 (Socket 1)"
    std::string tooltip;      // the button's: the SID's name, and what the choice does
    bool current = false;
    bool operator==(const UsbSidPlayOnChoice&) const = default;
};

// A Calibrate test's result as text. The offer is the figure rounded to a whole ppm, and
// only when sidout::calibrationStorable() and inside the settings' range.
UsbSidCalibrationText describeCalibration(const sidout::SidOutTestResult& test);

// "sockets 6581 6581 - 8580", or "no socket set".
std::string usbSidSocketsText(const UsbSidDeviceSettings& device);

// What a socket's SID is called: its name, or "Socket 2 (6581)" without one ("Socket 2"
// when it has no chip either). `socket` counts from 0.
std::string usbSidSocketLabel(const UsbSidDeviceSettings& device, std::size_t socket);

// The SID collection (#315) as the menus list it: the fitted SIDs, entry by entry and
// socket by socket, then the spares. A SID without an id yet (fitted in the editor and
// not saved) isn't there.
std::vector<ui::NamedSid> namedSids(const std::vector<UsbSidDeviceSettings>& devices,
                                    const std::vector<UsbSidSpare>& spares);

// The short form of a socket, as the row's "Play on" buttons and the editor's Defaults
// say it (user request, 2026-10-12): "8580 (Socket 4)", "no chip (Socket 2)". `socket`
// counts from 0.
std::string usbSidSocketShort(UsbSidChip chip, std::size_t socket);

// "SID 1 (6581) on socket 1, SID 2 (8580) on socket 2"; empty with no tune. With the
// entry, a named SID is said too: "on socket 1: R4AR 3789".
std::string sidOutPlanText(const sidout::SchedulerStatus& scheduler,
                           const UsbSidDeviceSettings* device = nullptr);

// For the status bar when a tune starts on chips that aren't its own: "HardSID: SID 1
// (8580) plays on the 6581 in socket 1." and "SID 3 isn't played: no socket is left for
// it." Empty when every SID has a socket of its model, and with no tune.
std::string sidOutPlanWarning(const sidout::SchedulerStatus& scheduler);

// For the status bar when an open unit was lost (SidOutStatus::losses moved; DESIGN §7.3,
// "Failures as built"), by what the service says now: "HardSID unplugged: plug it in
// again, or switch it off if a note still sounds." `paused`: the player was paused for it.
std::string sidOutLossNotice(const sidout::SidOutStatus& status, bool paused);
// And when the unit is open again afterwards. `resumed`: the player plays again.
std::string sidOutBackNotice(bool resumed);
// The pause rule for a lost unit: the player pauses only when nothing else is audible.
// `localAudible`: "Play through this computer" is on and a real audio device is open (not
// the null device, and not none).
bool pauseOnSidOutLoss(bool playing, bool localAudible, bool ultimateActive);

// What the app does about a lost unit, once a loop (DESIGN §7.3, "Failures as built").
// Pure logic, so the rule is tested without a player or a unit.
// - A loss gets its notice, and pauses the player by the rule above.
// - When the unit is open again, a notice says so, and the player plays on if the pause
//   was this policy's and still holds: any play, stop or load since makes it the user's.
// - With no entry ticked nothing is waited for; a tune this paused stays paused.
class SidOutLossPolicy {
public:
    struct Action {
        bool pause = false;
        bool resume = false;
        std::string notice;  // for the status bar; empty: none
        bool operator==(const Action&) const = default;
    };

    // `active`: an entry is ticked. `playing` and `paused`: the player's state now.
    Action update(const sidout::SidOutStatus& status, bool active, bool playing, bool paused,
                  bool localAudible, bool ultimateActive);

private:
    enum class Pause : std::uint8_t { None, Asked, Held };
    std::uint64_t losses_ = 0;  // SidOutStatus::losses as of the last notice
    bool lost_ = false;         // a loss was noticed and the unit isn't open again
    Pause pause_ = Pause::None; // asked of the player, then seen in its state
};

// A test's result stays after the row's state for this long (user request, 2026-10-12).
inline constexpr std::chrono::seconds usbSidTestNoteTime{30};

// `status` is null before the service exists. `driver` names the entry that has the
// unit, for a Waiting one. `sinceTest`: how long ago the last test's result came, for
// testNote; a test that still runs shows whatever it is.
UsbSidRowText describeUsbSidRow(const UsbSidDeviceSettings& device, UsbSidRole role,
                                std::string_view driver, const sidout::SidOutStatus* status,
                                std::chrono::nanoseconds sinceTest = {});

// A line of the entry's Debug window (#342): "Queue" and "98 ms".
struct UsbSidDebugValue {
    std::string name;
    std::string value;
    bool operator==(const UsbSidDebugValue&) const = default;
};

// What a value says that there is none of.
inline constexpr const char* usbSidDebugNone = "\xE2\x80\x93"; // en dash

// Everything the service says of the entry's unit, one value a line: the row's state and
// texts, the entry's clock, the tune's plan, the queue, drift and trim, and every counter.
// The lines are the same in every state, so the table doesn't jump: what only a unit that
// is open has (the plan, the measured clock, the queue) is usbSidDebugNone otherwise, and
// so are the service's own figures for an entry it doesn't drive. Arguments as for
// describeUsbSidRow().
std::vector<UsbSidDebugValue> describeUsbSidDebug(const UsbSidDeviceSettings& device,
                                                  UsbSidRole role, std::string_view driver,
                                                  const sidout::SidOutStatus* status);

// The Debug window's values move without a change of state (the queue, the counters, the
// measured clock), and nothing else asks for a frame then: a paused tune's queue drains
// unseen. While the window shows other values than the unit has now, it is drawn again
// this much later, and again until a look finds nothing new.
inline constexpr std::chrono::milliseconds usbSidDebugRefreshTime{250};

// When to draw the Debug window again, asked once a loop. Pure logic, so the rule is
// tested without a window: one frame outstanding at a time, and none while the values
// stand still or the window is closed.
class UsbSidDebugRefresh {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    // `stale`: the window is open and the last frame's values aren't the unit's now.
    // The time to ask a frame for, if one is to be asked for.
    std::optional<TimePoint> update(bool stale, TimePoint now);

private:
    std::optional<TimePoint> at_;  // the frame asked for and not due yet
};

// `status` and `driver` as for describeUsbSidRow().
UsbSidStatusItem describeUsbSidStatus(const UsbSidDeviceSettings& device, UsbSidRole role,
                                      std::string_view driver,
                                      const sidout::SidOutStatus* status);

// "Automatic", then every socket with a chip. A "Play on" that names a socket without one
// is listed too, as what it is, so the menu shows what is set.
std::vector<UsbSidPlayOnChoice> usbSidPlayOnChoices(const UsbSidDeviceSettings& device);

// "defaults: 6581 on socket 1; 2SID 8580 on sockets 4+1", for the log; "no defaults" with
// none that applies.
std::string usbSidDefaultsText(const UsbSidDeviceSettings& device);

// The entries after the Output tab changed them: a new one (no id) gets an id that no
// entry of either list has, and so does the SID of every socket that has a chip and no id
// yet (a SID's id is given once and kept, also while its socket is set to "not used").
// A default that names a SID by its socket ("#2") gets that SID's id, or is cleared when
// the socket has no chip. Every clock offset is brought into range. `taken` holds the other list's ids; `random`
// gives the candidates. True when it changed anything.
bool finishUsbSidDevices(std::vector<UsbSidDeviceSettings>& devices,
                         const std::vector<std::string>& taken, unsigned (*random)());

// The SID collection kept whole after the entries changed (#315): every named SID once,
// fitted or spare. A SID fitted in two sockets stays in the one that didn't have it
// `before` (where it was just put) and leaves the other; a fitted SID leaves the spares;
// one that was fitted before and is in no socket now (taken out, its socket set to "not
// used", its entry removed) becomes a spare, with its name, notes and model. A socket set
// to "not used" keeps no SID.
void keepUsbSidCollection(const std::vector<UsbSidDeviceSettings>& before,
                          std::vector<UsbSidDeviceSettings>& devices, std::vector<UsbSidSpare>& spares);

} // namespace flipsid
