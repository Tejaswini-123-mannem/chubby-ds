#include "replicated_coordination.h"

#include <httplib.h>

extern "C" {
#include <raft/uv.h>
}

#include <atomic>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct Reply {
    int code;
    Json body;
};

struct ReadQuery {
    bool file;
    std::string name;
    std::optional<std::string> since;
    Clock::time_point wait_until;
};

struct Submission {
    std::string payload;
    std::promise<Reply> reply;
    Clock::time_point deadline;
    struct raft_apply request{};
    std::optional<ReadQuery> read;
};

class Replica {
public:
    explicit Replica(std::chrono::milliseconds lease_duration)
        : lease_duration_(lease_duration) {}

    void Run(int id, int port, const std::string& directory) {
        CheckUv(uv_loop_init(&loop_));
        transport_.version = 1;
        CheckRaft(raft_uv_tcp_init(&transport_, &loop_));
        CheckRaft(raft_uv_init(&io_, &loop_, directory.c_str(), &transport_), io_.errmsg);
        CheckRaft(raft_init(&raft_, &io_, &state_.fsm, id, Address(id, port).c_str()),
                  raft_errmsg(&raft_));
        // Replicas can start in the same clock tick during a local run.
        // Reserve two seed bits for the replica ID to separate their sequences.
        raft_seed(&raft_, (std::random_device{}() & ~3u) | static_cast<unsigned>(id));
        if (const char* partition_file = std::getenv("CHUBBY_TEST_PARTITION_FILE")) {
            partition_file_ = partition_file;
            raft_.data = this;
            send_ = io_.send;
            io_.send = SendWithPartition;
        }

        raft_configuration configuration;
        raft_configuration_init(&configuration);
        for (int peer = 1; peer <= 3; ++peer) {
            CheckRaft(raft_configuration_add(&configuration, peer,
                                             Address(peer, port).c_str(), RAFT_VOTER));
        }
        const int bootstrap = raft_bootstrap(&raft_, &configuration);
        raft_configuration_close(&configuration);
        if (bootstrap != RAFT_CANTBOOTSTRAP) {
            CheckRaft(bootstrap, raft_errmsg(&raft_));
        }

        raft_set_pre_vote(&raft_, true);
        raft_set_snapshot_threshold(&raft_, 16);
        raft_set_snapshot_trailing(&raft_, 4);
        CheckRaft(raft_start(&raft_), raft_errmsg(&raft_));
        CheckUv(uv_timer_init(&loop_, &timer_));
        timer_.data = this;
        CheckUv(uv_timer_start(&timer_, [](uv_timer_t* timer) {
            auto& replica = *static_cast<Replica*>(timer->data);
            replica.UpdateLeaseTimers();
            replica.Drain();
            replica.PollReads();
        }, 0, 10));

        httplib::Server http;
        http.new_task_queue = [] { return new httplib::ThreadPool(8, 32); };
        http.set_payload_max_length(128 * 1024);
        http.Get("/status", [this](const auto&, auto& response) { Submit({}, response); });
        http.Get("/read", [this](const auto& request, auto& response) {
            SubmitRead(request, response, false);
        });
        http.Get("/watch", [this](const auto& request, auto& response) {
            SubmitRead(request, response, true);
        });
        http.Post("/command", [this](const auto& request, auto& response) {
            try {
                const Json input = Json::parse(request.body);
                const Command command = DecodeCommand(input);
                if (command.operation == Operation::Expire ||
                    command.request_id.rfind(ExpiryRequestPrefix, 0) == 0) {
                    SetReply(response, {400, {{"status", "reserved_command"}}});
                    return;
                }
                Submit(EncodeLogPayload(input), response);
            } catch (const Json::exception&) {
                SetReply(response, {400, {{"status", "invalid_command"}}});
            } catch (const std::logic_error&) {
                SetReply(response, {400, {{"status", "invalid_command"}}});
            }
        });
        if (!http.bind_to_port("127.0.0.1", port + 10 + id)) {
            throw std::runtime_error("could not bind the replica HTTP port");
        }

        std::thread listener([&http] { http.listen_after_bind(); });
        uv_run(&loop_, UV_RUN_DEFAULT);
        http.stop();
        listener.join();
    }

private:
    static int SendWithPartition(raft_io* io, raft_io_send* request,
                                 const raft_message* message, raft_io_send_cb callback) {
        const auto* raft = static_cast<const struct raft*>(io->data);
        const auto& replica = *static_cast<const Replica*>(raft->data);
        std::ifstream partition(replica.partition_file_);
        raft_id isolated = 0;
        if ((partition >> isolated) && (raft->id == isolated || message->server_id == isolated)) {
            // Drop this message without aborting sends to the other peers.
            callback(request, RAFT_NOCONNECTION);
            return 0;
        }
        return replica.send_(io, request, message, callback);
    }

    struct ReadBarrier {
        Replica* replica;
        std::unique_ptr<Submission> pending;
        struct raft_barrier request{};
    };

    struct Observed {
        std::string version = "0";
        const Coordination::SmallFile* file = nullptr;
        const Lock* lock = nullptr;
    };

    Observed Observe(const ReadQuery& query) const {
        if (query.file) {
            const auto* file = state_.State().ReadFile(query.name);
            return file ? Observed{std::to_string(file->version), file, nullptr} : Observed{};
        }
        const auto* lock = state_.State().ReadLock(query.name);
        if (lock == nullptr || lock->LastToken() == 0) {
            return {};
        }
        // Issuing a token and clearing its owner are two distinct changes.
        return {std::to_string(lock->LastToken()) + (lock->Owner() ? ":held" : ":free"),
                nullptr, lock};
    }

    Reply ReadReply(const ReadQuery& query) const {
        const Observed observed = Observe(query);
        Json body{{"version", observed.version}};
        if (query.since) {
            body["status"] = *query.since == observed.version ? "timeout" : "changed";
        } else if (query.file) {
            body["status"] = observed.file ? "ok" : "not_found";
            if (observed.file) {
                body["contents"] = observed.file->contents;
            }
        } else {
            body["status"] = "ok";
            body["owner"] = nullptr;
            if (observed.lock && observed.lock->Owner()) {
                body["owner"] = *observed.lock->Owner();
            }
        }
        return {200, std::move(body)};
    }

    void ConfirmRead(std::unique_ptr<Submission> pending) {
        // Commit a barrier in this term before returning any observed state.
        auto barrier = std::make_unique<ReadBarrier>(ReadBarrier{this, std::move(pending)});
        barrier->request.data = barrier.get();
        const int status = raft_barrier(&raft_, &barrier->request,
            [](struct raft_barrier* request, int status) {
                std::unique_ptr<ReadBarrier> completed(static_cast<ReadBarrier*>(request->data));
                auto& pending = *completed->pending;
                pending.reply.set_value(status == 0
                    ? completed->replica->ReadReply(*pending.read)
                    : RaftFailure(status));
            });
        if (status == 0) {
            barrier.release();
        } else {
            barrier->pending->reply.set_value(RaftFailure(status));
        }
    }

    void PollReads() {
        const auto now = Clock::now();
        for (auto entry = reads_.begin(); entry != reads_.end();) {
            auto& pending = *entry;
            const auto& query = *pending->read;
            if (raft_state(&raft_) != RAFT_LEADER) {
                pending->reply.set_value(RaftFailure(RAFT_NOTLEADER));
            } else if (!query.since || now >= query.wait_until ||
                       Observe(query).version != *query.since) {
                ConfirmRead(std::move(pending));
            } else {
                ++entry;
                continue;
            }
            entry = reads_.erase(entry);
        }
    }

    void SubmitRead(const httplib::Request& request, httplib::Response& response, bool watch) {
        response.set_header("Cache-Control", "no-store");
        const std::string kind = request.get_param_value("kind");
        const std::string name = request.get_param_value("name");
        const std::string since = request.get_param_value("since");
        if ((kind != "file" && kind != "lock") || name.empty() || (watch && since.empty())) {
            SetReply(response, {400, {{"status", "invalid_query"}}});
            return;
        }
        // Leave two HTTP workers available for the writes that wake watches.
        if (watch && active_watches_.fetch_add(1) >= 6) {
            --active_watches_;
            SetReply(response, {503, {{"status", "watch_limit"}}});
            return;
        }
        struct WatchSlot {
            std::atomic<unsigned>* count;
            ~WatchSlot() { if (count) { --*count; } }
        } slot{watch ? &active_watches_ : nullptr};
        auto pending = std::make_unique<Submission>();
        pending->read = ReadQuery{kind == "file", name, watch ? std::optional{since} : std::nullopt,
                                  Clock::now() + 2s};
        Await(std::move(pending), response, watch ? 5s : 3s);
    }

    struct LeaseTimer {
        std::uint64_t revision;
        Clock::time_point deadline;
        std::future<Reply> proposal;
    };

    void UpdateLeaseTimers() {
        if (raft_state(&raft_) != RAFT_LEADER) {
            lease_timers_.clear();
            return;
        }
        if (lease_term_ != raft_.current_term) {
            lease_timers_.clear();
            lease_term_ = raft_.current_term;
        }

        const auto now = Clock::now();
        std::map<std::string, LeaseTimer> active_timers;
        state_.State().VisitActiveLeases([&](const std::string& id, std::uint64_t revision) {
            auto existing = lease_timers_.extract(id);
            if (existing.empty() || existing.mapped().revision != revision) {
                active_timers.emplace(id, LeaseTimer{revision, now + lease_duration_, {}});
            } else {
                active_timers.insert(std::move(existing));
            }
        });
        lease_timers_.swap(active_timers);

        for (auto& [id, timer] : lease_timers_) {
            if (now < timer.deadline) {
                continue;
            }
            if (timer.proposal.valid()) {
                if (timer.proposal.wait_for(0s) != std::future_status::ready) {
                    continue;
                }
                if (timer.proposal.get().code == 200) {
                    continue;
                }
                timer.deadline = now + 100ms;
                continue;
            }
            auto pending = std::make_unique<Submission>();
            pending->payload = EncodeLogPayload({
                {"operation", "expire"}, {"session_id", id}, {"lease_revision", timer.revision},
                {"request_id", ExpiryRequestPrefix + std::to_string(timer.revision) + ":" + id},
            });
            timer.proposal = pending->reply.get_future();
            Propose(std::move(pending));
        }
    }

    static std::string Address(int id, int base) {
        return "127.0.0.1:" + std::to_string(base + id);
    }

    static void CheckRaft(int status, const char* detail = "") {
        if (status != 0) {
            throw std::runtime_error(std::string(raft_strerror(status)) + " " + detail);
        }
    }

    static void CheckUv(int status) {
        if (status < 0) {
            throw std::runtime_error(uv_strerror(status));
        }
    }

    static void SetReply(httplib::Response& response, const Reply& reply) {
        response.status = reply.code;
        response.set_content(reply.body.dump(), "application/json");
    }

    void Submit(std::string payload, httplib::Response& response) {
        auto pending = std::make_unique<Submission>();
        pending->payload = std::move(payload);
        Await(std::move(pending), response, 3s);
    }

    void Await(std::unique_ptr<Submission> pending, httplib::Response& response,
               std::chrono::seconds timeout) {
        pending->deadline = Clock::now() + timeout;
        auto reply = pending->reply.get_future();
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            queue_.push_back(std::move(pending));
        }
        if (reply.wait_for(timeout) == std::future_status::ready) {
            SetReply(response, reply.get());
        } else {
            SetReply(response, {503, {{"status", "outcome_unknown"}}});
        }
    }

    void Drain() {
        std::deque<std::unique_ptr<Submission>> queued;
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            queued.swap(queue_);
        }
        for (auto& pending : queued) {
            if (std::chrono::steady_clock::now() >= pending->deadline) {
                continue;
            }
            if (pending->read) {
                reads_.push_back(std::move(pending));
            } else if (pending->payload.empty()) {
                raft_id leader = 0;
                const char* address = nullptr;
                raft_leader(&raft_, &leader, &address);
                pending->reply.set_value({200, {{"id", raft_.id}, {"leader_id", leader},
                    {"is_leader", raft_state(&raft_) == RAFT_LEADER}}});
            } else {
                Propose(std::move(pending));
            }
        }
    }

    static Reply RaftFailure(int status) {
        return {503, {{"status", status == RAFT_NOTLEADER ? "not_leader" : "outcome_unknown"}}};
    }

    void Propose(std::unique_ptr<Submission> pending) {
        raft_buffer buffer{raft_malloc(pending->payload.size()), pending->payload.size()};
        if (!buffer.base) {
            pending->reply.set_value(RaftFailure(RAFT_NOMEM));
            return;
        }
        std::memcpy(buffer.base, pending->payload.data(), buffer.len);
        pending->request.data = pending.get();
        const int status = raft_apply(&raft_, &pending->request, &buffer, 1,
            [](struct raft_apply* request, int status, void* result) {
                std::unique_ptr<Submission> completed(static_cast<Submission*>(request->data));
                if (status != 0 || result == nullptr) {
                    completed->reply.set_value(RaftFailure(status));
                    return;
                }
                completed->reply.set_value({200, EncodeResult(*static_cast<const Result*>(result))});
            });
        if (status == 0) {
            pending.release();
        } else {
            raft_free(buffer.base);
            pending->reply.set_value(RaftFailure(status));
        }
    }

    ReplicatedCoordination state_;
    uv_loop_t loop_{};
    uv_timer_t timer_{};
    raft_uv_transport transport_{};
    raft_io io_{};
    struct raft raft_{};
    std::filesystem::path partition_file_;
    decltype(raft_io::send) send_ = nullptr;
    const std::chrono::milliseconds lease_duration_;
    raft_term lease_term_ = 0;
    std::map<std::string, LeaseTimer> lease_timers_;
    std::mutex queue_mutex_;
    std::deque<std::unique_ptr<Submission>> queue_;
    std::deque<std::unique_ptr<Submission>> reads_;
    std::atomic<unsigned> active_watches_{0};
};

int ParseNumber(const std::string& argument) {
    std::size_t end = 0;
    const int number = std::stoi(argument, &end);
    if (end != argument.size()) {
        throw std::invalid_argument("expected an integer");
    }
    return number;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc != 4 && argc != 5) {
        std::cerr << "Usage: chubby_replica ID BASE_PORT DATA_DIRECTORY [LEASE_MS]\n";
        return 1;
    }
    try {
        const int id = ParseNumber(argv[1]);
        const int base = ParseNumber(argv[2]);
        if (id < 1 || id > 3 || base < 1024 || base > 65522 ||
            !std::filesystem::is_directory(argv[3])) {
            throw std::invalid_argument("expected ID 1-3, base port 1024-65522 and an existing data directory");
        }
        const int lease_ms = argc == 5 ? ParseNumber(argv[4]) : 30'000;
        if (lease_ms <= 0) {
            throw std::invalid_argument("LEASE_MS must be positive");
        }
        Replica replica{std::chrono::milliseconds(lease_ms)};
        replica.Run(id, base, argv[3]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
