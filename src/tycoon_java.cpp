#include "tycoon_java.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <string_view>

namespace minecraft {
namespace {

constexpr char kObjective[] = "mining_tycoon";
// Clientbound Play packets in Java 1.21.1.
constexpr std::int32_t kBlockUpdatePacketId = 0x09;
constexpr std::int32_t kBlockChangedAckPacketId = 0x05;
constexpr std::int32_t kSystemChatPacketId = 0x6C;
constexpr std::int32_t kSetObjectivePacketId = 0x5E;
constexpr std::int32_t kSetDisplayObjectivePacketId = 0x57;
constexpr std::int32_t kSetScorePacketId = 0x61;

enum class DigAction : std::int32_t {
    start = 0,
    abort = 1,
    finish = 2,
    drop_item_stack = 3,
    drop_item = 4,
    release_use_item = 5,
    swap_held_items = 6,
};

// Java 1.21.1 block state IDs. The shared economy uses the Material enum.
std::int32_t block_state(tycoon::Material material) {
    switch (material) {
        case tycoon::Material::dirt: return java_block_state(terrain::Block::dirt);
        case tycoon::Material::clay: return 5798;
        case tycoon::Material::wool: return 2047;
    }
    throw ProtocolError("unknown mining material");
}

std::int32_t signed_field(std::uint64_t bits, unsigned width) {
    const auto modulus = std::uint32_t{1} << width;
    const auto field = static_cast<std::int32_t>(bits & (modulus - 1));
    return bits & (modulus >> 1) ? field - static_cast<std::int32_t>(modulus) : field;
}

terrain::BlockPosition read_position(BufferReader& reader) {
    const auto bits = static_cast<std::uint64_t>(reader.read_long());
    return {signed_field(bits >> 38, 26), signed_field(bits, 12), signed_field(bits >> 12, 26)};
}

Bytes block_update(terrain::BlockPosition position, std::int32_t state) {
    Bytes payload;
    // Position packs X, Z, and Y into 26, 26, and 12 signed bits, respectively.
    const auto x = static_cast<std::int64_t>(position.x) & 0x3FFFFFF;
    const auto z = static_cast<std::int64_t>(position.z) & 0x3FFFFFF;
    const auto y = static_cast<std::int64_t>(position.y) & 0xFFF;
    const auto bits = (static_cast<std::uint64_t>(x) << 38) |
                      (static_cast<std::uint64_t>(z) << 12) | static_cast<std::uint64_t>(y);
    write_long(payload, std::bit_cast<std::int64_t>(bits));
    write_var_int(payload, state);
    return frame_packet(kBlockUpdatePacketId, payload);
}

Bytes acknowledge(std::int32_t sequence) {
    Bytes payload;
    write_var_int(payload, sequence);
    return frame_packet(kBlockChangedAckPacketId, payload);
}

void write_plain_component(Bytes& payload, std::string_view label) {
    write_byte(payload, 0x08);  // Unnamed network NBT TAG_String.
    write_unsigned_short(payload, static_cast<std::uint16_t>(label.size()));
    payload.insert(payload.end(), label.begin(), label.end());
}

Bytes system_chat(std::string_view message) {
    Bytes payload;
    write_plain_component(payload, message);
    write_byte(payload, 0);  // Show the message in chat instead of the action bar.
    return frame_packet(kSystemChatPacketId, payload);
}

Bytes create_objective() {
    Bytes payload;
    write_string(payload, kObjective);
    write_byte(payload, 0);  // Add objective.
    write_plain_component(payload, "Mining Tycoon");
    write_var_int(payload, 0);  // Integer render type.
    write_byte(payload, 0);  // Default number format.
    return frame_packet(kSetObjectivePacketId, payload);
}

Bytes show_objective() {
    Bytes payload;
    write_var_int(payload, 1);  // Sidebar.
    write_string(payload, kObjective);
    return frame_packet(kSetDisplayObjectivePacketId, payload);
}

Bytes wallet(const tycoon::Progress& progress) {
    Bytes payload;
    write_string(payload, "mining_balance");
    write_string(payload, kObjective);
    write_var_int(payload, progress.balance());
    write_byte(payload, 1);  // Custom display name.
    const auto& tier = progress.current();
    write_plain_component(payload, std::string(tier.name) + " (+$" + std::to_string(tier.payout) + ")");
    write_byte(payload, 1);  // Custom number format.
    write_var_int(payload, 2);  // Fixed text.
    write_plain_component(payload, "$" + std::to_string(progress.balance()));
    return frame_packet(kSetScorePacketId, payload);
}

bool can_reach_mine(const PlayerMovement& player, terrain::BlockPosition target) {
    if (target != terrain::kMiningBlock || player.y < target.y) {
        return false;
    }
    const auto distance = [](double eye, int edge) {
        return eye - std::clamp(eye, static_cast<double>(edge), edge + 1.0);
    };
    const double dx = distance(player.x, target.x);
    const double dy = distance(player.y + 1.62, target.y);
    const double dz = distance(player.z, target.z);
    return dx * dx + dy * dy + dz * dz <= 4.5 * 4.5;
}

}  // namespace

std::array<Bytes, 4> JavaTycoon::introduction() const {
    return {create_objective(), wallet(progress_), show_objective(),
            system_chat("Mine the raised Dirt block. Right-click it to upgrade.")};
}

std::vector<Bytes> JavaTycoon::dig(const Packet& packet, const PlayerMovement& player) {
    BufferReader reader(packet.payload);
    const auto action = static_cast<DigAction>(reader.read_var_int());
    const auto position = read_position(reader);
    const auto face = reader.read_byte();
    const auto sequence = reader.read_var_int();
    if (action < DigAction::start || action > DigAction::swap_held_items ||
        face > 5 || sequence < 0 || !reader.empty()) {
        throw ProtocolError("invalid player action");
    }

    if (action == DigAction::abort) {  // Abort can arrive without a prediction sequence.
        if (position == terrain::kMiningBlock) {
            mining_target_active_ = false;
        }
        return {};
    }
    if (action > DigAction::finish || sequence <= last_sequence_) {
        return {};
    }
    last_sequence_ = sequence;

    if (action == DigAction::start) {
        mining_target_active_ = can_reach_mine(player, position);
        return {acknowledge(sequence)};
    }

    const bool mine = position == terrain::kMiningBlock;
    const bool earned = mining_target_active_ && can_reach_mine(player, position);
    // While attack stays held, Java 1.21.1 can finish the regenerated block again
    // without a new start. Each finish still needs a fresh prediction sequence.
    mining_target_active_ = earned;
    if (earned) {
        progress_.mine();
    }

    // The Java client predicts that the finished block disappears. Send the
    // authoritative block before the ACK so the client restores it immediately.
    const auto state = mine ? block_state(progress_.current().material) : java_block_state(terrain::block_at(position));
    std::vector<Bytes> reply{block_update(position, state), acknowledge(sequence)};
    if (earned) {
        reply.push_back(wallet(progress_));
    }
    return reply;
}

std::vector<Bytes> JavaTycoon::use_block(const Packet& packet, const PlayerMovement& player) {
    BufferReader reader(packet.payload);
    const auto hand = reader.read_var_int();
    const auto position = read_position(reader);
    const auto face = reader.read_var_int();
    const auto x = reader.read_float();
    const auto y = reader.read_float();
    const auto z = reader.read_float();
    const auto inside_block = reader.read_byte();
    const auto sequence = reader.read_var_int();
    if (hand < 0 || hand > 1 || face < 0 || face > 5 || !std::isfinite(x) ||
        !std::isfinite(y) || !std::isfinite(z) || inside_block > 1 || sequence < 0 || !reader.empty()) {
        throw ProtocolError("invalid block interaction");
    }
    if (sequence <= last_sequence_) {
        return {};
    }
    last_sequence_ = sequence;

    if (hand != 0 || !can_reach_mine(player, position)) {
        return {acknowledge(sequence)};
    }
    const auto* next = progress_.next();
    if (next == nullptr) {
        return {acknowledge(sequence), system_chat("You reached the final block tier.")};
    }
    if (!progress_.buy_next()) {
        return {acknowledge(sequence),
                system_chat(std::string(next->name) + " costs $" + std::to_string(next->price) + ".")};
    }

    // Upgrading replaces the material in place, so the client can keep mining
    // the same target without sending a new start.
    return {block_update(position, block_state(progress_.current().material)),
            acknowledge(sequence), wallet(progress_),
            system_chat(std::string(progress_.current().name) + " unlocked!")};
}

}  // namespace minecraft
