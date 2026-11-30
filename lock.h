#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>

class Lock {
public:
    const std::optional<std::string>& Owner() const { return owner_; }
    std::uint64_t LastToken() const { return last_token_; }

    std::optional<std::uint64_t> Acquire(const std::string& session) {
        if (session.empty()) {
            throw std::invalid_argument("session ID must be nonempty");
        }
        if (owner_) {
            return std::nullopt;
        }
        if (last_token_ == std::numeric_limits<std::uint64_t>::max()) {
            throw std::overflow_error("fencing tokens exhausted");
        }

        owner_ = session;
        return ++last_token_;
    }

    bool Release(const std::string& session) {
        if (!owner_ || *owner_ != session) {
            return false;
        }

        owner_.reset();
        return true;
    }

private:
    std::optional<std::string> owner_;
    std::uint64_t last_token_ = 0;
};
