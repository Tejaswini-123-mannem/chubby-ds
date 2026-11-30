#pragma once

#include <charconv>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

inline bool WriteProtectedValue(const std::filesystem::path& directory,
                                const std::string& key, std::uint64_t token,
                                const std::string& value) {
    if (token == 0 || key.empty() || key.size() > 128 ||
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
            != std::string::npos) {
        throw std::invalid_argument("expected a positive token and a key of 1-128 letters, digits, underscores or hyphens");
    }

    struct FileDescriptor {
        int fd;
        ~FileDescriptor() { if (fd >= 0) ::close(fd); }
    };
    const auto fail = [](const char* operation) {
        throw std::system_error(errno, std::generic_category(), operation);
    };

    // Keep one stable lock across record replacements and across processes.
    const FileDescriptor store{::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (store.fd < 0) {
        fail("open resource directory");
    }
    while (::flock(store.fd, LOCK_EX) < 0) {
        if (errno != EINTR) {
            fail("lock resource directory");
        }
    }

    const auto record = directory / key;
    if (std::filesystem::exists(record)) {
        std::ifstream input(record, std::ios::binary);
        std::string stored_token;
        std::uint64_t highest = 0;
        if (!std::getline(input, stored_token) || input.eof()) {
            throw std::runtime_error("missing token in resource record");
        }
        const char* end = stored_token.data() + stored_token.size();
        const auto parsed = std::from_chars(stored_token.data(), end, highest);
        if (parsed.ec != std::errc{} || parsed.ptr != end || highest == 0) {
            throw std::runtime_error("invalid token in resource record");
        }
        if (token < highest) {
            return false;
        }
    }

    // A failed write can leave this file behind. The next writer replaces it
    // under the same lock, while readers of the record see the previous value.
    const auto pending = directory / ".pending";
    const FileDescriptor output{::open(pending.c_str(),
        O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600)};
    if (output.fd < 0) {
        fail("open pending record");
    }
    const std::string contents = std::to_string(token) + '\n' + value;
    std::size_t written = 0;
    while (written < contents.size()) {
        const auto count = ::write(output.fd, contents.data() + written, contents.size() - written);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            fail("write pending record");
        }
        if (count == 0) {
            throw std::runtime_error("write made no progress");
        }
        written += static_cast<std::size_t>(count);
    }
    if (::fsync(output.fd) < 0) {
        fail("sync pending record");
    }
    std::filesystem::rename(pending, record);
    if (::fsync(store.fd) < 0) {
        fail("sync resource directory");
    }
    return true;
}
