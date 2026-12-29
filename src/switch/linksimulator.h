// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <random>
#include <vector>

namespace PlasmaVm
{

/// How bad a cable is in one direction (NET-31). All zero is a perfect one.
struct LinkQuality {
    static constexpr unsigned MaxDelayMs = 10000;
    static constexpr unsigned AllLost = 1000;
    static constexpr unsigned MinRateKbit = 8;
    static constexpr unsigned MaxRateKbit = 10'000'000;

    unsigned delayMs = 0;
    /// The delay of each frame is at most so much shorter or longer.
    unsigned jitterMs = 0;
    /// Of a thousand frames, how many get lost.
    unsigned lossPerMille = 0;
    /// 0 for no limit.
    unsigned rateKbit = 0;

    [[nodiscard]] bool isValid() const
    {
        return delayMs <= MaxDelayMs && jitterMs <= delayMs && lossPerMille <= AllLost && (rateKbit == 0 || (rateKbit >= MinRateKbit && rateKbit <= MaxRateKbit));
    }

    friend bool operator==(const LinkQuality &, const LinkQuality &) = default;
};

/// One direction of a bad cable, without a clock of its own. Frames go in with the present time and
/// come out in the same order when they are due.
class LinkSimulator
{
public:
    using Time = std::chrono::nanoseconds;
    using Frame = std::vector<std::uint8_t>;

    /// What can be on its way (NET-32).
    static constexpr std::size_t MaxQueued = 4UL * 1024 * 1024;
    /// How long a frame waits at most for the frames before it, because of the rate. A real switch
    /// has a small buffer too; with a large one a slow link would have a delay of many seconds.
    static constexpr Time MaxWait = std::chrono::milliseconds(200);

    explicit LinkSimulator(std::uint32_t seed);

    /// Frames that are on their way already stay as they are.
    void setQuality(const LinkQuality &quality);
    /// Whether frames have to go through here. Also when the cable is good again but frames of
    /// before are still on their way, so that the order stays.
    [[nodiscard]] bool isActive() const;

    /// False when the frame got lost.
    bool push(Frame frame, Time now);
    /// The next frame that is due.
    [[nodiscard]] std::optional<Frame> pop(Time now);
    /// When there is something to do again.
    [[nodiscard]] std::optional<Time> nextDue() const;
    [[nodiscard]] std::size_t queuedBytes() const;

private:
    struct Waiting {
        Time due{};
        Frame frame;
    };

    LinkQuality m_quality;
    std::deque<Waiting> m_queue;
    std::size_t m_queuedBytes = 0;
    /// Until when the frames before this one take up the line.
    Time m_busyUntil{};
    std::minstd_rand m_random;
};

} // namespace PlasmaVm
