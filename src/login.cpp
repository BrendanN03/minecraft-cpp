#include "login.hpp"

#include <algorithm>
#include <string_view>

namespace minecraft {
namespace {

constexpr char kCorePackNamespace[] = "minecraft";
constexpr char kCorePackId[] = "core";
constexpr char kCorePackVersion[] = "1.21.1";

bool valid_name_character(char character) {
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

void expect_empty_packet(const Packet& packet, std::int32_t id, const char* message) {
    if (packet.id != id || !packet.payload.empty()) {
        throw ProtocolError(message);
    }
}

void read_boolean(BufferReader& reader) {
    if (reader.read_byte() > 1) {
        throw ProtocolError("invalid Client Information boolean");
    }
}

void read_client_information(BufferReader& reader) {
    // These preferences matter once a player has a world. For now, check the wire layout.
    reader.read_string(16);  // Locale
    reader.read_byte();      // View distance
    const auto chat_mode = reader.read_var_int();
    read_boolean(reader);   // Chat colors
    reader.read_byte();     // Skin parts
    const auto main_hand = reader.read_var_int();
    read_boolean(reader);   // Text filtering
    read_boolean(reader);   // Server listings
    if (chat_mode < 0 || chat_mode > 2 || main_hand < 0 || main_hand > 1 || !reader.empty()) {
        throw ProtocolError("invalid Client Information");
    }
}

}  // namespace

LoginProfile parse_login_start(const Packet& packet) {
    if (packet.id != 0x00) {
        throw ProtocolError("expected Login Start");
    }

    BufferReader reader(packet.payload);
    LoginProfile profile{.name = reader.read_string(16), .uuid = {}};
    if (profile.name.empty() ||
        !std::all_of(profile.name.begin(), profile.name.end(), valid_name_character)) {
        throw ProtocolError("invalid login username");
    }
    if (reader.remaining() != profile.uuid.size()) {
        throw ProtocolError("Login Start must contain exactly 16 UUID bytes");
    }
    for (Byte& byte : profile.uuid) {
        byte = reader.read_byte();
    }
    return profile;
}

Bytes make_login_success(const LoginProfile& profile) {
    // Local offline sessions use the client's claimed profile without authenticating it.
    Bytes payload(profile.uuid.begin(), profile.uuid.end());
    write_string(payload, profile.name, 16);
    write_var_int(payload, 0);  // Profile properties
    write_byte(payload, 1);     // Strict error handling is present in 1.21.1.
    return frame_packet(0x02, payload);
}

Bytes make_login_version_mismatch() {
    Bytes payload;
    write_string(payload, R"({"text":"This server requires Minecraft Java Edition 1.21.1 (protocol 767)."})");
    return frame_packet(0x00, payload);
}

void expect_login_acknowledged(const Packet& packet) {
    expect_empty_packet(packet, 0x03, "expected empty Login Acknowledged");
}

Bytes make_feature_flags() {
    Bytes payload;
    write_var_int(payload, 1);
    write_string(payload, "minecraft:vanilla");
    return frame_packet(0x0C, payload);
}

Bytes make_known_packs_request() {
    Bytes payload;
    write_var_int(payload, 1);
    write_string(payload, kCorePackNamespace);
    write_string(payload, kCorePackId);
    write_string(payload, kCorePackVersion);
    return frame_packet(0x0E, payload);
}

bool consume_configuration_metadata(const Packet& packet) {
    BufferReader reader(packet.payload);
    if (packet.id == 0x00) {
        read_client_information(reader);
        return true;
    }
    if (packet.id == 0x02) {
        const auto channel = reader.read_string();
        if (channel.empty() || reader.remaining() > 32'767) {
            throw ProtocolError("invalid Configuration plugin message");
        }
        // The official client sends its brand here. No plugin channels are used yet.
        return true;
    }
    return false;
}

bool selected_core_pack(const Packet& packet) {
    if (packet.id != 0x07) {
        throw ProtocolError("expected Known Packs reply");
    }
    BufferReader reader(packet.payload);
    const auto count = reader.read_var_int();
    if (count == 0 && reader.empty()) {
        return false;
    }
    if (count != 1 || reader.read_string() != kCorePackNamespace ||
        reader.read_string() != kCorePackId || reader.read_string() != kCorePackVersion ||
        !reader.empty()) {
        throw ProtocolError("client selected an unoffered data pack");
    }
    return true;
}

Bytes make_finish_configuration() {
    return frame_packet(0x03, {});
}

void expect_configuration_acknowledged(const Packet& packet) {
    expect_empty_packet(packet, 0x03, "expected empty Finish Configuration acknowledgement");
}

Bytes make_missing_core_pack_disconnect() {
    constexpr std::string_view reason = "World entry requires the Minecraft 1.21.1 built-in core pack.";
    Bytes payload;
    // A plain Configuration text component can be an unnamed network NBT TAG_String.
    write_byte(payload, 0x08);
    write_unsigned_short(payload, static_cast<std::uint16_t>(reason.size()));
    payload.insert(payload.end(), reason.begin(), reason.end());
    return frame_packet(0x02, payload);
}

}  // namespace minecraft
