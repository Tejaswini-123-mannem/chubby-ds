#pragma once

#include "lock.h"

#include <map>
#include <tuple>

enum class Operation { Open, Renew, Acquire, Release, Expire, WriteFile };
inline constexpr char ExpiryRequestPrefix[] = "@expiry:";
inline constexpr std::size_t MaxFileBytes = 16 * 1024;

struct Command {
    Operation operation;
    std::string request_id;
    std::string session_id;
    std::string lock_name = {};
    // Expire uses the lease revision observed when scheduling expiry.
    std::uint64_t lease_revision = 0;
    std::string file_name = {};
    std::string contents = {};

    bool operator==(const Command& other) const {
        return std::tie(operation, request_id, session_id, lock_name, lease_revision,
                        file_name, contents) ==
               std::tie(other.operation, other.request_id, other.session_id,
                        other.lock_name, other.lease_revision, other.file_name, other.contents);
    }
};

enum class Status {
    Ok, InvalidCommand, RequestIdConflict, SessionExists, UnknownSession,
    ExpiredSession, StaleExpiry, Busy, NotOwner, CounterExhausted
};

struct Result {
    Status status;
    std::uint64_t token = 0;
    std::uint64_t lease_revision = 0;
    std::uint64_t file_version = 0;
};

class Coordination {
public:
    struct SmallFile {
        std::string contents;
        std::uint64_t version = 0;
    };

    const SmallFile* ReadFile(const std::string& name) const {
        const auto found = files_.find(name);
        return found == files_.end() ? nullptr : &found->second;
    }

    const Lock* ReadLock(const std::string& name) const {
        const auto found = locks_.find(name);
        return found == locks_.end() ? nullptr : &found->second;
    }

    template <typename Visitor>
    void VisitActiveLeases(Visitor visit) const {
        for (const auto& [id, session] : sessions_) {
            if (session.active) {
                visit(id, session.lease_revision);
            }
        }
    }

    const Result& Apply(const Command& command) {
        static const Result invalid{Status::InvalidCommand};
        static const Result conflict{Status::RequestIdConflict};
        if (command.request_id.empty() || command.session_id.empty()) {
            return invalid;
        }

        // Timer-generated requests have their own ID namespace, including
        // when replaying logs from before the HTTP API reserved the prefix.
        const bool internal = command.operation == Operation::Expire &&
                              command.request_id.rfind(ExpiryRequestPrefix, 0) == 0;
        const auto key = std::make_pair(internal, command.request_id);
        const auto previous = requests_.find(key);
        if (previous != requests_.end()) {
            if (!(previous->second.command == command)) {
                return conflict;
            }
            return previous->second.result;
        }

        const Result result = ApplyNew(command);
        return requests_.emplace(key, RecordedRequest{command, result})
            .first->second.result;
    }

private:
    struct Session {
        std::uint64_t lease_revision = 1;
        bool active = true;
    };

    struct RecordedRequest {
        Command command;
        Result result;
    };

    Result ApplyNew(const Command& command) {
        if (command.operation == Operation::Open) {
            const bool opened = sessions_.try_emplace(command.session_id).second;
            return opened ? Result{Status::Ok, 0, 1} : Result{Status::SessionExists};
        }

        const auto found = sessions_.find(command.session_id);
        if (found == sessions_.end()) {
            return {Status::UnknownSession};
        }
        Session& session = found->second;
        if (!session.active) {
            return {Status::ExpiredSession};
        }

        switch (command.operation) {
        case Operation::Renew:
            if (session.lease_revision == std::numeric_limits<std::uint64_t>::max()) {
                return {Status::CounterExhausted};
            }
            return {Status::Ok, 0, ++session.lease_revision};
        case Operation::Acquire: {
            if (command.lock_name.empty()) {
                return {Status::InvalidCommand};
            }
            try {
                const auto token = locks_[command.lock_name].Acquire(command.session_id);
                return token ? Result{Status::Ok, *token} : Result{Status::Busy};
            } catch (const std::overflow_error&) {
                return {Status::CounterExhausted};
            }
        }
        case Operation::Release: {
            if (command.lock_name.empty()) {
                return {Status::InvalidCommand};
            }
            const auto lock = locks_.find(command.lock_name);
            const bool released = lock != locks_.end() &&
                                  lock->second.Release(command.session_id);
            return {released ? Status::Ok : Status::NotOwner};
        }
        case Operation::WriteFile: {
            if (command.file_name.empty() || command.contents.size() > MaxFileBytes) {
                return {Status::InvalidCommand};
            }
            auto& file = files_[command.file_name];
            if (file.version == std::numeric_limits<std::uint64_t>::max()) {
                return {Status::CounterExhausted};
            }
            file.contents = command.contents;
            return {Status::Ok, 0, 0, ++file.version};
        }
        case Operation::Expire:
            if (command.lease_revision != session.lease_revision) {
                return {Status::StaleExpiry};
            }
            for (auto& entry : locks_) {
                entry.second.Release(command.session_id);
            }
            session.active = false;
            return {Status::Ok};
        case Operation::Open:
            break;
        }
        return {Status::InvalidCommand};
    }

    std::map<std::string, Session> sessions_;
    std::map<std::string, Lock> locks_;
    std::map<std::string, SmallFile> files_;
    std::map<std::pair<bool, std::string>, RecordedRequest> requests_;
};
