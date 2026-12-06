#pragma once

#include "packet.hpp"

#include <array>

namespace minecraft {

inline constexpr std::int32_t kSpawnTeleportId = 1;

struct WorldPosition {
    double x;
    double y;
    double z;
};

[[nodiscard]] WorldPosition world_spawn() noexcept;
[[nodiscard]] std::array<Bytes, 5> make_world_registries();
[[nodiscard]] std::array<Bytes, 9> make_world_entry_packets();
[[nodiscard]] Bytes make_play_keep_alive(std::int64_t id);
void expect_spawn_confirmation(const Packet& packet);
[[nodiscard]] std::int64_t parse_keep_alive_reply(const Packet& packet);

}  // namespace minecraft
