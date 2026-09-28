// SPDX-License-Identifier: GPL-2.0-or-later

#include "file_dialogs.h"

#include <cstdint>

namespace flipsid {

FileDialogGate::Ticket FileDialogGate::open()
{
    if (holder_.load() != none) {
        return none;
    }
    Ticket next = last_ >= maxTicket ? 1 : last_ + 1;
    Ticket expected = none;
    if (!holder_.compare_exchange_strong(expected, next)) {
        return none;
    }
    last_ = next;
    return next;
}

bool FileDialogGate::release(Ticket ticket)
{
    if (ticket == none) {
        return false;
    }
    return holder_.compare_exchange_strong(ticket, none);
}

void* packDialogUserdata(FileDialogGate::Ticket ticket, std::uint8_t purpose)
{
    const auto packed = (static_cast<std::uintptr_t>(ticket & FileDialogGate::maxTicket) << 8) |
                        purpose;
    return reinterpret_cast<void*>(packed);
}

FileDialogGate::Ticket dialogTicket(void* userdata)
{
    return static_cast<FileDialogGate::Ticket>(
        (reinterpret_cast<std::uintptr_t>(userdata) >> 8) & FileDialogGate::maxTicket);
}

std::uint8_t dialogPurpose(void* userdata)
{
    return static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(userdata) & 0xFF);
}

} // namespace flipsid
