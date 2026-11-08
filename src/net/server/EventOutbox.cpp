// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/server/EventOutbox.hpp"

#include "core/Log.hpp"

#include <algorithm>

namespace kr::net {

void EventOutbox::countOverflow(const char* why)
{
    // One line per outbox is enough: the counter has the rest, and a stalled client could otherwise fill the log.
    if (overflow_ == 0)
        KR_LOG_WARN("event outbox gave up on an event (%s); further ones are only counted", why);
    ++overflow_;
}

void EventOutbox::push(const sim::SimEvent& e)
{
    if (count_ == entries_.size()) {
        // The oldest event is the likeliest to be stale already, and the newest is the one the client has not heard.
        std::move(entries_.begin() + 1, entries_.end(), entries_.begin());
        --count_;
        countOverflow("outbox full");
    }
    Entry& slot = entries_[count_++];
    slot = Entry{};
    slot.event = e;
    slot.seq = nextSeq_++;
    highWater_ = std::max(highWater_, count_);
}

void EventOutbox::dropTooOld(sim::Tick snapshotTick)
{
    const auto tooOld = [snapshotTick](const Entry& entry) {
        // Wrapping unsigned subtraction read as signed: an event stamped after the snapshot has a negative age and is
        // never old.
        const auto age = static_cast<int32_t>(snapshotTick - entry.event.tick);
        return age > kMaxEventAgeTicks;
    };
    const auto first = entries_.begin();
    const auto end = first + static_cast<std::ptrdiff_t>(count_);
    const auto newEnd = std::remove_if(first, end, tooOld);
    const auto dropped = static_cast<size_t>(end - newEnd);
    for (size_t i = 0; i < dropped; ++i)
        countOverflow("older than the wire's age field");
    count_ -= dropped;
}

int EventOutbox::dueEvents(sim::Tick snapshotTick, int64_t nowUs, std::span<sim::SimEvent, kMaxEventsPerSnapshot> out)
{
    dropTooOld(snapshotTick);

    const int64_t timeout = resendTimeoutUs();
    int n = 0;
    // Two passes keep never-sent events ahead of resends while each group stays in push order: a resend's first copy
    // may well have arrived, so the client is likelier to be waiting for an event it has not seen at all.
    for (const bool resends : {false, true}) {
        for (size_t i = 0; i < count_ && n < kMaxEventsPerSnapshot; ++i) {
            const Entry& entry = entries_[i];
            if (entry.sent != resends || (resends && nowUs - entry.lastSentUs < timeout))
                continue;
            out[static_cast<size_t>(n)] = entry.event;
            lastDue_[static_cast<size_t>(n)] = entry.seq;
            ++n;
        }
    }
    lastDueCount_ = n;
    return n;
}

EventOutbox::Entry* EventOutbox::findBySeq(uint64_t seq)
{
    // Entries are in ascending seq, so a lookup is a binary search.
    const auto first = entries_.begin();
    const auto end = first + static_cast<std::ptrdiff_t>(count_);
    const auto it = std::lower_bound(first, end, seq, [](const Entry& entry, uint64_t s) { return entry.seq < s; });
    return it != end && it->seq == seq ? &*it : nullptr;
}

EventOutbox::SnapshotRecord* EventOutbox::recordSnapshot(sim::Tick tick, int64_t nowUs)
{
    for (SnapshotRecord& record : records_) {
        // A snapshot marked twice keeps its first send time: the ack answers the first copy.
        if (record.valid && record.tick == tick)
            return &record;
    }
    SnapshotRecord& slot = records_[nextRecord_];
    nextRecord_ = (nextRecord_ + 1) % records_.size();
    slot = SnapshotRecord{tick, nowUs, true, false};
    return &slot;
}

void EventOutbox::markSent(sim::Tick snapshotTick, int64_t nowUs, int count)
{
    recordSnapshot(snapshotTick, nowUs);

    const int carried = std::clamp(count, 0, lastDueCount_);
    for (int i = 0; i < carried; ++i) {
        // Looked up by seq, not by position: a push that overflowed or an ack since dueEvents has moved the entries.
        Entry* entry = findBySeq(lastDue_[static_cast<size_t>(i)]);
        if (entry == nullptr)
            continue;
        if (entry->sent)
            ++resent_;
        entry->sent = true;
        entry->lastSentUs = nowUs;
        const auto known = entry->carriers.begin();
        const auto knownEnd = known + entry->carrierCount;
        if (std::find(known, knownEnd, snapshotTick) == knownEnd) {
            entry->carriers[entry->nextCarrier] = snapshotTick;
            entry->nextCarrier = static_cast<uint8_t>((entry->nextCarrier + 1) % kCarriers);
            entry->carrierCount = static_cast<uint8_t>(std::min<size_t>(entry->carrierCount + 1u, kCarriers));
        }
    }
    lastDueCount_ = 0;
}

void EventOutbox::sampleRtt(sim::Tick ackedSnapshot, int64_t nowUs)
{
    for (SnapshotRecord& record : records_) {
        if (!record.valid || record.tick != ackedSnapshot)
            continue;
        if (record.sampled)
            return;
        record.sampled = true;
        // A clock that stepped back must not give a negative time.
        const int64_t rtt = std::max<int64_t>(nowUs - record.sentUs, 0);
        if (!haveRtt_) {
            srttUs_ = rtt;
            haveRtt_ = true;
        } else {
            srttUs_ += (rtt - srttUs_) / 8;
        }
        return;
    }
}

void EventOutbox::onAck(sim::Tick ackedSnapshot, int64_t nowUs)
{
    sampleRtt(ackedSnapshot, nowUs);

    const auto carriedByAcked = [ackedSnapshot](const Entry& entry) {
        const auto known = entry.carriers.begin();
        return std::find(known, known + entry.carrierCount, ackedSnapshot) != known + entry.carrierCount;
    };
    const auto first = entries_.begin();
    const auto end = first + static_cast<std::ptrdiff_t>(count_);
    // remove_if keeps the survivors in order, which is what keeps entries_ in push order.
    count_ = static_cast<size_t>(std::remove_if(first, end, carriedByAcked) - first);
}

void EventOutbox::clear()
{
    count_ = 0;
    lastDueCount_ = 0;
    records_ = {};
    nextRecord_ = 0;
    srttUs_ = kInitialRttUs;
    haveRtt_ = false;
}

} // namespace kr::net
