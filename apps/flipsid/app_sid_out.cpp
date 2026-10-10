// SPDX-License-Identifier: GPL-2.0-or-later
//
// USB SID hardware as an output (DESIGN §7.3, #262, #309): the lifecycle of the SID-out
// service, and what the Output tab's HardSID rows show and ask for. Nothing of it exists
// until a HardSID entry is ticked or tested: no USB host, no service thread, no stream.
// The player gets the stream, and its sessions the write tee, when an entry is first
// ticked; from then on the service stays until quit, so ticking and unticking mid-tune
// costs no restart.

#include "app.h"
#include "sid_out_config.h"

#include <flipsid/hardsid/provider.h>
#include <flipsid/log/log.h>

#include <algorithm>
#include <random>

namespace flipsid {
namespace {

unsigned randomId()
{
    static std::random_device random;
    return static_cast<unsigned>(random());
}

} // namespace

bool App::ensureSidOut()
{
    if (sidOut_) {
        return true;
    }
    if (!player_) {
        return false;
    }
    logInfo("sid out: starting the service");
    // The service's thread says when its state or a test's result changed.
    sidOut_ = std::make_unique<sidout::SidOutService>(hardsid::makeHardSidProvider(),
                                                      [this] { wake(); });
    sidOut_->start();
    return true;
}

void App::applySidOutDevices()
{
    SidOutChoice choice = chooseSidOut(settings_.usbSidDevices);
    const bool changed = sidOutDriven_ != choice.config.id;
    sidOutDriven_ = choice.config.active ? choice.config.id : std::string();
    sidOutDriver_ = choice.config.active ? choice.config.name : std::string();
    if (!sidOut_ && (!choice.config.active || !ensureSidOut())) {
        return;
    }
    if (choice.config.active && !sidOutAttached_) {
        logInfo("sid out: the player writes the stream from now on, for %s",
                choice.config.name.c_str());
        // New sessions get the write tee; one that is playing is recreated where it is.
        player_->attachSidStream(&sidOut_->stream());
        sidOutAttached_ = true;
    }
    if (changed) {
        for (const std::string& name : choice.notDriven) {
            logWarn("sid out: %s is ticked too, but one unit plays at a time: %s does",
                    name.c_str(), choice.config.name.c_str());
        }
    }
    sidOutActive_ = choice.config.active;
    sidOut_->setConfig(choice.config);
}

void App::applySidOutCommands(const ui::Commands& c)
{
    if (c.usbSidDevices) {
        changeUsbSidDevices(*c.usbSidDevices);
    }
    if (c.checkUsbSid) {
        testSidOut(*c.checkUsbSid, sidout::SidOutTestKind::Status, 0);
    }
    if (c.testUsbSidSocket) {
        testSidOut(c.testUsbSidSocket->id, sidout::SidOutTestKind::Tone, c.testUsbSidSocket->socket);
    }
}

void App::changeUsbSidDevices(std::vector<UsbSidDeviceSettings> devices)
{
    const std::vector<UsbSidDeviceSettings>& old = settings_.usbSidDevices;
    // An id is unique across both lists (settings.h).
    std::vector<std::string> taken;
    for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
        taken.push_back(device.id);
    }
    finishUsbSidDevices(devices, taken, randomId);
    for (const UsbSidDeviceSettings& device : devices) {
        const auto before = std::ranges::find(old, device.id, &UsbSidDeviceSettings::id);
        const std::string name = usbSidDisplayName(device);
        if (before == old.end()) {
            logInfo("sid out: added %s (%s)", name.c_str(), usbSidSocketsText(device).c_str());
        } else if (before->active != device.active) {
            logInfo("sid out: %s %s", name.c_str(),
                    device.active ? "is an output now" : "is no longer an output");
        } else if (before->sockets != device.sockets || before->sids != device.sids) {
            logInfo("sid out: %s: %s", name.c_str(), usbSidSocketsText(device).c_str());
        }
    }
    for (const UsbSidDeviceSettings& device : old) {
        if (std::ranges::find(devices, device.id, &UsbSidDeviceSettings::id) == devices.end()) {
            logInfo("sid out: removed %s", usbSidDisplayName(device).c_str());
        }
    }
    settings_.usbSidDevices = std::move(devices);
    settingsChanged();
    applySidOutDevices();
    scheduler_.requestFrame();
}

void App::testSidOut(const std::string& id, sidout::SidOutTestKind kind, std::uint8_t socket)
{
    const auto device = std::ranges::find(settings_.usbSidDevices, id, &UsbSidDeviceSettings::id);
    if (device == settings_.usbSidDevices.end() || !ensureSidOut()) {
        return;
    }
    sidout::SidOutTest test;
    test.kind = kind;
    test.id = device->id;
    test.name = usbSidDisplayName(*device);
    test.port = device->port;
    test.socket = socket;
    sidOut_->requestTest(test);
}

void App::updateSidOut()
{
    if (!sidOut_) {
        return;
    }
    // A copy a loop: the counters of the health line move while a tune plays, and the
    // frames that show them are the player's own.
    sidout::SidOutStatus status = sidOut_->status();
    const bool changed = status.state != sidOutStatus_.state || status.id != sidOutStatus_.id
                         || status.message != sidOutStatus_.message
                         || status.unit != sidOutStatus_.unit
                         || !(status.test == sidOutStatus_.test)
                         || status.scheduler.epoch != sidOutStatus_.scheduler.epoch
                         || !(status.scheduler.plan == sidOutStatus_.scheduler.plan);
    sidOutStatus_ = std::move(status);
    if (changed) {
        scheduler_.requestFrame();
    }
}

void App::fillSidOutView(ui::OutputView& view) const
{
    const std::vector<UsbSidDeviceSettings>& devices = settings_.usbSidDevices;
    sidOutRows_.clear();
    sidOutRows_.reserve(devices.size());
    for (const UsbSidDeviceSettings& device : devices) {
        const UsbSidRole role = !sidOutDriven_.empty() && device.id == sidOutDriven_
                                    ? UsbSidRole::Driven
                                    : device.active ? UsbSidRole::Waiting : UsbSidRole::Off;
        sidOutRows_.push_back(
            describeUsbSidRow(device, role, sidOutDriver_, sidOut_ ? &sidOutStatus_ : nullptr));
    }
    // The views point into the rows, which stay put from here on.
    sidOutViews_.clear();
    sidOutViews_.reserve(devices.size());
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const UsbSidRowText& row = sidOutRows_[i];
        ui::OutputView::UsbSidDevice item;
        item.settings = &devices[i];
        item.state = row.state;
        item.problem = row.problem;
        item.facts = row.facts;
        item.message = row.message;
        item.warnings = row.warnings;
        item.plan = row.plan;
        item.health = row.health;
        item.test = row.test;
        item.testFailed = row.testFailed;
        item.testRunning = row.testRunning;
        item.playing = row.playing;
        sidOutViews_.push_back(item);
    }
    view.usbSidDevices = sidOutViews_;
}

void App::stopSidOut()
{
    if (!sidOut_) {
        return;
    }
    logInfo("sid out: quitting (silence and close, at most about %lld ms)",
            static_cast<long long>(sidout::sidOutShutdownBudget.count()));
    // The service itself stays until the player is gone: the render thread still has its
    // stream (releaseSidOut()).
    sidOut_->shutdown();
    sidOutActive_ = false;
}

void App::releaseSidOut()
{
    sidOut_.reset();
}

bool App::sidOutActive() const
{
    return sidOut_ && sidOutActive_;
}

} // namespace flipsid
