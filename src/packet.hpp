#pragma once

#include "protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace minecraft {

inline constexpr std::size_t kDefaultMaximumPacketSize = (1U << 21U) - 1U;

struct Packet {
    std::int32_t id;
    Bytes payload;
};

[[nodiscard]] Bytes frame_packet(std::int32_t packet_id, std::span<const Byte> payload);

class PacketStreamDecoder {
public:
    explicit PacketStreamDecoder(
        std::size_t maximum_packet_size = kDefaultMaximumPacketSize);

    void append(std::span<const Byte> bytes);
    [[nodiscard]] std::optional<Packet> next_packet();
    [[nodiscard]] std::size_t buffered_bytes() const noexcept;

private:
    Bytes buffer_;
    std::size_t maximum_packet_size_;
};

}  // namespace minecraft
