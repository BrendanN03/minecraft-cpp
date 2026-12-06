#pragma once

#include "world.hpp"

namespace minecraft {

[[nodiscard]] std::array<Bytes, 5> make_cash_chicken_intro();
[[nodiscard]] Bytes make_wallet_score(std::int32_t dollars);
[[nodiscard]] WorldPosition parse_player_position(const Packet& packet);
[[nodiscard]] bool is_cash_chicken_punch(const Packet& packet, WorldPosition feet);

}  // namespace minecraft
