#include "packet.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace minecraft {
namespace {

struct PrefixResult {
    bool complete;
    std::int32_t value;
    std::size_t bytes;
};

PrefixResult parse_length_prefix(std::span<const Byte> input) {
    std::uint32_t result = 0;
    // Frame lengths have a three-byte limit, while ordinary VarInts can use five.
    constexpr std::size_t maximum_length_bytes = 3;
    const std::size_t available =
        std::min<std::size_t>(input.size(), maximum_length_bytes);
    for (std::size_t i = 0; i < available; ++i) {
        const Byte current = input[i];
        result |= static_cast<std::uint32_t>(current & 0x7FU) <<
                  static_cast<unsigned>(7 * i);
        if ((current & 0x80U) == 0) {
            return {true, static_cast<std::int32_t>(result), i + 1};
        }
    }
    if (input.size() >= maximum_length_bytes) {
        throw ProtocolError("packet length VarInt is too long");
    }
    return {false, 0, 0};
}

}  // namespace

Bytes frame_packet(std::int32_t packet_id, std::span<const Byte> payload) {
    // The length prefix counts the encoded packet ID and payload.
    Bytes body;
    write_var_int(body, packet_id);
    body.insert(body.end(), payload.begin(), payload.end());
    if (body.size() > kDefaultMaximumPacketSize) {
        throw ProtocolError("packet is too large to frame");
    }

    Bytes framed;
    write_var_int(framed, static_cast<std::int32_t>(body.size()));
    framed.insert(framed.end(), body.begin(), body.end());
    return framed;
}

PacketStreamDecoder::PacketStreamDecoder(std::size_t maximum_packet_size)
    : maximum_packet_size_(maximum_packet_size) {
    if (maximum_packet_size == 0 ||
        maximum_packet_size > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
        throw ProtocolError("maximum packet size is invalid");
    }
}

void PacketStreamDecoder::append(std::span<const Byte> bytes) {
    buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

std::optional<Packet> PacketStreamDecoder::next_packet() {
    const PrefixResult prefix = parse_length_prefix(buffer_);
    if (!prefix.complete) {
        return std::nullopt;
    }
    if (prefix.value <= 0) {
        throw ProtocolError("packet length must include a packet ID");
    }
    const auto packet_length = static_cast<std::size_t>(prefix.value);
    if (packet_length > maximum_packet_size_) {
        throw ProtocolError("packet exceeds configured size limit");
    }
    if (buffer_.size() - prefix.bytes < packet_length) {
        // Leave the prefix and partial body buffered until more bytes arrive.
        return std::nullopt;
    }

    // Read inside this frame's bounds so a malformed ID cannot read into the next frame.
    const auto body = std::span<const Byte>(buffer_).subspan(prefix.bytes, packet_length);
    BufferReader reader(body);
    const std::int32_t packet_id = reader.read_var_int();
    Bytes payload = reader.read_remaining();

    // The returned Packet owns its payload. The buffer keeps any following frames.
    const std::size_t consumed = prefix.bytes + packet_length;
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(consumed));
    return Packet{packet_id, std::move(payload)};
}

std::size_t PacketStreamDecoder::buffered_bytes() const noexcept {
    return buffer_.size();
}

}  // namespace minecraft
