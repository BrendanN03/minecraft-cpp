#include "cash_chicken.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace minecraft {
namespace {

constexpr std::int32_t kChickenEntity = 2;
// Numeric IDs from the installed Minecraft Java 1.21.1 client registries.
constexpr std::int32_t kChickenType = 19;
constexpr std::int32_t kScaleAttribute = 24;
constexpr double kChickenScale = 4.0;
constexpr double kSurvivalReach = 3.0;
constexpr char kWallet[] = "cash_wallet";

WorldPosition chicken_position() {
    const auto spawn = world_spawn();
    return {spawn.x, spawn.y, spawn.z + 3.0};
}

Bytes spawn_chicken() {
    const auto position = chicken_position();
    Bytes payload;
    write_var_int(payload, kChickenEntity);
    // Stable UUID for this one entity. The client player uses a separate entity ID.
    write_long(payload, 0x51F29046571042A1);
    write_long(payload, -0x4EB17A52E31DD12A);
    write_var_int(payload, kChickenType);
    write_double(payload, position.x);
    write_double(payload, position.y);
    write_double(payload, position.z);
    write_byte(payload, 0);     // Pitch
    write_byte(payload, 128);   // Body yaw, facing the player
    write_byte(payload, 128);   // Head yaw
    write_var_int(payload, 0);  // Entity-specific spawn data
    write_unsigned_short(payload, 0);
    write_unsigned_short(payload, 0);
    write_unsigned_short(payload, 0);  // Initial velocity is zero on every axis.
    return frame_packet(0x01, payload);
}

Bytes scale_chicken() {
    Bytes payload;
    write_var_int(payload, kChickenEntity);
    write_var_int(payload, 1);  // One attribute
    write_var_int(payload, kScaleAttribute);
    write_double(payload, kChickenScale);
    write_var_int(payload, 0);  // No modifiers
    return frame_packet(0x75, payload);
}

void write_plain_component(Bytes& payload, std::string_view ascii) {
    // These short ASCII labels fit an unnamed NBT TAG_String.
    write_byte(payload, 0x08);
    write_unsigned_short(payload, static_cast<std::uint16_t>(ascii.size()));
    payload.insert(payload.end(), ascii.begin(), ascii.end());
}

Bytes create_wallet() {
    Bytes payload;
    write_string(payload, kWallet);
    write_byte(payload, 0);  // Add objective
    write_plain_component(payload, "Wallet");
    write_var_int(payload, 0);  // Integer render type
    write_byte(payload, 0);     // Each score supplies its own number format.
    return frame_packet(0x5E, payload);
}

Bytes display_wallet() {
    Bytes payload;
    write_var_int(payload, 1);  // Sidebar slot
    write_string(payload, kWallet);
    return frame_packet(0x57, payload);
}

bool read_boolean(BufferReader& reader) {
    const auto value = reader.read_byte();
    if (value > 1) {
        throw ProtocolError("invalid Play boolean");
    }
    return value != 0;
}

bool within_reach(WorldPosition feet, bool sneaking) {
    const auto position = chicken_position();
    if (feet.y < position.y - 0.1) {
        return false;  // The floor blocks attacks from below the platform.
    }
    constexpr double half_width = 0.4 * kChickenScale / 2;
    constexpr double height = 0.7 * kChickenScale;
    const double eyes_y = feet.y + (sneaking ? 1.27 : 1.62);
    // Measure from the player's eyes to the nearest point of the scaled hitbox.
    const double dx = feet.x - std::clamp(feet.x, position.x - half_width, position.x + half_width);
    const double dy = eyes_y - std::clamp(eyes_y, position.y, position.y + height);
    const double dz = feet.z - std::clamp(feet.z, position.z - half_width, position.z + half_width);
    return dx * dx + dy * dy + dz * dz <= kSurvivalReach * kSurvivalReach;
}

}  // namespace

std::array<Bytes, 5> make_cash_chicken_intro() {
    return {spawn_chicken(), scale_chicken(), create_wallet(), make_wallet_score(0), display_wallet()};
}

Bytes make_wallet_score(std::int32_t dollars) {
    Bytes payload;
    write_string(payload, "cash_balance");
    write_string(payload, kWallet);
    write_var_int(payload, dollars);
    write_byte(payload, 1);  // Custom display name
    write_plain_component(payload, "Balance");
    write_byte(payload, 1);     // Custom number format
    write_var_int(payload, 2);  // Fixed text format
    write_plain_component(payload, "$" + std::to_string(dollars));
    return frame_packet(0x61, payload);
}

WorldPosition parse_player_position(const Packet& packet) {
    BufferReader reader(packet.payload);
    const WorldPosition position{reader.read_double(), reader.read_double(), reader.read_double()};
    if (packet.id == 0x1B) {
        const float yaw = reader.read_float();
        const float pitch = reader.read_float();
        if (!std::isfinite(yaw) || !std::isfinite(pitch)) {
            throw ProtocolError("non-finite movement rotation");
        }
    }
    read_boolean(reader);  // On ground
    if (!reader.empty() || !std::isfinite(position.x) ||
        !std::isfinite(position.y) || !std::isfinite(position.z) ||
        std::abs(position.x) > 30'000'000 || std::abs(position.z) > 30'000'000 ||
        std::abs(position.y) > 20'000'000) {
        throw ProtocolError("invalid player position");
    }
    return position;
}

bool is_cash_chicken_punch(const Packet& packet, WorldPosition feet) {
    BufferReader reader(packet.payload);
    const auto target = reader.read_var_int();
    const auto action = reader.read_var_int();
    if (action != 1) {
        return false;  // Right-click interactions never pay.
    }
    const bool sneaking = read_boolean(reader);
    if (!reader.empty()) {
        throw ProtocolError("trailing bytes in entity attack");
    }
    return target == kChickenEntity && within_reach(feet, sneaking);
}

}  // namespace minecraft
