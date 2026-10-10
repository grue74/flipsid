// SPDX-License-Identifier: GPL-2.0-or-later
//
// USB SID hardware as an output (DESIGN §7.3, #262): the lifecycle of the SID-out service.
// Nothing of it exists until a HardSID entry is ticked: no USB host, no service thread, no
// stream, and no write tee in the player's sessions. From then on the service stays until
// quit, so ticking and unticking mid-tune costs no restart. The Output tab's rows, the
// editor and the health line are the list task's (#309); the service logs what it does.

#include "app.h"
#include "sid_out_config.h"

#include <flipsid/hardsid/provider.h>
#include <flipsid/log/log.h>

namespace flipsid {

void App::applySidOutDevices()
{
    SidOutChoice choice = chooseSidOut(settings_.usbSidDevices);
    if (!sidOut_) {
        if (!choice.config.active || !player_) {
            return;
        }
        logInfo("sid out: starting the service for %s", choice.config.name.c_str());
        sidOut_ = std::make_unique<sidout::SidOutService>(hardsid::makeHardSidProvider());
        sidOut_->start();
        // New sessions get the write tee; one that is playing is recreated where it is.
        player_->attachSidStream(&sidOut_->stream());
    }
    for (const std::string& name : choice.notDriven) {
        logWarn("sid out: %s is ticked too, but one unit plays at a time: %s does", name.c_str(),
                choice.config.name.c_str());
    }
    sidOutActive_ = choice.config.active;
    sidOut_->setConfig(choice.config);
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
