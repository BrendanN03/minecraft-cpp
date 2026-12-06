#include "server.hpp"

#include "packet.hpp"
#include "protocol.hpp"
#include "status.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <utility>

namespace minecraft {
namespace {

// A Socket owns one file descriptor and closes it when it leaves scope.
class Socket {
public:
    Socket() = default;
    explicit Socket(int descriptor) noexcept : descriptor_(descriptor) {}
    ~Socket() {
        if (descriptor_ >= 0) {
            ::close(descriptor_);
        }
    }

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    Socket(Socket&& other) noexcept : descriptor_(std::exchange(other.descriptor_, -1)) {}
    Socket& operator=(Socket&& other) noexcept {
        if (this != &other) {
            if (descriptor_ >= 0) {
                ::close(descriptor_);
            }
            descriptor_ = std::exchange(other.descriptor_, -1);
        }
        return *this;
    }

    [[nodiscard]] int get() const noexcept { return descriptor_; }

private:
    int descriptor_{-1};
};

[[noreturn]] void throw_system_error(std::string_view operation) {
    throw std::runtime_error(std::string(operation) + ": " + std::strerror(errno));
}

void send_all(int descriptor, std::span<const Byte> bytes) {
    // send() can accept only part of the buffer. Resume at the first unsent byte.
    std::size_t sent = 0;
    while (sent < bytes.size()) {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const ssize_t result = ::send(descriptor, bytes.data() + sent, bytes.size() - sent, flags);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw_system_error("send");
        }
        if (result == 0) {
            throw std::runtime_error("send returned zero bytes");
        }
        sent += static_cast<std::size_t>(result);
    }
}

void log_dump(std::string_view direction, std::span<const Byte> bytes, bool enabled) {
    if (enabled) {
        std::cout << "[HEX] " << direction << " (" << bytes.size() << " bytes): "
                  << hexadecimal(bytes) << '\n';
    }
}

Socket make_listening_socket(const ServerOptions& options) {
    Socket socket(::socket(AF_INET, SOCK_STREAM, 0));
    if (socket.get() < 0) {
        throw_system_error("socket");
    }

    const int enabled = 1;
    if (::setsockopt(socket.get(), SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) < 0) {
        throw_system_error("setsockopt(SO_REUSEADDR)");
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(options.port);
    if (::inet_pton(AF_INET, options.bind_address.c_str(), &address.sin_addr) != 1) {
        throw std::runtime_error("bind address must be an IPv4 address");
    }
    if (::bind(socket.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
        throw_system_error("bind");
    }
    if (::listen(socket.get(), SOMAXCONN) < 0) {
        throw_system_error("listen");
    }
    return socket;
}

Socket accept_client(int listening_descriptor) {
    while (true) {
        // accept() returns a separate descriptor for this connection.
        const int descriptor = ::accept(listening_descriptor, nullptr, nullptr);
        if (descriptor >= 0) {
            return Socket(descriptor);
        }
        if (errno != EINTR) {
            throw_system_error("accept");
        }
    }
}

void run_echo_connection(int descriptor, const ServerOptions& options) {
    std::array<Byte, 4096> buffer{};
    while (true) {
        const ssize_t received = ::recv(descriptor, buffer.data(), buffer.size(), 0);
        if (received == 0) {
            return;
        }
        if (received < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw_system_error("recv");
        }
        const auto bytes = std::span<const Byte>(buffer).first(static_cast<std::size_t>(received));
        log_dump("client -> echo", bytes, options.hexadecimal_dump);
        send_all(descriptor, bytes);
    }
}

enum class ConnectionState {
    handshaking,
    status_waiting_for_request,
    status_waiting_for_ping,
};

// Packet IDs are interpreted in the current state. Return false to end the connection.
bool process_packet(int descriptor, const Packet& packet, ConnectionState& state,
                    const ServerOptions& options) {
    switch (state) {
        case ConnectionState::handshaking: {
            std::cout << "[PACKET] Received handshake (0x00)\n";
            const Handshake handshake = parse_handshake(packet);
            std::cout << "[HANDSHAKE] Protocol version: " << handshake.protocol_version << '\n'
                      << "[HANDSHAKE] Address: " << handshake.server_address << ':'
                      << handshake.server_port << '\n';
            if (handshake.next_state != 1) {
                std::cout << "[HANDSHAKE] Unsupported next state " << handshake.next_state
                          << "; only Status (1) is implemented\n";
                return false;
            }
            std::cout << "[HANDSHAKE] Next state: Status\n";
            state = ConnectionState::status_waiting_for_request;
            return true;
        }
        case ConnectionState::status_waiting_for_request: {
            if (packet.id != 0x00 || !packet.payload.empty()) {
                throw ProtocolError("expected empty status request packet ID 0x00");
            }
            std::cout << "[PACKET] Received status request\n"
                      << "[STATUS] Sending server information\n";
            const Bytes response = make_status_response_packet();
            log_dump("server -> client", response, options.hexadecimal_dump);
            send_all(descriptor, response);
            state = ConnectionState::status_waiting_for_ping;
            return true;
        }
        case ConnectionState::status_waiting_for_ping: {
            std::cout << "[PACKET] Received ping request\n";
            const std::int64_t timestamp = parse_ping(packet);
            std::cout << "[PING] Sending pong response\n";
            const Bytes response = make_pong_packet(timestamp);
            log_dump("server -> client", response, options.hexadecimal_dump);
            send_all(descriptor, response);
            return false;
        }
    }
    return false;
}

void run_minecraft_connection(int descriptor, const ServerOptions& options) {
    PacketStreamDecoder decoder;
    ConnectionState state = ConnectionState::handshaking;
    std::array<Byte, 4096> buffer{};

    while (true) {
        // One recv() can supply several packets. Drain complete frames before reading again.
        while (const std::optional<Packet> packet = decoder.next_packet()) {
            if (!process_packet(descriptor, *packet, state, options)) {
                return;
            }
        }

        // The decoder keeps partial frames across reads. A zero result means end of stream.
        const ssize_t received = ::recv(descriptor, buffer.data(), buffer.size(), 0);
        if (received == 0) {
            return;
        }
        if (received < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw_system_error("recv");
        }
        const auto bytes = std::span<const Byte>(buffer).first(static_cast<std::size_t>(received));
        log_dump("client -> server", bytes, options.hexadecimal_dump);
        decoder.append(bytes);
    }
}

}  // namespace

Server::Server(ServerOptions options) : options_(std::move(options)) {}

void Server::run() {
    std::signal(SIGPIPE, SIG_IGN);
    Socket listening_socket = make_listening_socket(options_);
    std::cout << "[SERVER] Listening on " << options_.bind_address << ':' << options_.port;
    if (options_.echo_mode) {
        std::cout << " (echo mode)";
    }
    std::cout << '\n';

    // Each client socket closes at the end of its iteration. The listener stays open.
    while (true) {
        Socket client = accept_client(listening_socket.get());
        std::cout << "[NETWORK] Client connected\n";
        try {
            if (options_.echo_mode) {
                run_echo_connection(client.get(), options_);
            } else {
                run_minecraft_connection(client.get(), options_);
            }
        } catch (const std::exception& error) {
            std::cerr << "[ERROR] " << error.what() << '\n';
        }
        std::cout << "[NETWORK] Client disconnected\n";
    }
}

}  // namespace minecraft
