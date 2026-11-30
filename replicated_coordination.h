#pragma once

#include "coordination.h"

#include <json.hpp>
extern "C" {
#include <raft.h>
}

#include <cstring>

using Json = nlohmann::json;

inline std::string EncodeLogPayload(const Json& input) {
    std::string payload = input.dump();
    // The library's durable log requires eight-byte entry alignment.
    payload.append((8 - payload.size() % 8) % 8, ' ');
    return payload;
}

inline Command DecodeCommand(const Json& input) {
    static const std::map<std::string, Operation> operations{
        {"open", Operation::Open}, {"renew", Operation::Renew},
        {"acquire", Operation::Acquire}, {"release", Operation::Release},
        {"expire", Operation::Expire}, {"write_file", Operation::WriteFile},
    };
    const auto operation = operations.at(input.at("operation").get<std::string>());
    Command command{operation, input.at("request_id").get<std::string>(),
                    input.at("session_id").get<std::string>()};
    if (command.request_id.empty() || command.session_id.empty()) {
        throw std::invalid_argument("request_id and session_id must be nonempty");
    }
    if (operation == Operation::Acquire || operation == Operation::Release) {
        command.lock_name = input.at("lock_name").get<std::string>();
        if (command.lock_name.empty()) {
            throw std::invalid_argument("lock_name must be nonempty");
        }
    }
    if (operation == Operation::Expire) {
        const auto& revision = input.at("lease_revision");
        if (!revision.is_number_unsigned() || revision == 0) {
            throw std::invalid_argument("lease_revision must be positive");
        }
        command.lease_revision = revision.get<std::uint64_t>();
    }
    if (operation == Operation::WriteFile) {
        command.file_name = input.at("file_name").get<std::string>();
        command.contents = input.at("contents").get<std::string>();
        if (command.file_name.empty() || command.contents.size() > MaxFileBytes) {
            throw std::invalid_argument("expected a name and at most 16 KiB of contents");
        }
    }
    return command;
}

inline Json EncodeResult(const Result& result) {
    static const std::map<Status, const char*> names{
        {Status::Ok, "ok"}, {Status::InvalidCommand, "invalid_command"},
        {Status::RequestIdConflict, "request_id_conflict"},
        {Status::SessionExists, "session_exists"}, {Status::UnknownSession, "unknown_session"},
        {Status::ExpiredSession, "expired_session"}, {Status::StaleExpiry, "stale_expiry"},
        {Status::Busy, "busy"}, {Status::NotOwner, "not_owner"},
        {Status::CounterExhausted, "counter_exhausted"},
    };
    Json response{{"status", names.at(result.status)}, {"token", result.token},
                  {"lease_revision", result.lease_revision}};
    if (result.file_version != 0) {
        response["version"] = std::to_string(result.file_version);
    }
    return response;
}

class ReplicatedCoordination {
public:
    ReplicatedCoordination() {
        fsm.version = 1;
        fsm.data = this;
        fsm.apply = Apply;
        fsm.snapshot = Snapshot;
        fsm.restore = Restore;
    }

    struct raft_fsm fsm{};

    const Coordination& State() const { return state_; }

private:
    static Json Parse(const struct raft_buffer& buffer) {
        const auto* begin = static_cast<const char*>(buffer.base);
        return Json::parse(begin, begin + buffer.len);
    }

    static int Apply(struct raft_fsm* fsm, const struct raft_buffer* buffer, void** result) {
        auto& self = *static_cast<ReplicatedCoordination*>(fsm->data);
        try {
            Json input = Parse(*buffer);
            const Command command = DecodeCommand(input);
            self.history_.push_back(std::move(input));
            // Raft can apply a batch before invoking its response callbacks.
            // The request table keeps each result at a stable address.
            *result = const_cast<Result*>(&self.state_.Apply(command));
            return 0;
        } catch (const std::bad_alloc&) {
            // Continuing with a partially applied in-memory state could violate replay.
            std::terminate();
        } catch (const std::exception&) {
            return RAFT_MALFORMED;
        }
    }

    static int Snapshot(struct raft_fsm* fsm, struct raft_buffer* buffers[], unsigned* count) {
        const auto& self = *static_cast<ReplicatedCoordination*>(fsm->data);
        try {
            const std::string data = self.history_.dump();
            auto* descriptor = static_cast<raft_buffer*>(raft_malloc(sizeof(raft_buffer)));
            if (!descriptor) {
                return RAFT_NOMEM;
            }
            descriptor->base = raft_malloc(data.size());
            if (!descriptor->base) {
                raft_free(descriptor);
                return RAFT_NOMEM;
            }
            descriptor->len = data.size();
            std::memcpy(descriptor->base, data.data(), data.size());
            *buffers = descriptor;
            *count = 1;
            return 0;
        } catch (const std::bad_alloc&) {
            return RAFT_NOMEM;
        }
    }

    static int Restore(struct raft_fsm* fsm, struct raft_buffer* buffer) {
        auto& self = *static_cast<ReplicatedCoordination*>(fsm->data);
        try {
            Json history = Parse(*buffer);
            if (!history.is_array()) {
                return RAFT_MALFORMED;
            }
            Coordination restored;
            for (const auto& input : history) {
                restored.Apply(DecodeCommand(input));
            }
            self.history_ = std::move(history);
            self.state_ = std::move(restored);
            raft_free(buffer->base);
            return 0;
        } catch (const std::bad_alloc&) {
            return RAFT_NOMEM;
        } catch (const std::exception&) {
            return RAFT_MALFORMED;
        }
    }

    Coordination state_;
    Json history_ = Json::array();
};
