#include <httplib.h>
#include <json.hpp>

#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

Json Send(httplib::Client& client, const std::string& operation, const std::string& session,
          const std::string& request_id) {
    const Json command{{"operation", operation}, {"session_id", session},
                       {"request_id", request_id}, {"lock_name", "benchmark"}};
    const auto response = client.Post("/command", command.dump(), "application/json");
    if (!response || response->status != 200) {
        throw std::runtime_error("workload command failed: " + operation);
    }
    return Json::parse(response->body);
}

void Configure(httplib::Client& client) {
    client.set_connection_timeout(1s);
    client.set_read_timeout(5s);
    client.set_keep_alive(true);
}

Json RunWorker(int port, int worker, int iterations, std::shared_future<void> start) {
    httplib::Client client("127.0.0.1", port);
    Configure(client);
    const std::string session = "benchmark-" + std::to_string(worker);
    unsigned request_number = 0;
    unsigned busy = 0;
    const auto next_request = [&] { return session + ":" + std::to_string(++request_number); };

    Json samples = Json::array();
    start.get();
    for (int iteration = 0; iteration < iterations; ++iteration) {
        const auto began = Clock::now();
        Json result;
        for (;;) {
            result = Send(client, "acquire", session, next_request());
            if (result.at("status") != "busy") {
                break;
            }
            if (Clock::now() - began >= 15s) {
                throw std::runtime_error("timed out waiting for benchmark lock");
            }
            ++busy;
            std::this_thread::sleep_for(5ms);
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - began);
        if (result.at("status") != "ok") {
            throw std::runtime_error("acquisition returned " + result.dump());
        }
        samples.push_back({{"ms", elapsed.count()}, {"token", result.at("token")}});

        std::this_thread::sleep_for(5ms);
        const auto released = Send(client, "release", session, next_request());
        if (released.at("status") != "ok") {
            throw std::runtime_error("release returned " + released.dump());
        }
    }
    return {{"acquisitions", std::move(samples)}, {"busy_responses", busy}};
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc != 4) {
        std::cerr << "Usage: lock_workload LEADER_HTTP_PORT CLIENTS ACQUISITIONS_PER_CLIENT\n";
        return 1;
    }
    try {
        const int port = std::stoi(argv[1]);
        const int clients = std::stoi(argv[2]);
        const int iterations = std::stoi(argv[3]);
        if (port < 1 || port > 65535 || clients < 1 || clients > 8 || iterations < 1) {
            throw std::invalid_argument("expected a valid port, 1-8 clients and a positive count");
        }

        httplib::Client setup("127.0.0.1", port);
        Configure(setup);
        for (int worker = 0; worker < clients; ++worker) {
            const std::string session = "benchmark-" + std::to_string(worker);
            if (Send(setup, "open", session, session + ":open").at("status") != "ok") {
                throw std::runtime_error("could not open workload session");
            }
        }
        setup.stop();

        std::promise<void> start;
        const auto ready = start.get_future().share();
        std::vector<std::future<Json>> workers;
        try {
            for (int worker = 0; worker < clients; ++worker) {
                workers.push_back(std::async(std::launch::async, RunWorker, port, worker,
                                             iterations, ready));
            }
        } catch (...) {
            start.set_exception(std::current_exception());
            throw;
        }
        start.set_value();
        Json results = Json::array();
        for (auto& worker : workers) {
            results.push_back(worker.get());
        }
        std::cout << results.dump() << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
