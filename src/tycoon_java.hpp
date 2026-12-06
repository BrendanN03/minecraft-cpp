#pragma once

#include "tycoon.hpp"
#include "world.hpp"

namespace minecraft {

// Serverbound Play packets in Java 1.21.1.
inline constexpr std::int32_t kPlayerActionPacketId = 0x24;
inline constexpr std::int32_t kUseItemOnPacketId = 0x38;

// The Java test server gives each connection its own single-player run.
class JavaTycoon {
public:
    [[nodiscard]] std::array<Bytes, 4> introduction() const;
    [[nodiscard]] std::vector<Bytes> dig(const Packet& packet, const PlayerMovement& player);
    [[nodiscard]] std::vector<Bytes> use_block(const Packet& packet, const PlayerMovement& player);

private:
    tycoon::Progress progress_;
    bool mining_target_active_{};
    std::int32_t last_sequence_{-1};
};

}  // namespace minecraft
