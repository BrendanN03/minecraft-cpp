#include "protocol.hpp"

#include <bit>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>

namespace minecraft {
namespace {

std::size_t utf8_character_count(std::string_view text) {
    std::size_t count = 0;
    std::size_t i = 0;

    while (i < text.size()) {
        const auto first = static_cast<std::uint8_t>(text[i]);
        std::size_t length = 0;
        std::uint32_t code_point = 0;

        if (first <= 0x7F) {
            length = 1;
            code_point = first;
        } else if ((first & 0xE0U) == 0xC0U) {
            length = 2;
            code_point = first & 0x1FU;
        } else if ((first & 0xF0U) == 0xE0U) {
            length = 3;
            code_point = first & 0x0FU;
        } else if ((first & 0xF8U) == 0xF0U) {
            length = 4;
            code_point = first & 0x07U;
        } else {
            throw ProtocolError("invalid UTF-8 leading byte");
        }

        if (i + length > text.size()) {
            throw ProtocolError("truncated UTF-8 sequence");
        }
        for (std::size_t j = 1; j < length; ++j) {
            const auto continuation = static_cast<std::uint8_t>(text[i + j]);
            if ((continuation & 0xC0U) != 0x80U) {
                throw ProtocolError("invalid UTF-8 continuation byte");
            }
            code_point = (code_point << 6U) | (continuation & 0x3FU);
        }

        const bool overlong = (length == 2 && code_point < 0x80U) ||
                              (length == 3 && code_point < 0x800U) ||
                              (length == 4 && code_point < 0x10000U);
        if (overlong || code_point > 0x10FFFFU ||
            (code_point >= 0xD800U && code_point <= 0xDFFFU)) {
            throw ProtocolError("invalid UTF-8 code point");
        }

        // Minecraft measures string limits in UTF-16 code units.
        count += code_point > 0xFFFFU ? 2U : 1U;
        i += length;
    }
    return count;
}

}  // namespace

BufferReader::BufferReader(std::span<const Byte> data) noexcept : data_(data) {}

std::size_t BufferReader::remaining() const noexcept {
    return data_.size() - position_;
}

bool BufferReader::empty() const noexcept {
    return remaining() == 0;
}

Byte BufferReader::read_byte() {
    if (empty()) {
        throw ProtocolError("unexpected end of buffer while reading byte");
    }
    return data_[position_++];
}

std::uint16_t BufferReader::read_unsigned_short() {
    if (remaining() < 2) {
        throw ProtocolError("unexpected end of buffer while reading unsigned short");
    }
    const auto high = static_cast<std::uint16_t>(read_byte());
    const auto low = static_cast<std::uint16_t>(read_byte());
    return static_cast<std::uint16_t>((high << 8U) | low);
}

std::int64_t BufferReader::read_long() {
    if (remaining() < 8) {
        throw ProtocolError("unexpected end of buffer while reading long");
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        bits = (bits << 8U) | static_cast<std::uint64_t>(read_byte());
    }
    return std::bit_cast<std::int64_t>(bits);
}

float BufferReader::read_float() {
    const auto high = static_cast<std::uint32_t>(read_unsigned_short());
    const auto low = static_cast<std::uint32_t>(read_unsigned_short());
    return std::bit_cast<float>((high << 16U) | low);
}

double BufferReader::read_double() {
    return std::bit_cast<double>(read_long());
}

std::int32_t BufferReader::read_var_int() {
    // Each byte contributes seven bits, starting with the least significant group.
    // Its high bit signals that another byte follows.
    std::uint32_t result = 0;
    for (std::uint32_t byte_index = 0; byte_index < 5; ++byte_index) {
        const Byte current = read_byte();
        if (byte_index == 4 && (current & 0xF0U) != 0) {
            throw ProtocolError("VarInt exceeds 32 bits");
        }
        result |= static_cast<std::uint32_t>(current & 0x7FU) << (7U * byte_index);
        if ((current & 0x80U) == 0) {
            return std::bit_cast<std::int32_t>(result);
        }
    }
    throw ProtocolError("VarInt is too long");
}

std::string BufferReader::read_string(std::size_t max_characters) {
    // The wire length counts UTF-8 bytes. The decoded limit counts UTF-16 code units.
    const std::int32_t signed_length = read_var_int();
    if (signed_length < 0) {
        throw ProtocolError("string length cannot be negative");
    }
    const auto byte_length = static_cast<std::size_t>(signed_length);
    if (max_characters > std::numeric_limits<std::size_t>::max() / 3 ||
        byte_length > max_characters * 3) {
        throw ProtocolError("encoded string exceeds maximum length");
    }
    if (byte_length > remaining()) {
        throw ProtocolError("string extends past the end of the buffer");
    }

    const char* begin = reinterpret_cast<const char*>(data_.data() + position_);
    std::string value(begin, byte_length);
    position_ += byte_length;
    if (utf8_character_count(value) > max_characters) {
        throw ProtocolError("decoded string exceeds maximum character count");
    }
    return value;
}

Bytes BufferReader::read_remaining() {
    Bytes value(data_.begin() + static_cast<std::ptrdiff_t>(position_), data_.end());
    position_ = data_.size();
    return value;
}

void write_byte(Bytes& output, Byte value) {
    output.push_back(value);
}

void write_unsigned_short(Bytes& output, std::uint16_t value) {
    output.push_back(static_cast<Byte>((value >> 8U) & 0xFFU));
    output.push_back(static_cast<Byte>(value & 0xFFU));
}

void write_int(Bytes& output, std::int32_t value) {
    const auto bits = static_cast<std::uint32_t>(value);
    for (int shift = 24; shift >= 0; shift -= 8) {
        output.push_back(static_cast<Byte>((bits >> static_cast<unsigned>(shift)) & 0xFFU));
    }
}

void write_long(Bytes& output, std::int64_t value) {
    const auto bits = static_cast<std::uint64_t>(value);
    for (int shift = 56; shift >= 0; shift -= 8) {
        output.push_back(static_cast<Byte>((bits >> static_cast<unsigned>(shift)) & 0xFFU));
    }
}

void write_float(Bytes& output, float value) {
    write_int(output, std::bit_cast<std::int32_t>(value));
}

void write_double(Bytes& output, double value) {
    write_long(output, std::bit_cast<std::int64_t>(value));
}

void write_var_int(Bytes& output, std::int32_t value) {
    // Shift the unsigned representation so negative values keep their wire bit pattern.
    std::uint32_t remaining_bits = static_cast<std::uint32_t>(value);
    do {
        Byte current = static_cast<Byte>(remaining_bits & 0x7FU);
        remaining_bits >>= 7U;
        if (remaining_bits != 0) {
            current |= 0x80U;
        }
        output.push_back(current);
    } while (remaining_bits != 0);
}

void write_string(Bytes& output, const std::string& value, std::size_t max_characters) {
    const std::size_t characters = utf8_character_count(value);
    if (max_characters > std::numeric_limits<std::size_t>::max() / 3 ||
        characters > max_characters || value.size() > max_characters * 3) {
        throw ProtocolError("string exceeds maximum length");
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
        throw ProtocolError("string is too large for a VarInt length");
    }
    write_var_int(output, static_cast<std::int32_t>(value.size()));
    output.insert(output.end(), value.begin(), value.end());
}

std::string hexadecimal(std::span<const Byte> bytes) {
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i != 0) {
            output << ' ';
        }
        output << std::setw(2) << static_cast<unsigned>(bytes[i]);
    }
    return output.str();
}

}  // namespace minecraft
