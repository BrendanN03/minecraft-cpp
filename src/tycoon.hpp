#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace tycoon {

enum class Material { dirt, clay, wool };

struct Tier {
    Material material;
    std::string_view name;
    std::int32_t payout;
    std::int32_t price;
};

// One run of the game. This code has no dependency on sockets or Minecraft packets.
class Progress {
public:
    [[nodiscard]] std::int32_t balance() const { return balance_; }
    [[nodiscard]] const Tier& current() const;
    [[nodiscard]] const Tier* next() const;
    void mine();
    bool buy_next();

private:
    std::int32_t balance_{};
    std::size_t tier_{};
};

}  // namespace tycoon
