#include "coordination.h"
#include "protected_resource.h"

#include <iostream>
#include <iterator>

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cerr << "Usage: fencing_demo EMPTY_DIRECTORY\n";
        return 1;
    }

    try {
        const std::filesystem::path directory(argv[1]);
        if (!std::filesystem::is_directory(directory) || !std::filesystem::is_empty(directory)) {
            throw std::runtime_error("use an existing empty resource directory");
        }
        const auto require = [](bool success, const char* message) {
            if (!success) {
                throw std::runtime_error(message);
            }
        };

        Coordination state;
        const Result session_a = state.Apply({Operation::Open, "1", "A"});
        const Result session_b = state.Apply({Operation::Open, "2", "B"});
        require(session_a.status == Status::Ok && session_b.status == Status::Ok,
                "could not open sessions");
        const Result a = state.Apply({Operation::Acquire, "3", "A", "config"});
        require(a.status == Status::Ok && a.token == 1, "A did not receive token 1");
        std::cout << "A gets token 1 and pauses\n";

        const Result expired = state.Apply({Operation::Expire, "4", "A", "",
                                            session_a.lease_revision});
        require(expired.status == Status::Ok, "A's session did not expire");
        const Result b = state.Apply({Operation::Acquire, "5", "B", "config"});
        require(b.status == Status::Ok && b.token == 2, "B did not receive token 2");
        require(WriteProtectedValue(directory, "config", b.token, "B's update"),
                "B's write was rejected");
        std::cout << "A expires and B writes with token 2\n";

        require(!WriteProtectedValue(directory, "config", a.token, "A's stale update"),
                "A's stale write was accepted");
        std::ifstream record(directory / "config", std::ios::binary);
        const std::string contents{std::istreambuf_iterator<char>(record),
                                   std::istreambuf_iterator<char>()};
        require(contents == "2\nB's update", "B's stored value changed");
        std::cout << "A resumes with token 1. Its write is rejected and B's value remains\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
