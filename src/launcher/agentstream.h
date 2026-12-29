// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace PlasmaVm
{

/// Knows where the messages of the desktop agent begin and end in a stream, and nothing of what they
/// say. A message has a header of 20 bytes and is sent in chunks with a header of 8 bytes.
class AgentStream
{
public:
    static constexpr std::size_t ChunkHeader = 8;
    static constexpr std::size_t MessageHeader = 20;
    static constexpr std::uint32_t MaxChunk = 2048;
    static constexpr std::uint32_t MaxMessage = 64U * 1024 * 1024;

    /// Follows @p data. After something that cannot be right, the rest of @p data counts as the end of a message.
    void receive(std::span<const std::uint8_t> data);
    /// Whatever comes next is the beginning of a message.
    void reset();
    [[nodiscard]] bool isBetweenMessages() const
    {
        return m_chunkBytes == 0 && m_messageBytes == 0;
    }
    /// The next bytes that bring an unfinished message closer to its end, at most one chunk. Give them
    /// to receive() and ask again, until it is empty.
    [[nodiscard]] std::vector<std::uint8_t> completion() const;

private:
    /// Follows a part of a message. False when it cannot be right.
    [[nodiscard]] bool receivePart(std::span<const std::uint8_t> part);

    std::array<std::uint8_t, ChunkHeader> m_chunk{};
    std::array<std::uint8_t, MessageHeader> m_message{};
    std::size_t m_chunkBytes = 0;
    std::size_t m_messageBytes = 0;
    std::size_t m_chunkLeft = 0;
    std::size_t m_messageLeft = 0;
};

} // namespace PlasmaVm
