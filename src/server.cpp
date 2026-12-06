#include "server.hpp"

#include "login.hpp"
#include "packet.hpp"
#include "protocol.hpp"
#include "status.hpp"
#include "world.hpp"

#include <arpa/inet.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/time.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>

namespace minecraft {
namespace {

constexpr std::size_t kMaxSessions = 8;
constexpr timeval kIoTimeout{.tv_sec = 5, .tv_usec = 0};
constexpr auto kKeepAliveInterval = std::chrono::seconds(5);
constexpr auto kKeepAliveTimeout = std::chrono::seconds(15);
constexpr std::size_t kMaxChunksPerBatch = 8;
constexpr std::size_t kChunksInView = (2 * kViewDistance + 1) * (2 * kViewDistance + 1);
std::mutex log_mutex;

// Hold the lock for a whole message so worker logs do not interleave mid-line.
template <typename... Parts>
void log(std::ostream& output, const Parts&... parts) {
    const std::lock_guard lock(log_mutex);
    (output << ... << parts) << '\n';
}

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
    const int error = errno;
    throw std::system_error(error, std::generic_category(), std::string(operation));
}

void set_client_timeouts(int descriptor) {
    if (::setsockopt(descriptor, SOL_SOCKET, SO_RCVTIMEO, &kIoTimeout, sizeof(kIoTimeout)) < 0) {
        throw_system_error("setsockopt(SO_RCVTIMEO)");
    }
    if (::setsockopt(descriptor, SOL_SOCKET, SO_SNDTIMEO, &kIoTimeout, sizeof(kIoTimeout)) < 0) {
        throw_system_error("setsockopt(SO_SNDTIMEO)");
    }
}

// An empty optional means the socket read timed out. A count of zero means EOF.
std::optional<std::size_t> receive(int descriptor, std::span<Byte> buffer) {
    while (true) {
        const ssize_t received = ::recv(descriptor, buffer.data(), buffer.size(), 0);
        if (received >= 0) {
            return static_cast<std::size_t>(received);
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return std::nullopt;
        }
        throw_system_error("recv");
    }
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
        log(std::cout, "[HEX] ", direction, " (", bytes.size(), " bytes): ", hexadecimal(bytes));
    }
}

void send_packet(int descriptor, const Bytes& frame, const ServerOptions& options) {
    log_dump("server -> client", frame, options.hexadecimal_dump);
    send_all(descriptor, frame);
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
        if (errno != EINTR && errno != ECONNABORTED) {
            throw_system_error("accept");
        }
    }
}

void run_echo_connection(int descriptor, const ServerOptions& options) {
    std::array<Byte, 4096> buffer{};
    while (true) {
        const auto received = receive(descriptor, buffer);
        if (!received || *received == 0) {
            return;
        }
        const auto bytes = std::span<const Byte>(buffer).first(*received);
        log_dump("client -> echo", bytes, options.hexadecimal_dump);
        send_all(descriptor, bytes);
    }
}

enum class ConnectionState {
    handshaking,
    status_waiting_for_request,
    status_waiting_for_ping,
    login_waiting_for_start,
    login_waiting_for_acknowledgement,
    configuration_waiting_for_packs,
    configuration_waiting_for_acknowledgement,
    play,
};

using SessionClock = std::chrono::steady_clock;

struct PlaySession {
    SessionClock::time_point next_keep_alive{};
    std::int64_t keep_alive_id{};
    bool awaiting_keep_alive{};
    bool spawn_confirmed{};
    PlayerMovement movement{spawn_player_movement()};
    ChunkPosition chunk_center{kSpawnChunk};
    std::set<ChunkPosition> sent_chunks;
    bool awaiting_chunk_batch{};
};

void send_chunk_batch(int descriptor, std::span<const ChunkPosition> chunks,
                      PlaySession& play, const ServerOptions& options) {
    send_packet(descriptor, make_chunk_batch_start(), options);
    for (const auto chunk : chunks) {
        send_packet(descriptor, make_flat_chunk(chunk), options);
        play.sent_chunks.insert(chunk);
    }
    send_packet(descriptor, make_chunk_batch_finished(static_cast<std::int32_t>(chunks.size())), options);
    play.awaiting_chunk_batch = true;
}

void service_play_chunks(int descriptor, PlaySession& play, const ServerOptions& options) {
    // Wait for the client to finish the previous batch before sending more terrain.
    if (!play.spawn_confirmed || play.awaiting_chunk_batch) {
        return;
    }

    const auto center = player_chunk(play.movement);
    if (center != play.chunk_center) {
        // Drop old chunks while they still belong to the client's old cache window.
        for (auto entry = play.sent_chunks.begin(); entry != play.sent_chunks.end();) {
            if (std::abs(entry->x - center.x) > kViewDistance ||
                std::abs(entry->z - center.z) > kViewDistance) {
                send_packet(descriptor, make_forget_chunk(*entry), options);
                entry = play.sent_chunks.erase(entry);
            } else {
                ++entry;
            }
        }
        send_packet(descriptor, make_chunk_center(center), options);
        play.chunk_center = center;
    }
    if (play.sent_chunks.size() == kChunksInView) {
        return;
    }

    std::array<ChunkPosition, kMaxChunksPerBatch> batch{};
    std::size_t count = 0;
    // Visit the center first, then each surrounding square ring, without resending overlap.
    for (int ring = 0; ring <= kViewDistance && count < batch.size(); ++ring) {
        for (int dx = -ring; dx <= ring && count < batch.size(); ++dx) {
            for (int dz = -ring; dz <= ring && count < batch.size(); ++dz) {
                const ChunkPosition chunk{center.x + dx, center.z + dz};
                if (std::max(std::abs(dx), std::abs(dz)) == ring && !play.sent_chunks.contains(chunk)) {
                    batch[count++] = chunk;
                }
            }
        }
    }
    send_chunk_batch(descriptor, std::span(batch).first(count), play, options);
}

void service_play_keep_alive(int descriptor, PlaySession& play, const ServerOptions& options) {
    const auto now = SessionClock::now();
    if (now < play.next_keep_alive) {
        return;
    }
    if (play.awaiting_keep_alive) {
        throw ProtocolError("Play keep-alive timed out");
    }
    send_packet(descriptor, make_play_keep_alive(++play.keep_alive_id), options);
    play.awaiting_keep_alive = true;
    play.next_keep_alive = now + kKeepAliveTimeout;
}

// Packet IDs are interpreted in the current state. Return false to end the connection.
bool process_packet(int descriptor, const Packet& packet, ConnectionState& state,
                    PlaySession& play, const ServerOptions& options) {
    switch (state) {
        case ConnectionState::handshaking: {
            log(std::cout, "[PACKET] Received handshake (0x00)");
            const Handshake handshake = parse_handshake(packet);
            log(std::cout, "[HANDSHAKE] Protocol version: ", handshake.protocol_version,
                "\n[HANDSHAKE] Address: ", handshake.server_address, ':', handshake.server_port);
            if (handshake.next_state == 1) {
                log(std::cout, "[HANDSHAKE] Next state: Status");
                state = ConnectionState::status_waiting_for_request;
                return true;
            }
            if (handshake.next_state == 2) {
                if (handshake.protocol_version != kMinecraftProtocolVersion) {
                    send_packet(descriptor, make_login_version_mismatch(), options);
                    return false;
                }
                log(std::cout, "[HANDSHAKE] Next state: Login");
                state = ConnectionState::login_waiting_for_start;
                return true;
            }
            log(std::cout, "[HANDSHAKE] Unsupported next state ", handshake.next_state);
            return false;
        }
        case ConnectionState::status_waiting_for_request: {
            if (packet.id != 0x00 || !packet.payload.empty()) {
                throw ProtocolError("expected empty status request packet ID 0x00");
            }
            log(std::cout, "[PACKET] Received status request\n[STATUS] Sending server information");
            send_packet(descriptor, make_status_response_packet(), options);
            state = ConnectionState::status_waiting_for_ping;
            return true;
        }
        case ConnectionState::status_waiting_for_ping: {
            log(std::cout, "[PACKET] Received ping request");
            const std::int64_t timestamp = parse_ping(packet);
            log(std::cout, "[PING] Sending pong response");
            send_packet(descriptor, make_pong_packet(timestamp), options);
            return false;
        }
        case ConnectionState::login_waiting_for_start: {
            const LoginProfile profile = parse_login_start(packet);
            log(std::cout, "[LOGIN] Completing local offline login for ", profile.name);
            send_packet(descriptor, make_login_success(profile), options);
            state = ConnectionState::login_waiting_for_acknowledgement;
            return true;
        }
        case ConnectionState::login_waiting_for_acknowledgement: {
            expect_login_acknowledged(packet);
            log(std::cout, "[CONFIGURATION] Login acknowledged. Sending configuration");
            send_packet(descriptor, make_feature_flags(), options);
            send_packet(descriptor, make_known_packs_request(), options);
            state = ConnectionState::configuration_waiting_for_packs;
            return true;
        }
        case ConnectionState::configuration_waiting_for_packs: {
            if (consume_configuration_metadata(packet)) {
                return true;
            }
            if (!selected_core_pack(packet)) {
                send_packet(descriptor, make_missing_core_pack_disconnect(), options);
                return false;
            }
            for (const auto& frame : make_world_registries()) {
                send_packet(descriptor, frame, options);
            }
            send_packet(descriptor, make_finish_configuration(), options);
            state = ConnectionState::configuration_waiting_for_acknowledgement;
            return true;
        }
        case ConnectionState::configuration_waiting_for_acknowledgement: {
            if (consume_configuration_metadata(packet)) {
                return true;
            }
            expect_configuration_acknowledged(packet);
            log(std::cout, "[PLAY] Sending the flat Survival world and spawn position");
            for (const auto& frame : make_world_entry_packets()) {
                send_packet(descriptor, frame, options);
            }
            const std::array spawn_batch{kSpawnChunk};
            send_chunk_batch(descriptor, spawn_batch, play, options);
            play.next_keep_alive = SessionClock::now() + kKeepAliveInterval;
            state = ConnectionState::play;
            return true;
        }
        case ConnectionState::play: {
            if (packet.id == 0x00) {
                expect_spawn_confirmation(packet);
                if (!play.spawn_confirmed) {
                    play.spawn_confirmed = true;
                    log(std::cout, "[PLAY] Client acknowledged the spawn position");
                }
            } else if (packet.id == 0x08) {
                if (!play.awaiting_chunk_batch) {
                    throw ProtocolError("unexpected chunk batch acknowledgement");
                }
                expect_chunk_batch_received(packet);
                play.awaiting_chunk_batch = false;
            } else if (packet.id == 0x18) {
                if (!play.awaiting_keep_alive || parse_keep_alive_reply(packet) != play.keep_alive_id) {
                    throw ProtocolError("unexpected Play keep-alive reply");
                }
                play.awaiting_keep_alive = false;
                play.next_keep_alive = SessionClock::now() + kKeepAliveInterval;
            } else if (play.spawn_confirmed && packet.id >= 0x1A && packet.id <= 0x1D) {
                play.movement = parse_player_movement(packet, play.movement);
            }
            return true;
        }
    }
    return false;
}

void run_minecraft_connection(int descriptor, const ServerOptions& options) {
    PacketStreamDecoder decoder;
    ConnectionState state = ConnectionState::handshaking;
    PlaySession play;
    std::array<Byte, 4096> buffer{};

    while (true) {
        // One recv() can supply several packets. Drain complete frames before reading again.
        while (const std::optional<Packet> packet = decoder.next_packet()) {
            if (!process_packet(descriptor, *packet, state, play, options)) {
                return;
            }
        }
        if (state == ConnectionState::play) {
            service_play_keep_alive(descriptor, play, options);
            service_play_chunks(descriptor, play, options);
        }

        // The decoder keeps partial frames across reads.
        const auto received = receive(descriptor, buffer);
        if (!received) {
            if (state == ConnectionState::play) {
                continue;  // The next loop checks the Play keep-alive timer.
            }
            log(std::cout, "[NETWORK] Client reached the receive timeout");
            return;
        }
        if (*received == 0) {
            return;
        }
        const auto bytes = std::span<const Byte>(buffer).first(*received);
        log_dump("client -> server", bytes, options.hexadecimal_dump);
        decoder.append(bytes);
    }
}

void handle_client(Socket client, const ServerOptions& options) {
    log(std::cout, "[NETWORK] Client connected");
    try {
        set_client_timeouts(client.get());
        if (options.echo_mode) {
            run_echo_connection(client.get(), options);
        } else {
            run_minecraft_connection(client.get(), options);
        }
    } catch (const std::exception& error) {
        log(std::cerr, "[ERROR] ", error.what());
    }
    log(std::cout, "[NETWORK] Client disconnected");
}

struct WorkerSlot {
    std::atomic<bool> finished{true};
    std::thread thread;

    ~WorkerSlot() {
        if (thread.joinable()) {
            thread.join();
        }
    }
};

}  // namespace

Server::Server(ServerOptions options) : options_(std::move(options)) {}

void Server::run() {
    std::signal(SIGPIPE, SIG_IGN);
    Socket listening_socket = make_listening_socket(options_);
    std::cout << "[SERVER] Listening on " << options_.bind_address << ':' << options_.port
              << (options_.echo_mode ? " (echo mode)" : "") << std::endl;

    std::array<WorkerSlot, kMaxSessions> workers;
    while (true) {
        Socket client = accept_client(listening_socket.get());
        const auto slot = std::find_if(workers.begin(), workers.end(),
                                      [](const WorkerSlot& worker) { return worker.finished.load(); });
        if (slot == workers.end()) {
            log(std::cout, "[NETWORK] Session limit reached. Closing new connection");
            continue;
        }

        // Join the previous worker before reusing its slot.
        if (slot->thread.joinable()) {
            slot->thread.join();
        }
        slot->finished.store(false);
        try {
            // Transfer the move-only socket into the worker.
            slot->thread = std::thread([client = std::move(client), &options = options_,
                                        &finished = slot->finished]() mutable {
                handle_client(std::move(client), options);
                finished.store(true);
            });
        } catch (const std::system_error& error) {
            slot->finished.store(true);
            log(std::cerr, "[ERROR] Could not start a client worker: ", error.what());
        }
    }
}

}  // namespace minecraft
