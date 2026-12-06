#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace terrain {

struct BlockPosition {
    std::int32_t x;
    std::int32_t y;
    std::int32_t z;

    bool operator==(const BlockPosition&) const = default;
};

enum class Block { air, bedrock, dirt, grass };

inline constexpr int kWidth = 16;
inline constexpr int kMinY = -64;
inline constexpr std::array kLayers{Block::bedrock, Block::dirt, Block::dirt, Block::grass};
inline constexpr int kGroundHeight = static_cast<int>(kLayers.size());
inline constexpr BlockPosition kSpawnBlock{kWidth / 2, kMinY + kGroundHeight, kWidth / 2};
inline constexpr BlockPosition kMiningBlock{kSpawnBlock.x, kSpawnBlock.y, kSpawnBlock.z + 3};

[[nodiscard]] constexpr bool contains_horizontal(double x, double z) {
    return x >= 0 && x < kWidth && z >= 0 && z < kWidth;
}

// Number of solid blocks above the base of the platform in this column.
[[nodiscard]] constexpr int column_height(int x, int z) {
    if (!contains_horizontal(x, z)) {
        return 0;
    }
    return kGroundHeight + (x == kMiningBlock.x && z == kMiningBlock.z);
}

[[nodiscard]] constexpr Block block_at(BlockPosition position) {
    if (position.y < kMinY || position.y >= kMinY + column_height(position.x, position.z)) {
        return Block::air;
    }
    if (position.y == kMiningBlock.y) {
        return Block::dirt;
    }
    return kLayers[static_cast<std::size_t>(position.y - kMinY)];
}

}  // namespace terrain
