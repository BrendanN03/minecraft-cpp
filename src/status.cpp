#include "status.hpp"

namespace minecraft {

Handshake parse_handshake(const Packet& packet) {
    if (packet.id != 0x00) {
        throw ProtocolError("expected handshake packet ID 0x00");
    }
    BufferReader reader(packet.payload);
    Handshake handshake{
        .protocol_version = reader.read_var_int(),
        .server_address = reader.read_string(255),
        .server_port = reader.read_unsigned_short(),
        .next_state = reader.read_var_int(),
    };
    if (!reader.empty()) {
        throw ProtocolError("handshake contains trailing bytes");
    }
    return handshake;
}

std::string make_status_json() {
    // The player counts are fixed values advertised to the multiplayer screen.
    return R"({"version":{"name":"1.21.1","protocol":767},"players":{"max":20,"online":0},"description":{"text":"Hello from my C++ Minecraft server!"}})";
}

Bytes make_status_response_packet() {
    Bytes payload;
    write_string(payload, make_status_json());
    return frame_packet(0x00, payload);
}

std::int64_t parse_ping(const Packet& packet) {
    if (packet.id != 0x01) {
        throw ProtocolError("expected ping packet ID 0x01");
    }
    BufferReader reader(packet.payload);
    const std::int64_t timestamp = reader.read_long();
    if (!reader.empty()) {
        throw ProtocolError("ping packet contains trailing bytes");
    }
    return timestamp;
}

Bytes make_pong_packet(std::int64_t timestamp) {
    // Echo the client's value so the client can measure round-trip time.
    Bytes payload;
    write_long(payload, timestamp);
    return frame_packet(0x01, payload);
}

}  // namespace minecraft
