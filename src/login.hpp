#pragma once

#include "packet.hpp"

#include <array>

namespace minecraft {

struct LoginProfile {
    std::string name;
    std::array<Byte, 16> uuid;
};

[[nodiscard]] LoginProfile parse_login_start(const Packet& packet);
[[nodiscard]] Bytes make_login_success(const LoginProfile& profile);
[[nodiscard]] Bytes make_login_version_mismatch();
void expect_login_acknowledged(const Packet& packet);

[[nodiscard]] Bytes make_feature_flags();
[[nodiscard]] Bytes make_known_packs_request();
[[nodiscard]] bool consume_configuration_metadata(const Packet& packet);
[[nodiscard]] bool selected_core_pack(const Packet& packet);
[[nodiscard]] Bytes make_missing_core_pack_disconnect();
[[nodiscard]] Bytes make_finish_configuration();
void expect_configuration_acknowledged(const Packet& packet);

}  // namespace minecraft
