#pragma once

#include "packet.hpp"
#include "terrain.hpp"

#include <array>

namespace minecraft {

inline constexpr std::int32_t kSpawnTeleportId = 1;

struct PlayerMovement {
    double x;
    double y;
    double z;
    float yaw{};
    float pitch{};
    bool on_ground{};
};

[[nodiscard]] std::array<Bytes, 5> make_world_registries();
[[nodiscard]] std::array<Bytes, 10> make_world_entry_packets();
[[nodiscard]] std::int32_t java_block_state(terrain::Block block);
[[nodiscard]] Bytes make_play_keep_alive(std::int64_t id);
void expect_spawn_confirmation(const Packet& packet);
void expect_chunk_batch_received(const Packet& packet);
[[nodiscard]] PlayerMovement spawn_player_movement();
[[nodiscard]] PlayerMovement parse_player_movement(const Packet& packet, PlayerMovement previous);
[[nodiscard]] bool is_inside_world_border(const PlayerMovement& movement);
[[nodiscard]] std::int64_t parse_keep_alive_reply(const Packet& packet);

}  // namespace minecraft
