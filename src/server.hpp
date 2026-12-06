#pragma once

#include <cstdint>
#include <string>

namespace minecraft {

struct ServerOptions {
    std::string bind_address{"127.0.0.1"};
    std::uint16_t port{25565};
    bool hexadecimal_dump{false};
    bool echo_mode{false};
};

class Server {
public:
    explicit Server(ServerOptions options);
    void run();

private:
    ServerOptions options_;
};

}  // namespace minecraft
