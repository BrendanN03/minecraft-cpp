#pragma once

#include "packet.hpp"

#include <array>
#include <compare>

namespace minecraft {

inline constexpr std::int32_t kSpawnTeleportId = 1;
inline constexpr std::int32_t kViewDistance = 2;

struct ChunkPosition {
    std::int32_t x;
    std::int32_t z;

    auto operator<=>(const ChunkPosition&) const = default;
};

inline constexpr ChunkPosition kSpawnChunk{0, 0};

struct PlayerMovement {
    double x;
    double y;
    double z;
    float yaw{};
    float pitch{};
    bool on_ground{};
};

[[nodiscard]] std::array<Bytes, 5> make_world_registries();
[[nodiscard]] std::array<Bytes, 6> make_world_entry_packets();
[[nodiscard]] Bytes make_chunk_center(ChunkPosition position);
[[nodiscard]] Bytes make_flat_chunk(ChunkPosition position);
[[nodiscard]] Bytes make_forget_chunk(ChunkPosition position);
[[nodiscard]] Bytes make_chunk_batch_start();
[[nodiscard]] Bytes make_chunk_batch_finished(std::int32_t count);
void expect_chunk_batch_received(const Packet& packet);
[[nodiscard]] PlayerMovement spawn_player_movement();
[[nodiscard]] PlayerMovement parse_player_movement(const Packet& packet, PlayerMovement previous);
[[nodiscard]] ChunkPosition player_chunk(const PlayerMovement& movement);
[[nodiscard]] Bytes make_play_keep_alive(std::int64_t id);
void expect_spawn_confirmation(const Packet& packet);
[[nodiscard]] std::int64_t parse_keep_alive_reply(const Packet& packet);

}  // namespace minecraft
