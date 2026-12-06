#include "world.hpp"

#include <bit>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace minecraft {
namespace {

constexpr char kWorldId[] = "cpp_server:flat_survival";
constexpr int kChunkSections = 24;  // Overworld y=-64 through y=319.
constexpr int kSectionWidth = 16;
constexpr int kBlocksPerLayer = kSectionWidth * kSectionWidth;
static_assert(terrain::kWidth == kSectionWidth);  // The terrain fits in one Java chunk.
// Java 1.21.1 block state IDs, in terrain::Block order (grass without snow).
constexpr std::array<std::int32_t, 4> kGroundPalette{0, 79, 10, 9};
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
    write_var_int(payload, 2);  // View distance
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

Bytes chunk_center() {
    const Bytes payload{0, 0};  // VarInt coordinates for chunk (0, 0).
    return frame_packet(0x54, payload);
}

Bytes initialize_world_border() {
    Bytes payload;
    // The only chunk covers blocks 0 through 15 on both horizontal axes.
    write_double(payload, terrain::kWidth / 2.0);  // Center X
    write_double(payload, terrain::kWidth / 2.0);  // Center Z
    write_double(payload, terrain::kWidth);  // Starting diameter
    write_double(payload, terrain::kWidth);  // Target diameter
    write_byte(payload, 0);  // Zero transition time as a VarLong.
    write_var_int(payload, 29'999'984);  // Vanilla portal coordinate limit.
    write_var_int(payload, 0);  // Warning distance
    write_var_int(payload, 0);  // Warning time
    return frame_packet(0x25, payload);
}

Bytes default_spawn() {
    Bytes payload;
    // Position packs X in the high 26 bits, then Z in 26 bits, then Y in 12 bits.
    const auto spawn = terrain::kSpawnBlock;
    const auto packed_y = std::int64_t{spawn.y} & 0xFFF;  // Preserve only Y's low 12 bits.
    write_long(payload, (std::int64_t{spawn.x} << 38) | (std::int64_t{spawn.z} << 12) | packed_y);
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

void write_ground_section(Bytes& sections) {
    constexpr int bits_per_block = 4;  // Minimum for an indirect block palette.
    std::array<std::int64_t, kBlocksPerLayer> rows{};
    std::uint16_t solid_blocks = 0;
    // Each 16-block row fills one 64-bit word, with X in the low bits first.
    for (int y = 0; y < kSectionWidth; ++y) {
        for (int z = 0; z < kSectionWidth; ++z) {
            auto& row = rows[static_cast<std::size_t>(y * kSectionWidth + z)];
            for (int x = 0; x < kSectionWidth; ++x) {
                const auto block = terrain::block_at({x, terrain::kMinY + y, z});
                row |= static_cast<std::int64_t>(block) << (x * bits_per_block);
                solid_blocks += block != terrain::Block::air;
            }
        }
    }

    write_unsigned_short(sections, solid_blocks);
    write_byte(sections, bits_per_block);
    write_var_int(sections, static_cast<std::int32_t>(kGroundPalette.size()));
    for (const auto state : kGroundPalette) {
        write_var_int(sections, state);
    }

    write_var_int(sections, static_cast<std::int32_t>(rows.size()));
    for (const auto row : rows) {
        write_long(sections, row);
    }
}

void write_heightmap(Bytes& payload, std::string_view name) {
    constexpr int heights_per_long = 7;
    constexpr int columns = kBlocksPerLayer;
    constexpr int height_bits = 9;
    write_byte(payload, 0x0C);  // NBT TAG_Long_Array
    write_unsigned_short(payload, static_cast<std::uint16_t>(name.size()));
    payload.insert(payload.end(), name.begin(), name.end());
    write_int(payload, (columns + heights_per_long - 1) / heights_per_long);
    // Entries stay wholly inside their 64-bit word.
    for (int column = 0; column < columns; column += heights_per_long) {
        std::int64_t packed = 0;
        for (int index = 0; index < heights_per_long && column + index < columns; ++index) {
            const auto entry = column + index;
            const auto height = terrain::column_height(entry % kSectionWidth, entry / kSectionWidth);
            packed |= std::int64_t{height} << (height_bits * index);
        }
        write_long(payload, packed);
    }
}

void write_ground_skylight(Bytes& payload) {
    for (int y = 0; y < kSectionWidth; ++y) {
        for (int z = 0; z < kSectionWidth; ++z) {
            // Two adjacent light levels share a byte, with the first in the low nibble.
            for (int x = 0; x < kSectionWidth; x += 2) {
                const int low = y >= terrain::column_height(x, z) ? 15 : 0;
                const int high = y >= terrain::column_height(x + 1, z) ? 15 : 0;
                write_byte(payload, static_cast<Byte>(low | (high << 4)));
            }
        }
    }
}

Bytes platform_chunk() {
    Bytes sections;
    for (int section = 0; section < kChunkSections; ++section) {
        if (section == 0) {
            write_ground_section(sections);
        } else {
            write_unsigned_short(sections, 0);
            write_single_value_palette(sections, java_block_state(terrain::Block::air));
        }
        write_single_value_palette(sections, kPlainsBiome);
    }

    Bytes payload;
    write_int(payload, 0);  // Chunk X
    write_int(payload, 0);  // Chunk Z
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
    write_var_int(payload, bytes_per_light_section);
    write_ground_skylight(payload);
    for (int array = 1; array < sky_arrays; ++array) {
        write_var_int(payload, bytes_per_light_section);
        payload.insert(payload.end(), bytes_per_light_section, Byte{0xFF});
    }
    write_var_int(payload, 0);  // Block-light array count
    return frame_packet(0x27, payload);
}

}  // namespace

std::int32_t java_block_state(terrain::Block block) {
    return kGroundPalette[static_cast<std::size_t>(block)];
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

std::array<Bytes, 10> make_world_entry_packets() {
    const Bytes batch_size{1};
    return {play_login(), initial_health(), chunk_center(), initialize_world_border(),
            default_spawn(), spawn_position(),
            start_waiting_for_chunks(), frame_packet(0x0D, {}), platform_chunk(),
            frame_packet(0x0C, batch_size)};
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

void expect_chunk_batch_received(const Packet& packet) {
    BufferReader reader(packet.payload);
    const float desired_chunks_per_tick = reader.read_float();
    if (!std::isfinite(desired_chunks_per_tick) || desired_chunks_per_tick <= 0 || !reader.empty()) {
        throw ProtocolError("invalid chunk batch acknowledgement");
    }
}

PlayerMovement spawn_player_movement() {
    const auto spawn = terrain::kSpawnBlock;
    return {spawn.x + 0.5, static_cast<double>(spawn.y), spawn.z + 0.5};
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

    constexpr double vertical_limit = 20'000'000;
    if (!reader.empty() || !std::isfinite(previous.x) || !std::isfinite(previous.y) ||
        !std::isfinite(previous.z) || !std::isfinite(previous.yaw) ||
        !std::isfinite(previous.pitch) || std::abs(previous.y) > vertical_limit) {
        throw ProtocolError("invalid player movement");
    }
    return previous;
}

bool is_inside_world_border(const PlayerMovement& movement) {
    return terrain::contains_horizontal(movement.x, movement.z);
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
