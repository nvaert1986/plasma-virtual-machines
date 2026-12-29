// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "launcher/agentstream.h"

#include <algorithm>

namespace PlasmaVm
{

namespace
{

constexpr std::uint32_t LastPort = 2;

std::uint32_t number(std::span<const std::uint8_t> bytes)
{
    std::uint32_t value = 0;
    for (std::size_t i = 4; i > 0; --i) {
        value = (value << 8U) | bytes[i - 1];
    }
    return value;
}

/// Moves what fits from @p data to the part of @p header after @p filled.
void fill(std::span<std::uint8_t> header, std::size_t &filled, std::span<const std::uint8_t> &data)
{
    const std::size_t count = std::min(header.size() - filled, data.size());
    std::ranges::copy(data.first(count), header.subspan(filled).begin());
    filled += count;
    data = data.subspan(count);
}

} // namespace

void AgentStream::reset()
{
    m_chunkBytes = 0;
    m_messageBytes = 0;
    m_chunkLeft = 0;
    m_messageLeft = 0;
}

void AgentStream::receive(std::span<const std::uint8_t> data)
{
    while (!data.empty()) {
        if (m_chunkBytes < ChunkHeader) {
            fill(m_chunk, m_chunkBytes, data);
            if (m_chunkBytes < ChunkHeader) {
                return;
            }
            const std::span<const std::uint8_t> header(m_chunk);
            const std::uint32_t port = number(header);
            m_chunkLeft = number(header.subspan(4));
            if (port > LastPort || m_chunkLeft > MaxChunk) {
                reset();
                return;
            }
        } else {
            const std::size_t count = std::min(m_chunkLeft, data.size());
            if (!receivePart(data.first(count))) {
                reset();
                return;
            }
            m_chunkLeft -= count;
            data = data.subspan(count);
        }
        if (m_chunkLeft == 0) {
            m_chunkBytes = 0;
            if (m_messageBytes == MessageHeader && m_messageLeft == 0) {
                m_messageBytes = 0;
            }
        }
    }
}

bool AgentStream::receivePart(std::span<const std::uint8_t> part)
{
    if (m_messageBytes < MessageHeader) {
        fill(m_message, m_messageBytes, part);
        if (m_messageBytes < MessageHeader) {
            return true;
        }
        m_messageLeft = number(std::span<const std::uint8_t>(m_message).last(4));
        if (m_messageLeft > MaxMessage) {
            return false;
        }
    }
    // Anything after the end of a message belongs to the chunk, and to nothing else.
    m_messageLeft -= std::min(m_messageLeft, part.size());
    return true;
}

std::vector<std::uint8_t> AgentStream::completion() const
{
    if (isBetweenMessages()) {
        return {};
    }
    if (m_chunkBytes == ChunkHeader) {
        return std::vector<std::uint8_t>(m_chunkLeft);
    }
    if (m_chunkBytes > 0) {
        return std::vector<std::uint8_t>(ChunkHeader - m_chunkBytes);
    }
    const std::size_t left = m_messageBytes < MessageHeader ? MessageHeader - m_messageBytes : m_messageLeft;
    const std::size_t size = std::min<std::size_t>(left, MaxChunk);
    return {1, 0, 0, 0, static_cast<std::uint8_t>(size & 0xFFU), static_cast<std::uint8_t>(size >> 8U), 0, 0};
}

} // namespace PlasmaVm
