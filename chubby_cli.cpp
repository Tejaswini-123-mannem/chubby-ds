#include <httplib.h>

#include <charconv>
#include <chrono>
#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc != 3) {
        std::cerr << "Usage: chubby_cli HTTP_PORT status|COMMAND_JSON|/read?...|/watch?...\n";
        return 1;
    }
    const std::string_view port_argument(argv[1]);
    int port = 0;
    const auto end = port_argument.data() + port_argument.size();
    const auto parsed = std::from_chars(port_argument.data(), end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end || port < 1 || port > 65535) {
        std::cerr << "HTTP_PORT must be between 1 and 65535\n";
        return 1;
    }

    using namespace std::chrono_literals;
    httplib::Client client("127.0.0.1", port);
    client.set_connection_timeout(1s);
    client.set_read_timeout(6s);
    const std::string_view argument(argv[2]);
    const auto result = argument == "status" ? client.Get("/status")
        : argument.substr(0, 6) == "/read?" || argument.substr(0, 7) == "/watch?"
            ? client.Get(argv[2])
            : client.Post("/command", argv[2], "application/json");
    if (!result) {
        std::cerr << "No response: " << httplib::to_string(result.error()) << '\n';
        return 1;
    }
    std::cout << result->body << '\n';
    return result->status == 200 ? 0 : 2;
}
