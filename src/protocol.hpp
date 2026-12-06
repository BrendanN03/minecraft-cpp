#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace minecraft {

using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;

class ProtocolError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class BufferReader {
public:
    explicit BufferReader(std::span<const Byte> data) noexcept;

    [[nodiscard]] std::size_t remaining() const noexcept;
    [[nodiscard]] bool empty() const noexcept;

    Byte read_byte();
    std::uint16_t read_unsigned_short();
    float read_float();
    double read_double();
    std::int64_t read_long();
    std::int32_t read_var_int();
    std::string read_string(std::size_t max_characters = 32'767);
    Bytes read_remaining();

private:
    // The caller owns the bytes and keeps them alive while this reader uses them.
    std::span<const Byte> data_;
    std::size_t position_{0};
};

void write_byte(Bytes& output, Byte value);
void write_unsigned_short(Bytes& output, std::uint16_t value);
void write_int(Bytes& output, std::int32_t value);
void write_long(Bytes& output, std::int64_t value);
void write_float(Bytes& output, float value);
void write_double(Bytes& output, double value);
void write_var_int(Bytes& output, std::int32_t value);
void write_string(Bytes& output, const std::string& value,
                  std::size_t max_characters = 32'767);

[[nodiscard]] std::string hexadecimal(std::span<const Byte> bytes);

}  // namespace minecraft
