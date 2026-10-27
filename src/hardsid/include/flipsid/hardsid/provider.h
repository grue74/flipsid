// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The HardSID USB family as core/sidout's DeviceProvider (DESIGN §7.3, "The service as built"):
// what the SID-out service gets its unit from. It makes the USB host when the service
// first asks for a unit, on the service's thread (the IOKit host is bound to the run loop
// of the thread that uses it), finds a unit of the entry's model in the host's list, and hands out one
// HardSidOutput over one transport, which the service opens and reopens.
//
//     sidout::SidOutService service(hardsid::makeHardSidProvider());
//
// Nothing here touches USB before start(): making a provider is free.

#pragma once

#include <flipsid/hardsid/transport.h>
#include <flipsid/sidout/sid_out_service.h>

#include <functional>
#include <memory>
#include <string>

namespace flipsid::hardsid {

std::unique_ptr<sidout::DeviceProvider> makeHardSidProvider();

// The same over another host, made by `makeHost` at start() in place of createUsbHost():
// for the tests, with units of their own (two 4Us, one of them refused by the system).
using UsbHostFactory = std::function<std::unique_ptr<UsbHost>(std::string& error)>;
std::unique_ptr<sidout::DeviceProvider> makeHardSidProvider(UsbHostFactory makeHost);

} // namespace flipsid::hardsid
