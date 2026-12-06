#include "tycoon.hpp"

#include <algorithm>
#include <array>
#include <limits>

namespace tycoon {
namespace {

constexpr std::array tiers{
    Tier{Material::dirt, "Dirt", 1, 0},
    Tier{Material::clay, "Clay", 3, 10},
    Tier{Material::wool, "Wool", 8, 30},
};

}  // namespace

const Tier& Progress::current() const {
    return tiers[tier_];
}

const Tier* Progress::next() const {
    return tier_ + 1 < tiers.size() ? &tiers[tier_ + 1] : nullptr;
}

void Progress::mine() {
    const auto payout = current().payout;
    balance_ = std::min(balance_, std::numeric_limits<std::int32_t>::max() - payout) + payout;
}

bool Progress::buy_next() {
    const auto* tier = next();
    if (tier == nullptr || balance_ < tier->price) {
        return false;
    }
    balance_ -= tier->price;
    ++tier_;
    return true;
}

}  // namespace tycoon
