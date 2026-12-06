#include "server.hpp"

#include <charconv>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

void print_usage(std::string_view program) {
    std::cout << "Usage: " << program << " [--echo] [--hex-dump] [--port PORT]\n";
}

std::uint16_t parse_port(std::string_view text) {
    unsigned value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value == 0 || value > 65535) {
        throw std::invalid_argument("port must be an integer from 1 to 65535");
    }
    return static_cast<std::uint16_t>(value);
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        minecraft::ServerOptions options;
        for (int i = 1; i < argc; ++i) {
            const std::string_view argument(argv[i]);
            if (argument == "--echo") {
                options.echo_mode = true;
            } else if (argument == "--hex-dump") {
                options.hexadecimal_dump = true;
            } else if (argument == "--port" && i + 1 < argc) {
                options.port = parse_port(argv[++i]);
            } else if (argument == "--help" || argument == "-h") {
                print_usage(argv[0]);
                return 0;
            } else {
                print_usage(argv[0]);
                throw std::invalid_argument("unknown or incomplete argument: " +
                                            std::string(argument));
            }
        }

        minecraft::Server server(std::move(options));
        server.run();
    } catch (const std::exception& error) {
        std::cerr << "Fatal error: " << error.what() << '\n';
        return 1;
    }
}
