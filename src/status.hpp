#pragma once

#include "packet.hpp"

#include <cstdint>
#include <string>

namespace minecraft {

inline constexpr std::int32_t kMinecraftProtocolVersion = 767;

struct Handshake {
    std::int32_t protocol_version;
    std::string server_address;
    std::uint16_t server_port;
    std::int32_t next_state;
};

[[nodiscard]] Handshake parse_handshake(const Packet& packet);
[[nodiscard]] std::string make_status_json();
[[nodiscard]] Bytes make_status_response_packet();
[[nodiscard]] std::int64_t parse_ping(const Packet& packet);
[[nodiscard]] Bytes make_pong_packet(std::int64_t timestamp);

}  // namespace minecraft
