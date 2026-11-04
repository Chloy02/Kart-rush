// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Events.hpp"

#include <algorithm>

namespace kr::sim {

void EventBuffer::clear()
{
    *this = EventBuffer{};
}

void EventBuffer::push(const SimEvent& e)
{
    if (count < items.size()) {
        items[count] = e;
        ++count;
    } else {
        ++dropped;
    }
}

void EventBuffer::sortCanonical()
{
    // operator<=> is a total order over every field, so events that compare equal are identical bytes: the result is
    // the same whichever sort algorithm the library uses, stable or not.
    std::sort(items.begin(), items.begin() + count);
}

std::span<const SimEvent> EventBuffer::view() const
{
    return {items.data(), count};
}

} // namespace kr::sim
