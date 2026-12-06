#include "world.hpp"

#include <bit>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace minecraft {
namespace {

constexpr char kWorldId[] = "cpp_server:flat_survival";
constexpr int kWorldMinY = -64;
constexpr int kChunkSections = 24;  // Overworld y=-64 through y=319.
constexpr int kSectionWidth = 16;
constexpr int kBlocksPerLayer = kSectionWidth * kSectionWidth;
// Indices into the ground section's block palette, from bottom to top.
constexpr std::array kGroundLayers{1, 2, 2, 3};
constexpr int kGroundHeight = static_cast<int>(kGroundLayers.size());
constexpr int kSpawnY = kWorldMinY + kGroundHeight;
constexpr int kSpawnBlock = 8;
// Global block state IDs from the Minecraft 1.21.1 client registry.
constexpr std::int32_t kAirState = 0;
constexpr std::int32_t kBedrockState = 79;
constexpr std::int32_t kDirtState = 10;
constexpr std::int32_t kGrassBlockState = 9;  // Default state, without snow.
constexpr std::int32_t kPlainsBiome = 0; // First entry in the biome registry below.

Bytes registry(std::string_view name, std::initializer_list<std::string_view> entries) {
    Bytes payload;
    write_string(payload, "minecraft:" + std::string(name));
    write_var_int(payload, static_cast<std::int32_t>(entries.size()));
    for (const auto entry : entries) {
        write_string(payload, "minecraft:" + std::string(entry));
        write_byte(payload, 0);  // The negotiated core pack supplies this entry's NBT.
    }
    return frame_packet(0x07, payload);
}

Bytes play_login() {
    Bytes payload;
    write_int(payload, 1);      // Local player entity ID
    write_byte(payload, 0);     // Hardcore
    write_var_int(payload, 1);  // World count
    write_string(payload, kWorldId);
    write_var_int(payload, 20); // Advertised capacity
    write_var_int(payload, kViewDistance);
    write_var_int(payload, 2);  // Simulation distance
    write_byte(payload, 0);     // Reduced debug information
    write_byte(payload, 1);     // Enable respawn screen
    write_byte(payload, 0);     // Limited crafting
    write_var_int(payload, 0);  // Overworld dimension type, first registry entry
    write_string(payload, kWorldId);
    write_long(payload, 0);     // No generated seed
    write_byte(payload, 0);     // Survival mode
    write_byte(payload, 0xFF);  // No previous game mode
    write_byte(payload, 0);     // Debug world
    write_byte(payload, 1);     // Flat world
    write_byte(payload, 0);     // No previous death location
    write_var_int(payload, 0);  // Portal cooldown
    write_byte(payload, 0);     // Secure chat enforcement
    return frame_packet(0x2B, payload);
}

Bytes initial_health() {
    Bytes payload;
    write_float(payload, 20.0F);  // Health
    write_var_int(payload, 20);   // Food
    write_float(payload, 5.0F);   // Food saturation
    return frame_packet(0x5D, payload);
}

Bytes default_spawn() {
    Bytes payload;
    // Position packs X in the high 26 bits, then Z in 26 bits, then Y in 12 bits.
    const auto packed_y = std::int64_t{kSpawnY} & 0xFFF;  // Preserve only Y's low 12 bits.
    write_long(payload, (std::int64_t{kSpawnBlock} << 38) |
                        (std::int64_t{kSpawnBlock} << 12) | packed_y);
    write_float(payload, 0.0F);
    return frame_packet(0x56, payload);
}

Bytes spawn_position() {
    const auto spawn = spawn_player_movement();
    Bytes payload;
    write_double(payload, spawn.x);
    write_double(payload, spawn.y);
    write_double(payload, spawn.z);
    write_float(payload, spawn.yaw);
    write_float(payload, spawn.pitch);
    write_byte(payload, 0);      // All coordinates are absolute.
    write_var_int(payload, kSpawnTeleportId);
    return frame_packet(0x40, payload);
}

Bytes start_waiting_for_chunks() {
    Bytes payload{13};  // Start waiting for level chunks game event.
    write_float(payload, 0.0F);
    return frame_packet(0x22, payload);
}

void write_single_value_palette(Bytes& sections, std::int32_t value) {
    write_byte(sections, 0);  // Every entry in the section uses the same value.
    write_var_int(sections, value);
    write_var_int(sections, 0);  // No packed data longs in a singleton palette.
}

void write_ground_palette(Bytes& sections) {
    constexpr std::array palette{kAirState, kBedrockState, kDirtState, kGrassBlockState};
    constexpr int bits_per_block = 4;  // Minimum for an indirect block palette.
    constexpr int rows_per_section = kSectionWidth * kSectionWidth;
    write_byte(sections, bits_per_block);
    write_var_int(sections, static_cast<std::int32_t>(palette.size()));
    for (const auto state : palette) {
        write_var_int(sections, state);
    }

    // X varies fastest. Each 16-block row fills one 64-bit word.
    write_var_int(sections, rows_per_section);
    for (int y = 0; y < kSectionWidth; ++y) {
        const int index = y < kGroundHeight ? kGroundLayers[static_cast<std::size_t>(y)] : 0;
        std::int64_t row = 0;
        for (int x = 0; x < kSectionWidth; ++x) {
            row |= std::int64_t{index} << (x * bits_per_block);
        }
        for (int z = 0; z < kSectionWidth; ++z) {
            write_long(sections, row);
        }
    }
}

void write_heightmap(Bytes& payload, std::string_view name) {
    constexpr int heights_per_long = 7;
    constexpr int columns = 16 * 16;
    constexpr int height_bits = 9;
    constexpr int platform_height = kSpawnY - kWorldMinY;
    write_byte(payload, 0x0C);  // NBT TAG_Long_Array
    write_unsigned_short(payload, static_cast<std::uint16_t>(name.size()));
    payload.insert(payload.end(), name.begin(), name.end());
    write_int(payload, (columns + heights_per_long - 1) / heights_per_long);
    // Each column has the same height. Entries stay wholly inside their 64-bit word.
    for (int column = 0; column < columns; column += heights_per_long) {
        std::int64_t packed = 0;
        for (int index = 0; index < heights_per_long && column + index < columns; ++index) {
            packed |= std::int64_t{platform_height} << (height_bits * index);
        }
        write_long(payload, packed);
    }
}

}  // namespace

Bytes make_flat_chunk(ChunkPosition position) {
    Bytes sections;
    for (int section = 0; section < kChunkSections; ++section) {
        if (section == 0) {
            write_unsigned_short(sections, kGroundHeight * kBlocksPerLayer);
            write_ground_palette(sections);
        } else {
            write_unsigned_short(sections, 0);
            write_single_value_palette(sections, kAirState);
        }
        write_single_value_palette(sections, kPlainsBiome);
    }

    Bytes payload;
    write_int(payload, position.x);
    write_int(payload, position.z);
    write_byte(payload, 0x0A);  // Unnamed network NBT compound
    write_heightmap(payload, "MOTION_BLOCKING");
    write_heightmap(payload, "WORLD_SURFACE");
    write_byte(payload, 0);  // NBT TAG_End
    write_var_int(payload, static_cast<std::int32_t>(sections.size()));
    payload.insert(payload.end(), sections.begin(), sections.end());
    write_var_int(payload, 0);  // Block entities

    // Bit zero is the light section below the world. The ground section is partially lit.
    constexpr auto all_light_sections = (std::int64_t{1} << (kChunkSections + 2)) - 1;
    constexpr std::int64_t empty_sky_mask = 1;
    constexpr auto sky_light_mask = all_light_sections & ~empty_sky_mask;
    write_var_int(payload, 1);
    write_long(payload, sky_light_mask);
    write_var_int(payload, 0);  // No block-light data mask
    write_var_int(payload, 1);
    write_long(payload, empty_sky_mask);
    write_var_int(payload, 1);
    write_long(payload, all_light_sections);  // Empty block-light mask
    constexpr auto sky_arrays = std::popcount(static_cast<std::uint64_t>(sky_light_mask));
    write_var_int(payload, sky_arrays);
    constexpr int bytes_per_light_section = kBlocksPerLayer * kSectionWidth / 2;
    constexpr int dark_ground_bytes = kGroundHeight * kBlocksPerLayer / 2;
    for (int array = 0; array < sky_arrays; ++array) {
        const int dark_bytes = array == 0 ? dark_ground_bytes : 0;
        write_var_int(payload, bytes_per_light_section);
        payload.insert(payload.end(), static_cast<std::size_t>(dark_bytes), Byte{0});
        payload.insert(payload.end(), static_cast<std::size_t>(bytes_per_light_section - dark_bytes),
                       Byte{0xFF});  // Two full-bright values per byte.
    }
    write_var_int(payload, 0);  // Block-light array count
    return frame_packet(0x27, payload);
}

std::array<Bytes, 5> make_world_registries() {
    return {
        registry("dimension_type", {"overworld"}),
        // The pale wolf's built-in definition also references taiga.
        registry("worldgen/biome", {"plains", "taiga"}),
        // The official client requires these two registries to be nonempty.
        registry("wolf_variant", {"pale"}),
        registry("painting_variant", {"kebab"}),
        // The client preloads these damage sources when it creates a level.
        registry("damage_type", {
            "in_fire", "campfire", "lightning_bolt", "on_fire", "lava", "hot_floor",
            "in_wall", "cramming", "drown", "starve", "cactus", "fall", "fly_into_wall",
            "out_of_world", "generic", "magic", "wither", "dragon_breath", "dry_out",
            "sweet_berry_bush", "freeze", "stalagmite", "outside_border", "generic_kill",
        }),
    };
}

std::array<Bytes, 6> make_world_entry_packets() {
    return {play_login(), initial_health(), make_chunk_center(kSpawnChunk), default_spawn(),
            spawn_position(), start_waiting_for_chunks()};
}

Bytes make_chunk_center(ChunkPosition position) {
    Bytes payload;
    write_var_int(payload, position.x);
    write_var_int(payload, position.z);
    return frame_packet(0x54, payload);
}

Bytes make_forget_chunk(ChunkPosition position) {
    Bytes payload;
    // This packet puts Z first, unlike the chunk data and center packets.
    write_int(payload, position.z);
    write_int(payload, position.x);
    return frame_packet(0x21, payload);
}

Bytes make_chunk_batch_start() {
    return frame_packet(0x0D, {});
}

Bytes make_chunk_batch_finished(std::int32_t count) {
    Bytes payload;
    write_var_int(payload, count);
    return frame_packet(0x0C, payload);
}

void expect_chunk_batch_received(const Packet& packet) {
    BufferReader reader(packet.payload);
    const float desired_chunks_per_tick = reader.read_float();
    if (!std::isfinite(desired_chunks_per_tick) || desired_chunks_per_tick <= 0 || !reader.empty()) {
        throw ProtocolError("invalid chunk batch acknowledgement");
    }
}

PlayerMovement spawn_player_movement() {
    return {kSpawnBlock + 0.5, kSpawnY, kSpawnBlock + 0.5};
}

PlayerMovement parse_player_movement(const Packet& packet, PlayerMovement previous) {
    BufferReader reader(packet.payload);
    // Each movement packet replaces only the fields it carries.
    if (packet.id == 0x1A || packet.id == 0x1B) {
        previous.x = reader.read_double();
        previous.y = reader.read_double();
        previous.z = reader.read_double();
    }
    if (packet.id == 0x1B || packet.id == 0x1C) {
        previous.yaw = reader.read_float();
        previous.pitch = reader.read_float();
    }
    previous.on_ground = reader.read_byte() != 0;

    constexpr double horizontal_limit = 30'000'000;
    constexpr double vertical_limit = 20'000'000;
    if (!reader.empty() || !std::isfinite(previous.x) || !std::isfinite(previous.y) ||
        !std::isfinite(previous.z) || !std::isfinite(previous.yaw) ||
        !std::isfinite(previous.pitch) || std::abs(previous.x) > horizontal_limit ||
        std::abs(previous.y) > vertical_limit || std::abs(previous.z) > horizontal_limit) {
        throw ProtocolError("invalid player movement");
    }
    return previous;
}

ChunkPosition player_chunk(const PlayerMovement& movement) {
    // Floor puts a player just west of X=0 in chunk -1 instead of chunk 0.
    return {static_cast<std::int32_t>(std::floor(movement.x / kSectionWidth)),
            static_cast<std::int32_t>(std::floor(movement.z / kSectionWidth))};
}

Bytes make_play_keep_alive(std::int64_t id) {
    Bytes payload;
    write_long(payload, id);
    return frame_packet(0x26, payload);
}

void expect_spawn_confirmation(const Packet& packet) {
    BufferReader reader(packet.payload);
    if (reader.read_var_int() != kSpawnTeleportId || !reader.empty()) {
        throw ProtocolError("invalid spawn teleport acknowledgement");
    }
}

std::int64_t parse_keep_alive_reply(const Packet& packet) {
    BufferReader reader(packet.payload);
    const auto id = reader.read_long();
    if (!reader.empty()) {
        throw ProtocolError("trailing bytes in Play keep-alive");
    }
    return id;
}

}  // namespace minecraft
