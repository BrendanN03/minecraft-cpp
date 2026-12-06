#include "packet.hpp"
#include "protocol.hpp"
#include "status.hpp"
#include "world.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "FAIL line " << line << ": " << expression << '\n';
        ++failures;
    }
}

#define CHECK(expression) check((expression), #expression, __LINE__)

template <typename Function>
void check_protocol_error(Function&& function, int line) {
    try {
        function();
        std::cerr << "FAIL line " << line << ": expected ProtocolError\n";
        ++failures;
    } catch (const minecraft::ProtocolError&) {
    } catch (const std::exception& error) {
        std::cerr << "FAIL line " << line << ": wrong exception: " << error.what() << '\n';
        ++failures;
    }
}

#define CHECK_PROTOCOL_ERROR(expression) \
    check_protocol_error([&] { static_cast<void>(expression); }, __LINE__)

void test_var_ints() {
    const std::array<std::int32_t, 8> values{
        0, 1, 127, 128, 255, 2'147'483'647, -1, std::numeric_limits<std::int32_t>::min()};
    for (const std::int32_t value : values) {
        minecraft::Bytes encoded;
        minecraft::write_var_int(encoded, value);
        minecraft::BufferReader reader(encoded);
        CHECK(reader.read_var_int() == value);
        CHECK(reader.empty());
    }

    const minecraft::Bytes too_long{0x80, 0x80, 0x80, 0x80, 0x80, 0x00};
    CHECK_PROTOCOL_ERROR(minecraft::BufferReader(too_long).read_var_int());
    const minecraft::Bytes exceeds_32_bits{0xFF, 0xFF, 0xFF, 0xFF, 0x10};
    CHECK_PROTOCOL_ERROR(minecraft::BufferReader(exceeds_32_bits).read_var_int());
}

void test_fixed_width_integers() {
    minecraft::Bytes bytes;
    minecraft::write_unsigned_short(bytes, 0xBEEF);
    minecraft::write_long(bytes, -0x0102030405060708LL);
    CHECK(bytes[0] == 0xBE);
    CHECK(bytes[1] == 0xEF);

    minecraft::BufferReader reader(bytes);
    CHECK(reader.read_unsigned_short() == 0xBEEF);
    CHECK(reader.read_long() == -0x0102030405060708LL);
    CHECK(reader.empty());
}

void test_strings() {
    const std::string text = "Hello, \xE4\xB8\x96\xE7\x95\x8C";
    minecraft::Bytes encoded;
    minecraft::write_string(encoded, text);
    minecraft::BufferReader reader(encoded);
    CHECK(reader.read_string() == text);
    CHECK(reader.empty());

    const minecraft::Bytes truncated{0x03, 'a', 'b'};
    CHECK_PROTOCOL_ERROR(minecraft::BufferReader(truncated).read_string());
    const minecraft::Bytes invalid_utf8{0x02, 0xC0, 0xAF};
    CHECK_PROTOCOL_ERROR(minecraft::BufferReader(invalid_utf8).read_string());

    const std::string emoji = "\xF0\x9F\x98\x80";
    minecraft::Bytes emoji_encoded;
    CHECK_PROTOCOL_ERROR(minecraft::write_string(emoji_encoded, emoji, 1));
    minecraft::write_string(emoji_encoded, emoji, 2);
}

void test_packet_framing_and_fragmentation() {
    const minecraft::Bytes payload{0xAA, 0xBB, 0xCC};
    const minecraft::Bytes framed = minecraft::frame_packet(0x01, payload);

    minecraft::PacketStreamDecoder decoder;
    for (std::size_t i = 0; i < framed.size(); ++i) {
        const minecraft::Byte byte = framed[i];
        decoder.append(std::span<const minecraft::Byte>(&byte, 1));
        if (i + 1 < framed.size()) {
            CHECK(!decoder.next_packet().has_value());
        }
    }
    const auto packet = decoder.next_packet();
    CHECK(packet.has_value());
    CHECK(packet->id == 0x01);
    CHECK(packet->payload == payload);
    CHECK(!decoder.next_packet().has_value());

    const minecraft::Bytes second = minecraft::frame_packet(0x02, {});
    minecraft::Bytes combined = framed;
    combined.insert(combined.end(), second.begin(), second.end());
    minecraft::PacketStreamDecoder multi_decoder;
    multi_decoder.append(combined);
    CHECK(multi_decoder.next_packet()->id == 0x01);
    CHECK(multi_decoder.next_packet()->id == 0x02);
    CHECK(!multi_decoder.next_packet().has_value());
}

void test_malformed_packets() {
    minecraft::PacketStreamDecoder zero_length;
    zero_length.append(minecraft::Bytes{0x00});
    CHECK_PROTOCOL_ERROR(zero_length.next_packet());

    minecraft::PacketStreamDecoder oversized(16);
    minecraft::Bytes length;
    minecraft::write_var_int(length, 17);
    oversized.append(length);
    CHECK_PROTOCOL_ERROR(oversized.next_packet());

    minecraft::PacketStreamDecoder partial;
    partial.append(minecraft::Bytes{0x80});
    CHECK(!partial.next_packet().has_value());

    minecraft::PacketStreamDecoder long_length;
    long_length.append(minecraft::Bytes{0x80, 0x80, 0x80});
    CHECK_PROTOCOL_ERROR(long_length.next_packet());
}

void test_ping_round_trip() {
    constexpr std::int64_t timestamp = 0x0102030405060708LL;
    minecraft::Bytes payload;
    minecraft::write_long(payload, timestamp);
    const minecraft::Packet request{0x01, payload};
    CHECK(minecraft::parse_ping(request) == timestamp);

    const minecraft::Bytes framed = minecraft::make_pong_packet(timestamp);
    minecraft::PacketStreamDecoder decoder;
    decoder.append(framed);
    const auto response = decoder.next_packet();
    CHECK(response->id == 0x01);
    minecraft::BufferReader reader(response->payload);
    CHECK(reader.read_long() == timestamp);
    CHECK(reader.empty());
}

void test_movement_reports() {
    const auto spawn = minecraft::spawn_player_movement();
    minecraft::Packet look{0x1C, {}};
    minecraft::write_float(look.payload, -90.5F);
    minecraft::write_float(look.payload, 20.25F);
    minecraft::write_byte(look.payload, 1);
    const auto turned = minecraft::parse_player_movement(look, spawn);
    CHECK(turned.x == spawn.x && turned.y == spawn.y && turned.z == spawn.z);
    CHECK(turned.yaw == -90.5F && turned.pitch == 20.25F && turned.on_ground);

    minecraft::Packet position{0x1A, {}};
    minecraft::write_double(position.payload, 15.875);
    minecraft::write_double(position.payload, -59.75);
    minecraft::write_double(position.payload, 0.125);
    minecraft::write_byte(position.payload, 0);
    const auto moved = minecraft::parse_player_movement(position, turned);
    CHECK(moved.x == 15.875 && moved.y == -59.75 && moved.z == 0.125);
    CHECK(moved.yaw == turned.yaw && moved.pitch == turned.pitch && !moved.on_ground);
    CHECK(minecraft::is_inside_world_border(moved));
    CHECK(minecraft::is_inside_world_border({0, moved.y, 0}));
    CHECK(!minecraft::is_inside_world_border({16, moved.y, moved.z}));
    CHECK(!minecraft::is_inside_world_border({moved.x, moved.y, 16}));
    CHECK(!minecraft::is_inside_world_border({-0.125, moved.y, moved.z}));
    CHECK(!minecraft::is_inside_world_border({moved.x, moved.y, -0.125}));

    position.payload.pop_back();
    CHECK_PROTOCOL_ERROR(minecraft::parse_player_movement(position, turned));
    look.payload.push_back(0);
    CHECK_PROTOCOL_ERROR(minecraft::parse_player_movement(look, spawn));
}

}  // namespace

int main() {
    test_var_ints();
    test_fixed_width_integers();
    test_strings();
    test_packet_framing_and_fragmentation();
    test_malformed_packets();
    test_ping_round_trip();
    test_movement_reports();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "All protocol tests passed\n";
    return 0;
}
