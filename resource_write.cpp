#include "protected_resource.h"

#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc != 5) {
        std::cerr << "Usage: resource_write DIRECTORY KEY TOKEN VALUE\n";
        return 1;
    }
    const std::string_view argument(argv[3]);
    std::uint64_t token = 0;
    const auto end = argument.data() + argument.size();
    const auto parsed = std::from_chars(argument.data(), end, token);
    if (parsed.ec != std::errc{} || parsed.ptr != end || token == 0) {
        std::cerr << "Token must be a positive 64-bit integer\n";
        return 1;
    }

    try {
        if (!WriteProtectedValue(argv[1], argv[2], token, argv[4])) {
            std::cout << "Stale token\n";
            return 2;
        }
        std::cout << "Write accepted\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
