// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "switch/linksimulator.h"

#include <algorithm>
#include <utility>

namespace PlasmaVm
{

LinkSimulator::LinkSimulator(std::uint32_t seed)
    : m_random(seed)
{
}

void LinkSimulator::setQuality(const LinkQuality &quality)
{
    m_quality = quality;
    if (quality.rateKbit == 0) {
        m_busyUntil = Time{};
    }
}

bool LinkSimulator::isActive() const
{
    return m_quality != LinkQuality{} || !m_queue.empty();
}

bool LinkSimulator::push(Frame frame, Time now)
{
    if (m_quality.lossPerMille != 0 && std::uniform_int_distribution<unsigned>(1, LinkQuality::AllLost)(m_random) <= m_quality.lossPerMille) {
        return false;
    }
    const Time start = std::max(now, m_busyUntil);
    if (start - now > MaxWait || m_queuedBytes + frame.size() > MaxQueued) {
        return false;
    }
    Time due = start;
    if (m_quality.rateKbit != 0) {
        // Bits divided by thousands of bits in a second are milliseconds.
        due += Time(static_cast<Time::rep>(frame.size() * 8U * 1'000'000U / m_quality.rateKbit));
        m_busyUntil = due;
    }
    due += std::chrono::milliseconds(m_quality.delayMs);
    if (m_quality.jitterMs != 0) {
        const Time::rep most = Time(std::chrono::milliseconds(m_quality.jitterMs)).count();
        due += Time(std::uniform_int_distribution<Time::rep>(-most, most)(m_random));
    }
    if (!m_queue.empty()) {
        due = std::max(due, m_queue.back().due);
    }
    m_queuedBytes += frame.size();
    m_queue.push_back({due, std::move(frame)});
    return true;
}

std::optional<LinkSimulator::Frame> LinkSimulator::pop(Time now)
{
    if (m_queue.empty() || m_queue.front().due > now) {
        return std::nullopt;
    }
    Frame frame = std::move(m_queue.front().frame);
    m_queue.pop_front();
    m_queuedBytes -= frame.size();
    return frame;
}

std::optional<LinkSimulator::Time> LinkSimulator::nextDue() const
{
    return m_queue.empty() ? std::nullopt : std::optional(m_queue.front().due);
}

std::size_t LinkSimulator::queuedBytes() const
{
    return m_queuedBytes;
}

} // namespace PlasmaVm
